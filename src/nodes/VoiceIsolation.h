#pragma once

#include "EffectNode.h"
#include "dsp/DelayLine.h"
#include "dsp/StreamResampler.h"

#include <atomic>
#include <vector>

struct DenoiseState;

namespace vc {

/**
    RNNoise at any device rate (D25). RNNoise is a small recurrent neural
    network (Xiph, 2017) trained to keep speech and remove everything else,
    including NON-steady noise (keyboard, mouse clicks, dogs, traffic) that a
    spectral noise filter can't learn. It runs on 10 ms frames of 48 kHz mono.

    The stream resamples to 48 kHz when the device runs at another rate,
    collects 480-sample frames, runs the network and resamples back. Output
    is delayed by a fixed getLatencySamples() (959 samples = 20 ms at
    48 kHz: one frame of buffering plus RNNoise's own one-frame overlap).
    Each frame also gives a voice-activity probability (0..1).

    prepare() allocates (message thread); process() is REAL-TIME SAFE.
*/
class RnnoiseStream
{
public:
    RnnoiseStream() = default;
    ~RnnoiseStream();
    RnnoiseStream (const RnnoiseStream&) = delete;
    RnnoiseStream& operator= (const RnnoiseStream&) = delete;

    /** `audioOut` false = analysis only (voice activity), no output path. */
    void prepare (double hostRate, int maxBlock, bool audioOut);
    void reset() noexcept;

    /** REAL-TIME SAFE. `out` may be null in analysis-only mode. */
    void process (const float* in, float* out, int n) noexcept;

    int getLatencySamples() const noexcept { return latency; }
    /** Voice probability of the latest frame (0..1). */
    float getVoiceProbability() const noexcept { return vad; }
    /** Frames processed since reset (tests). */
    long long getFrameCount() const noexcept { return frames; }

    static constexpr int kFrame = 480;

private:
    DenoiseState* state = nullptr;
    dsp::StreamResampler up, down;
    std::vector<float> in48, frameIn, frameOut, out48, hostRing;
    int frameFill = 0, out48Count = 0;
    int ringSize = 0, ringWrite = 0, ringRead = 0;
    int prefill = 0, latency = 0;
    bool audio = true;
    float vad = 0.0f;
    long long frames = 0;
};

/**
    Voice Isolation (neural): RNNoise on the voice, mono out (the mic is
    mono; both channels get the result). Reduction caps how far noise is
    turned down (100 dB = all the way); "Mute between words" also closes when
    the network hears no voice. Adds 20 ms of latency (reported, measured).
*/
class VoiceIsolationNode final : public EffectNode
{
public:
    VoiceIsolationNode();
    const char* getTypeId() const noexcept override { return "voice_isolation"; }
    int getLatencySamples() const noexcept override { return stream.getLatencySamples(); }
    std::string getReadout() const override;
    enum Param { reduction, gateBetweenWords, gateThreshold };

    float getVoiceProbability() const noexcept { return vadNow.load (std::memory_order_relaxed); }

protected:
    void prepareEffect (double sampleRate, int maxBlockSize) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int numChannels, int n) noexcept override;

private:
    RnnoiseStream stream;
    dsp::DelayLine dry;
    std::vector<float> mono, denoised;
    float gateGain = 1.0f;
    int gateHold = 0;
    std::atomic<float> vadNow { 0.0f };
};

} // namespace vc
