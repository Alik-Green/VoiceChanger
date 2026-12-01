#include "VoiceIsolation.h"

#include <rnnoise.h>

#include <algorithm>
#include <cmath>
#include <mutex>

extern "C" void rnnoise_vc_reset (DenoiseState* st);   // cmake/ThirdPartyVoice.cmake

namespace vc {

namespace {
/** RNNoise builds its FFT tables lazily on the first frame (allocation, not
    thread-safe). Run one frame here, on the message thread, before any
    stream reaches the audio thread. */
void warmUpRnnoiseOnce()
{
    static std::once_flag once;
    std::call_once (once, []
    {
        if (auto* st = rnnoise_create (nullptr))
        {
            float in[RnnoiseStream::kFrame] = {}, out[RnnoiseStream::kFrame] = {};
            rnnoise_process_frame (st, out, in);
            rnnoise_destroy (st);
        }
    });
}
} // namespace

RnnoiseStream::~RnnoiseStream()
{
    if (state != nullptr)
        rnnoise_destroy (state);
}

void RnnoiseStream::prepare (double hostRate, int maxBlock, bool audioOut)
{
    warmUpRnnoiseOnce();
    if (state == nullptr)
        state = rnnoise_create (nullptr);
    audio = audioOut;
    maxBlock = std::max (1, maxBlock);
    up.prepare (hostRate, 48000.0, maxBlock);
    in48.assign ((size_t) up.maxOutputFor (maxBlock) + 8, 0.0f);
    frameIn.assign (kFrame, 0.0f);
    frameOut.assign (kFrame, 0.0f);

    const double r = hostRate / 48000.0;
    if (audio)
    {
        down.prepare (48000.0, hostRate, kFrame * 4 + 64);
        out48.assign ((size_t) kFrame * 4 + 64, 0.0f);
        // Enough queued output that a block never waits for the next frame
        // (479 samples at 48 kHz; resampler hold-back + a margin otherwise).
        prefill = up.isPassthrough() ? kFrame - 1 : (int) std::ceil ((kFrame - 1 + 2 * dsp::StreamResampler::kHalf) * r) + 8;
        const double total = prefill + kFrame * r + up.getDelayInputSamples() + down.getDelayInputSamples() * r;
        latency = (int) std::lround (total);
        ringSize = prefill + maxBlock + (int) std::ceil (kFrame * 2 * r) + 256;
        hostRing.assign ((size_t) ringSize, 0.0f);
    }
    else
    {
        prefill = latency = 0;
        ringSize = 0;
        hostRing.clear();
    }
    reset();
}

void RnnoiseStream::reset() noexcept
{
    if (state != nullptr)
        rnnoise_vc_reset (state);   // no allocation (rnnoise_init would calloc)
    up.reset();
    down.reset();
    frameFill = 0;
    out48Count = 0;
    std::fill (hostRing.begin(), hostRing.end(), 0.0f);
    ringRead = 0;
    ringWrite = ringSize > 0 ? prefill % ringSize : 0;
    vad = 0.0f;
    frames = 0;
}

void RnnoiseStream::process (const float* in, float* out, int n) noexcept
{
    // REAL-TIME CRITICAL
    if (state == nullptr)
    {
        if (out != nullptr)
            std::fill (out, out + n, 0.0f);
        return;
    }
    const int m = up.process (in, n, in48.data(), (int) in48.size());
    for (int i = 0; i < m; ++i)
    {
        frameIn[(size_t) frameFill++] = in48[(size_t) i] * 32768.0f;
        if (frameFill < kFrame)
            continue;
        frameFill = 0;
        vad = rnnoise_process_frame (state, frameOut.data(), frameIn.data());
        ++frames;
        if (! audio)
            continue;
        for (int k = 0; k < kFrame; ++k)
            frameOut[(size_t) k] *= (1.0f / 32768.0f);
        // 48 kHz frame -> device rate -> host ring.
        const int got = down.process (frameOut.data(), kFrame, out48.data(), (int) out48.size());
        for (int k = 0; k < got; ++k)
        {
            hostRing[(size_t) ringWrite] = out48[(size_t) k];
            ringWrite = (ringWrite + 1) % ringSize;
        }
    }
    if (! audio || out == nullptr)
        return;
    for (int i = 0; i < n; ++i)
    {
        if (ringRead == ringWrite)
        {
            out[i] = 0.0f;   // underrun (never with the prefill above; tests check)
            continue;
        }
        out[i] = hostRing[(size_t) ringRead];
        ringRead = (ringRead + 1) % ringSize;
    }
}

//==============================================================================
VoiceIsolationNode::VoiceIsolationNode()
{
    addParameter (ParamDescriptor::number ("reduction_db", "Reduction", 0.0f, 100.0f, 100.0f, 1.0f, "dB"));
    addParameter (ParamDescriptor::toggle ("gate", "Mute between words", false));
    addParameter (ParamDescriptor::number ("gate_threshold", "Voice threshold", 5.0f, 95.0f, 50.0f, 1.0f, "%"));
}

void VoiceIsolationNode::prepareEffect (double sr, int maxBlockSize)
{
    stream.prepare (sr, maxBlockSize, true);
    dry.prepare (stream.getLatencySamples() + 8);
    mono.assign ((size_t) maxBlockSize, 0.0f);
    denoised.assign ((size_t) maxBlockSize, 0.0f);
}

void VoiceIsolationNode::clearState() noexcept
{
    stream.reset();
    dry.clear();
    gateGain = 1.0f;
    gateHold = 0;
}

void VoiceIsolationNode::processEffect (float* const* ch, int nc, int n) noexcept
{
    n = std::min (n, (int) mono.size());
    for (int i = 0; i < n; ++i)
    {
        float s = 0.0f;
        for (int c = 0; c < nc; ++c)
            s += ch[c][i];
        mono[(size_t) i] = s / (float) std::max (1, nc);
    }
    stream.process (mono.data(), denoised.data(), n);
    const float v = stream.getVoiceProbability();
    vadNow.store (v, std::memory_order_relaxed);

    const float red = param (reduction);
    const float floorGain = red >= 99.5f ? 0.0f : dsp::dbToGain (-red);
    const bool gate = param (gateBetweenWords) >= 0.5f;
    const bool voice = v * 100.0f >= param (gateThreshold);
    if (voice)
        gateHold = (int) (0.25 * sampleRate);
    const float open = dsp::envCoeff (3.0f, sampleRate), close = dsp::envCoeff (60.0f, sampleRate);
    const int latency = stream.getLatencySamples();
    for (int i = 0; i < n; ++i)
    {
        dry.push (mono[(size_t) i]);
        const float d = latency > 0 ? dry.read (latency) : mono[(size_t) i];
        if (gateHold > 0)
            --gateHold;
        const float target = ! gate || gateHold > 0 ? 1.0f : 0.0f;
        gateGain = target + (target > gateGain ? open : close) * (gateGain - target);
        const float y = (denoised[(size_t) i] * (1.0f - floorGain) + d * floorGain) * gateGain;
        for (int c = 0; c < nc; ++c)
            ch[c][i] = y;
    }
}

std::string VoiceIsolationNode::getReadout() const
{
    return "Voice now: " + std::to_string ((int) std::lround (getVoiceProbability() * 100.0f)) + " %";
}

} // namespace vc
