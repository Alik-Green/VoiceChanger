#include "SoundMatch.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>

namespace vc {

namespace {
// A frame is "sound" (not silence) above this MFCC log energy: about
// -55 dBFS of pre-emphasised signal over a 25 ms frame.
constexpr float kFloorLogEnergy = -6.7f;
// Average per-step DTW cost (Euclidean distance of c1..c12) that counts as a
// perfect match and as no match at all (calibrated on recorded speech, see
// test sound_match_finds_the_reference_in_speech).
constexpr float kPerfectCost = 5.0f, kNoMatchCost = 22.0f;
// A pause in the reference vs. a pause in the live sound costs this (the
// background noise in each is different and shouldn't count).
constexpr float kPauseCost = 1.0f;
// Pauses: reference frames > 20 dB below its loudest; live frames < 7 dB
// above the tracked background level.
constexpr float kRefPauseLn = 4.6f, kLivePauseLn = 1.6f;
} // namespace

float SoundMatchNode::similarityFromCost (float c) noexcept
{
    return 100.0f * std::clamp (1.0f - (c - kPerfectCost) / (kNoMatchCost - kPerfectCost), 0.0f, 1.0f);
}

SoundMatchNode::SoundMatchNode()
{
    addParameter (ParamDescriptor::number ("similarity", "Match at", 30.0f, 99.0f, 70.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("cooldown_ms", "Cooldown", 100.0f, 10000.0f, 1000.0f, 1.0f, "ms").withCentre (2000.0f));
}

SoundMatchNode::~SoundMatchNode()
{
    pending.store (nullptr);
    active = nullptr;
}

void SoundMatchNode::prepareDetector (double sr, int maxBlockSize)
{
    resampler.prepare (sr, (double) dsp::MfccExtractor::kRate, maxBlockSize);
    resampled.assign ((size_t) resampler.maxOutputFor (maxBlockSize) + 8, 0.0f);
    mfcc.prepare();
    for (auto* v : { &cost, &prevCost })
        v->assign (kMaxFrames, 0.0f);
    for (auto* v : { &start, &prevStart, &len, &prevLen })
        v->assign (kMaxFrames, 0);
    activeRing.assign (kHistory, 0);
    recBuffer.assign ((size_t) dsp::MfccExtractor::kRate * 3, 0.0f);
}

void SoundMatchNode::resetDetector() noexcept
{
    resampler.reset();
    mfcc.reset();
    std::fill (cost.begin(), cost.end(), 0.0f);
    std::fill (prevCost.begin(), prevCost.end(), 1.0e30f);
    std::fill (activeRing.begin(), activeRing.end(), 0);
    frameIndex = 0;
    noiseFloor = kFloorLogEnergy;
    framesSinceFire = 1 << 20;
    armed = true;
    recentBest = 0.0f;
    recentAge = 0;
    pulse.reset();
}

void SoundMatchNode::detect (const float* x, int n, EventBuffer* out) noexcept
{
    // REAL-TIME CRITICAL
    if (auto* p = pending.exchange (nullptr, std::memory_order_acq_rel))
    {
        active = p;
        usedGeneration.store (p->generation, std::memory_order_release);
        std::fill (prevCost.begin(), prevCost.end(), 1.0e30f);
        armed = true;
    }

    const int m = resampler.process (x, n, resampled.data(), (int) resampled.size());

    if (recState.load (std::memory_order_acquire) == 1)
    {
        const int take = std::min (m, recTarget - recFill);
        std::copy (resampled.begin(), resampled.begin() + take, recBuffer.begin() + recFill);
        recFill += take;
        if (recFill >= recTarget)
            recState.store (2, std::memory_order_release);
    }

    pulse.begin (n);
    const int M = active != nullptr ? (int) active->frames.size() : 0;
    const float threshold = param (similarity);
    const int coolFrames = (int) (param (cooldown) / 10.0f);
    Frame f;
    float logE = 0.0f;
    for (int k = 0; k < m; ++k)
    {
        if (! mfcc.push (resampled[(size_t) k], f, logE))
            continue;
        const long long t = frameIndex++;
        // Background level: follows drops at once, rises ~1 dB/s.
        noiseFloor = logE < noiseFloor ? logE : noiseFloor + 0.0023f;
        const bool livePause = logE < std::max (kFloorLogEnergy, noiseFloor + kLivePauseLn);
        activeRing[(size_t) (t & (kHistory - 1))] = livePause ? 0 : 1;
        if (framesSinceFire < (1 << 20))
            ++framesSinceFire;
        if (M == 0)
            continue;

        // SPRING column update: cost[j] = d(t, j) + min(cost[j-1], prev[j], prev[j-1]).
        const auto& q = active->frames;
        for (int j = 0; j < M; ++j)
        {
            float d = kPauseCost;
            if (! (livePause && active->quiet[(size_t) j] != 0))
            {
                d = 0.0f;
                for (int c = 0; c < dsp::MfccExtractor::kCoeffs; ++c)
                {
                    const float diff = f[(size_t) c] - q[(size_t) j][(size_t) c];
                    d += diff * diff;
                }
                d = std::sqrt (d);
            }
            if (j == 0)
            {
                cost[0] = d;              // a match may start at any live frame
                start[0] = (int) (t & 0x3fffffff);
                len[0] = 1;
                continue;
            }
            float best = cost[(size_t) j - 1];
            int src = 0;                 // 0 vertical, 1 horizontal, 2 diagonal
            if (prevCost[(size_t) j] < best) { best = prevCost[(size_t) j]; src = 1; }
            if (prevCost[(size_t) j - 1] <= best) { best = prevCost[(size_t) j - 1]; src = 2; }
            cost[(size_t) j] = d + best;
            const auto& sv = src == 0 ? start : prevStart;
            const auto& lv = src == 0 ? len : prevLen;
            const size_t sj = src == 1 ? (size_t) j : (size_t) j - 1;
            start[(size_t) j] = sv[sj];
            len[(size_t) j] = lv[sj] + 1;
        }

        // Score the path that ends here (the whole reference matched).
        const int segment = (int) (t & 0x3fffffff) - start[(size_t) M - 1] + 1;
        float sim = 0.0f;
        if (segment >= M / 2 && segment <= std::min (2 * M, kHistory))
        {
            int sound = 0;
            for (int s = 0; s < segment; ++s)
                sound += activeRing[(size_t) ((t - s) & (kHistory - 1))];
            if (sound * 2 >= segment)
                sim = similarityFromCost (cost[(size_t) M - 1] / (float) std::max (1, len[(size_t) M - 1]));
        }

        if (sim > recentBest || recentAge > 50)
        {
            recentBest = sim;
            recentAge = 0;
        }
        ++recentAge;

        if (sim >= threshold && armed && framesSinceFire >= coolFrames)
        {
            const int offset = std::clamp ((int) ((long long) k * n / std::max (1, m)), 0, n - 1);
            pulse.fire (offset, n, std::max (1, (int) (0.01 * sampleRate)), out);
            framesSinceFire = 0;
            armed = false;
        }
        else if (sim < threshold - 10.0f)
        {
            armed = true;
        }

        std::swap (cost, prevCost);
        std::swap (start, prevStart);
        std::swap (len, prevLen);
    }
    pulse.end (out);
    recentSimilarity.store (recentBest, std::memory_order_relaxed);
}

//==============================================================================
void SoundMatchNode::publish (std::unique_ptr<Template> t)
{
    std::lock_guard<std::mutex> l (ownedLock);
    t->generation = nextGeneration++;
    referenceFrames.store ((int) t->frames.size(), std::memory_order_relaxed);
    pending.store (t.get(), std::memory_order_release);
    owned.push_back (std::move (t));
    // Templates older than the one the audio thread uses now are never used
    // again (it only moves forward), so they can go.
    const auto used = usedGeneration.load (std::memory_order_acquire);
    owned.erase (std::remove_if (owned.begin(), owned.end() - 1,
                                 [used] (const std::unique_ptr<Template>& p) { return p->generation < used; }),
                 owned.end() - 1);
}

std::string SoundMatchNode::setReference (const float* samples, int numSamples, double rate)
{
    if (samples == nullptr || numSamples <= 0 || rate <= 0.0)
        return "The recording is empty.";
    // To 16 kHz (offline: the whole sound in one go, plus a flush).
    dsp::StreamResampler rs;
    rs.prepare (rate, (double) dsp::MfccExtractor::kRate, numSamples + 64);
    std::vector<float> in ((size_t) numSamples + 64, 0.0f);
    std::copy (samples, samples + numSamples, in.begin());
    std::vector<float> at16 ((size_t) rs.maxOutputFor (numSamples + 64) + 8);
    at16.resize ((size_t) rs.process (in.data(), (int) in.size(), at16.data(), (int) at16.size()));

    dsp::MfccExtractor ex;
    ex.prepare();
    std::vector<Frame> frames;
    std::vector<float> energy;
    Frame f;
    float logE = 0.0f;
    for (float s : at16)
        if (ex.push (s, f, logE))
        {
            frames.push_back (f);
            energy.push_back (logE);
        }
    if (frames.empty())
        return "The recording is too short.";
    const float peak = *std::max_element (energy.begin(), energy.end());
    if (peak < kFloorLogEnergy + 1.0f)
        return "The recording is too quiet.";
    // Trim silence (more than ~35 dB below the loudest frame) at both ends.
    const float keep = std::max (kFloorLogEnergy, peak - 8.0f);
    size_t first = 0, last = frames.size() - 1;
    while (first < last && energy[first] < keep) ++first;
    while (last > first && energy[last] < keep) --last;
    auto t = std::make_unique<Template>();
    t->frames.assign (frames.begin() + (std::ptrdiff_t) first, frames.begin() + (std::ptrdiff_t) last + 1);
    if (t->frames.size() > (size_t) kMaxFrames)
        t->frames.resize ((size_t) kMaxFrames);
    for (size_t i = 0; i < t->frames.size(); ++i)
        t->quiet.push_back (energy[first + i] < std::max (kFloorLogEnergy, peak - kRefPauseLn) ? 1 : 0);
    if (t->frames.size() < 8)
        return "The sound is too short (needs at least 0.1 s).";
    publish (std::move (t));
    lastError.clear();
    return {};
}

std::string SoundMatchNode::loadReference (const std::string& path)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    const juce::File file (juce::String::fromUTF8 (path.c_str()));
    if (! file.existsAsFile())
        return "Sound file not found: " + file.getFileName().toStdString();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr || reader->sampleRate <= 0.0)
        return "Can't read " + file.getFileName().toStdString() + " (not a supported sound file).";
    const int n = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 10.0));
    juce::AudioBuffer<float> buf ((int) std::max (1u, reader->numChannels), n);
    reader->read (&buf, 0, n, 0, true, true);
    std::vector<float> mono ((size_t) n, 0.0f);
    for (int c = 0; c < buf.getNumChannels(); ++c)
        for (int i = 0; i < n; ++i)
            mono[(size_t) i] += buf.getSample (c, i) / (float) buf.getNumChannels();
    return setReference (mono.data(), n, reader->sampleRate);
}

void SoundMatchNode::setTextProperty (const std::string& id, const std::string& value)
{
    if (id != "sound" || value == soundPath)
        return;
    soundPath = value;
    if (value.empty())
    {
        publish (std::make_unique<Template>());
        lastError.clear();
        return;
    }
    lastError = loadReference (value);
}

std::string SoundMatchNode::getTextProperty (const std::string& id) const
{
    return id == "sound" ? soundPath : std::string();
}

void SoundMatchNode::startRecording (double seconds) noexcept
{
    if (recBuffer.empty())
        return;   // not prepared
    recTarget = std::clamp ((int) (seconds * dsp::MfccExtractor::kRate), 1, (int) recBuffer.size());
    recFill = 0;
    recState.store (1, std::memory_order_release);
}

std::vector<float> SoundMatchNode::takeRecording()
{
    if (recState.load (std::memory_order_acquire) != 2)
        return {};
    std::vector<float> r (recBuffer.begin(), recBuffer.begin() + recFill);
    recState.store (0, std::memory_order_release);
    return r;
}

std::string SoundMatchNode::getReadout() const
{
    if (! lastError.empty())
        return lastError;
    if (isRecording())
        return "Recording... make the sound now";
    const int frames = getReferenceFrames();
    if (frames == 0)
        return "No reference yet: record one or choose a sound file";
    char buf[96];
    std::snprintf (buf, sizeof (buf), "Reference %.1f s. Best match now: %d %%", frames * 0.01,
                   (int) std::lround (getRecentSimilarity()));
    return buf;
}

} // namespace vc
