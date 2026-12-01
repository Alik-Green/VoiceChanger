#include "NoiseReduction.h"

#include "dsp/GainSmoother.h"

#include <algorithm>
#include <cmath>

namespace vc {

namespace {
constexpr double pi = 3.14159265358979323846;
constexpr float minNoise = 1.0e-14f;          // per-bin floor (~ -140 dBFS): never divide by zero
constexpr float noiseRiseDbPerSecond = 3.0f;  // a louder environment is accepted at this rate
constexpr double noiseAverageMs = 400.0;      // noise estimate time constant (noise-only bins)
constexpr double initialLearnMs = 250.0;      // plain average over the first frames
constexpr float speechPresence = 4.0f;        // P > 4 x noise (+6 dB): treat the bin as voice
constexpr float decisionDirected = 0.985f;    // a-priori SNR smoothing (less "musical noise")
constexpr float attackMs = 3.0f;              // gains open this fast (word onsets)
constexpr double voiceLowHz = 100.0, voiceHighHz = 9000.0;
constexpr double bandFadeMs = 20.0;           // "Voice band only" switches with a ramp
} // namespace

NoiseReductionNode::NoiseReductionNode()
{
    addParameter (ParamDescriptor::number ("reduction_db", "Reduction", 0.0f, 40.0f, 15.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("threshold_db", "Threshold", -6.0f, 12.0f, 3.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("release_ms", "Release", 10.0f, 500.0f, 80.0f, 1.0f, "ms").withLog());
    addParameter (ParamDescriptor::toggle ("voice_band", "Voice band only", false));
    // "Voice isolation" is RNNoise, a small neural network that keeps speech
    // and removes everything else, including clicks, keyboard and traffic
    // that the spectral method can't learn (D25). Adds 20 ms.
    addParameter (ParamDescriptor::choice ("method", "Method", { "Steady noise (spectral)", "Voice isolation (neural)", "Both (strongest)" }, 0));
}

int NoiseReductionNode::frameSizeFor (double sampleRate) noexcept
{
    int n = 256;
    while (n < 4096 && (double) n < sampleRate * 0.0105)
        n <<= 1;
    return n;
}

int NoiseReductionNode::currentMethod() const noexcept
{
    return std::clamp ((int) std::lround (param (method)), 0, 2);
}

int NoiseReductionNode::getLatencySamples() const noexcept
{
    const int m = currentMethod();
    int l = 0;
    if (m != neural && frameSize > 0)
        l += frameSize - 1;
    if (m != spectral)
        l += rnn.getLatencySamples();
    return l;
}

void NoiseReductionNode::prepareEffect (double sr, int maxBlockSize)
{
    rnn.prepare (sr, maxBlockSize, true);
    rnnDry.prepare (rnn.getLatencySamples() + 8);
    rnnMono.assign ((size_t) maxBlockSize, 0.0f);
    rnnOut.assign ((size_t) maxBlockSize, 0.0f);
    frameSize = frameSizeFor (sr);
    hop = frameSize / 4;
    bins = frameSize / 2 + 1;
    mask = frameSize - 1;
    fft.prepare (frameSize);
    window.resize ((size_t) frameSize);
    for (int i = 0; i < frameSize; ++i)
        window[(size_t) i] = (float) std::sqrt (0.5 - 0.5 * std::cos (2.0 * pi * i / frameSize));   // sqrt periodic Hann
    for (int c = 0; c < 2; ++c)
    {
        inRing[(size_t) c].assign ((size_t) frameSize, 0.0f);
        outAcc[(size_t) c].assign ((size_t) frameSize, 0.0f);
        outQueue[(size_t) c].assign ((size_t) hop, 0.0f);
        spectrum[(size_t) c].assign ((size_t) frameSize, {});
    }
    noiseFloor.assign ((size_t) bins, minNoise);
    prevSnr.assign ((size_t) bins, 0.0f);
    rawGain.assign ((size_t) bins, 1.0f);
    gain.assign ((size_t) bins, 1.0f);

    const double hopSeconds = hop / sr;
    riseFactor = (float) std::pow (10.0, noiseRiseDbPerSecond / 10.0 * hopSeconds);
    noiseAverage = (float) (1.0 - std::exp (-hopSeconds * 1000.0 / noiseAverageMs));
    learnFrames = std::max (1, (int) std::lround (initialLearnMs * 0.001 / hopSeconds));
    highPass = dsp::BiquadDesign::highPass (voiceLowHz, sr);
    lowPass = dsp::BiquadDesign::lowPass (voiceHighHz, sr);
    bandStep = (float) (1.0 / (bandFadeMs * 0.001 * sr));
    clearState();
}

void NoiseReductionNode::clearState() noexcept
{
    rnn.reset();
    rnnDry.clear();
    for (int c = 0; c < 2; ++c)
    {
        std::fill (inRing[(size_t) c].begin(), inRing[(size_t) c].end(), 0.0f);
        std::fill (outAcc[(size_t) c].begin(), outAcc[(size_t) c].end(), 0.0f);
        std::fill (outQueue[(size_t) c].begin(), outQueue[(size_t) c].end(), 0.0f);
        for (auto& f : bandFilters[(size_t) c])
            f.reset();
    }
    std::fill (noiseFloor.begin(), noiseFloor.end(), minNoise);
    std::fill (prevSnr.begin(), prevSnr.end(), 0.0f);
    std::fill (gain.begin(), gain.end(), 1.0f);
    inPos = hopCount = outPos = 0;
    framesSeen = 0;
    bandMix = param (voiceBand) >= 0.5f ? 1.0f : 0.0f;
    lastGainDb.store (0.0f, std::memory_order_relaxed);
}

void NoiseReductionNode::processEffect (float* const* ch, int nc, int n) noexcept
{
    // REAL-TIME CRITICAL
    const int m = currentMethod();
    if (m != lastMethod)
    {
        if (lastMethod >= 0)
            clearState();   // different latency and path: start clean (EffectNode keeps it click-free enough)
        lastMethod = m;
    }
    if (m != neural)
        processSpectral (ch, nc, n);
    if (m != spectral)
        processNeural (ch, nc, n);
}

void NoiseReductionNode::processNeural (float* const* ch, int nc, int n) noexcept
{
    // REAL-TIME CRITICAL. Mono in (the voice), the same result on both channels.
    n = std::min (n, (int) rnnMono.size());
    nc = std::min (nc, 2);
    for (int i = 0; i < n; ++i)
    {
        float s = 0.0f;
        for (int c = 0; c < nc; ++c)
            s += ch[c][i];
        rnnMono[(size_t) i] = s / (float) std::max (1, nc);
    }
    rnn.process (rnnMono.data(), rnnOut.data(), n);
    const float floorGain = dsp::dbToGain (-param (reduction));
    const int lat = rnn.getLatencySamples();
    for (int i = 0; i < n; ++i)
    {
        rnnDry.push (rnnMono[(size_t) i]);
        const float y = rnnOut[(size_t) i] * (1.0f - floorGain) + rnnDry.read (lat) * floorGain;
        for (int c = 0; c < nc; ++c)
            ch[c][i] = y;
    }
}

void NoiseReductionNode::processSpectral (float* const* ch, int nc, int n) noexcept
{
    // REAL-TIME CRITICAL
    if (frameSize == 0)
        return;
    nc = std::min (nc, 2);
    const float bandTarget = param (voiceBand) >= 0.5f ? 1.0f : 0.0f;
    for (int i = 0; i < n; ++i)
    {
        // "Voice band only": 24 dB/oct high-pass at 100 Hz + 12 dB/oct
        // low-pass at 9 kHz before the spectral stage (exact and leak-free,
        // unlike zeroing FFT bins). Always computed so switching just ramps.
        if (bandMix != bandTarget)
            bandMix = bandTarget > bandMix ? std::min (bandTarget, bandMix + bandStep) : std::max (bandTarget, bandMix - bandStep);
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            auto& f = bandFilters[(size_t) c];
            const float filtered = f[2].process (lowPass, f[1].process (highPass, f[0].process (highPass, x)));
            inRing[(size_t) c][(size_t) inPos] = x + bandMix * (filtered - x);
        }
        inPos = (inPos + 1) & mask;
        if (++hopCount == hop)
        {
            hopCount = 0;
            processFrame (nc);
            outPos = 0;
        }
        for (int c = 0; c < nc; ++c)
            ch[c][i] = outQueue[(size_t) c][(size_t) outPos];
        ++outPos;
    }
}

void NoiseReductionNode::processFrame (int nc) noexcept
{
    // REAL-TIME CRITICAL. The frame is the last frameSize input samples
    // (oldest at inPos). Output: the next hop finished samples in outQueue.
    for (int c = 0; c < nc; ++c)
    {
        auto& spec = spectrum[(size_t) c];
        const auto& ring = inRing[(size_t) c];
        for (int j = 0; j < frameSize; ++j)
            spec[(size_t) j] = { ring[(size_t) ((inPos + j) & mask)] * window[(size_t) j], 0.0f };
        fft.forward (spec.data());
    }

    const float gMin = std::pow (10.0f, -param (reduction) / 20.0f);
    const float over = std::pow (10.0f, param (threshold) / 10.0f);
    const float hopMs = (float) (1000.0 * hop / sampleRate);
    const float attack = 1.0f - std::exp (-hopMs / attackMs);
    const float rel = 1.0f - std::exp (-hopMs / std::max (1.0f, param (release)));
    const float channelScale = nc == 2 ? 0.5f : 1.0f;
    const bool learning = framesSeen < learnFrames;

    for (int k = 0; k < bins; ++k)
    {
        float p = 0.0f;
        for (int c = 0; c < nc; ++c)
            p += std::norm (spectrum[(size_t) c][(size_t) k]);
        p *= channelScale;

        // Noise estimate: the average of the bin's power while it holds no
        // voice; while it does, it may only creep up (a louder room).
        float& nf = noiseFloor[(size_t) k];
        if (learning)
            nf += (p - nf) / (float) (framesSeen + 1);
        else if (p < speechPresence * nf)
            nf += noiseAverage * (p - nf);
        else
            nf *= riseFactor;
        nf = std::max (nf, minNoise);

        // Wiener gain from the decision-directed a-priori SNR (Ephraim-Malah).
        const float gamma = p / (over * nf);
        const float xi = decisionDirected * prevSnr[(size_t) k] + (1.0f - decisionDirected) * std::max (gamma - 1.0f, 0.0f);
        const float g = xi / (1.0f + xi);
        prevSnr[(size_t) k] = std::min (g * g * gamma, 1.0e6f);
        rawGain[(size_t) k] = std::clamp (g, gMin, 1.0f);
    }
    if (framesSeen < learnFrames)
        ++framesSeen;

    // Smooth across neighbouring bins, then over time (fast open, Release to close).
    double sumGain = 0.0;
    for (int k = 0; k < bins; ++k)
    {
        const float l = rawGain[(size_t) std::max (0, k - 1)], r = rawGain[(size_t) std::min (bins - 1, k + 1)];
        const float target = 0.25f * l + 0.5f * rawGain[(size_t) k] + 0.25f * r;
        float& g = gain[(size_t) k];
        g += (target > g ? attack : rel) * (target - g);
        sumGain += g;
    }
    lastGainDb.store ((float) (20.0 * std::log10 (std::max (1.0e-5, sumGain / bins))), std::memory_order_relaxed);

    // Apply (bin k and its mirror), back to time, window, overlap-add.
    // sqrt-Hann x sqrt-Hann = Hann; 4 overlapping periodic Hann windows sum
    // to 2, and the inverse FFT is unscaled -> 0.5 / frameSize.
    const float scale = 0.5f / (float) frameSize;
    for (int c = 0; c < nc; ++c)
    {
        auto& spec = spectrum[(size_t) c];
        for (int k = 0; k < bins; ++k)
        {
            spec[(size_t) k] *= gain[(size_t) k];
            if (k > 0 && k < frameSize - k)
                spec[(size_t) (frameSize - k)] *= gain[(size_t) k];
        }
        fft.inverse (spec.data());
        auto& acc = outAcc[(size_t) c];
        for (int j = 0; j < frameSize; ++j)
            acc[(size_t) j] += spec[(size_t) j].real() * window[(size_t) j] * scale;
        auto& q = outQueue[(size_t) c];
        std::copy (acc.begin(), acc.begin() + hop, q.begin());
        std::copy (acc.begin() + hop, acc.end(), acc.begin());
        std::fill (acc.end() - hop, acc.end(), 0.0f);
    }
}

} // namespace vc
