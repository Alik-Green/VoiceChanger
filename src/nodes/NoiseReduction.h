#pragma once

#include "EffectNode.h"
#include "dsp/Biquad.h"
#include "dsp/Fft.h"
#include "dsp/DelayLine.h"
#include "nodes/VoiceIsolation.h"

#include <array>
#include <atomic>
#include <vector>

namespace vc {

/**
    Noise Reduction: removes steady background noise (fans, hiss, hum, room
    tone) and keeps the voice. Category "Cleanup".

    Method: short-time spectral noise suppression. The signal is cut into
    overlapping frames (~11 ms, 75 % overlap, sqrt-Hann analysis and synthesis
    windows -> exact reconstruction when nothing is removed). Per frequency bin:
      - Noise estimate: the average power while the bin holds no voice (power
        under 4x the estimate); while it does, the estimate may only creep up
        (~3 dB/s), so a changed room is learned within seconds and speech
        pauses keep it honest. The first 250 ms are a plain average. No
        "learn" button.
      - Gain: Wiener gain from the decision-directed a-priori SNR
        (Ephraim-Malah), which keeps the leftover noise smooth instead of
        "musical". Threshold scales the noise estimate (higher = removes
        more, may thin quiet speech); Reduction is the most a bin is turned
        down. Gains are smoothed across neighbouring bins, open fast (word
        onsets) and close with Release.
      - Both channels get the same gains (stereo image kept).
    "Voice band only" also filters the input to 100 Hz - 9 kHz (24 dB/oct
    high-pass, 12 dB/oct low-pass: rumble, hum and hiss outside speech) - a
    simple voice-isolation mode. It switches with a 20 ms ramp.

    LATENCY: frame size - 1 samples (511 at 44.1/48 kHz = ~10.6 ms; the frame
    doubles with the rate, so ~10.6 ms at 96 kHz too). Reported through
    getLatencySamples() and measured by a test. Switched off it is skipped
    (latency 0), like every effect.

    All buffers are allocated in prepare(); processing is allocation-free.
*/
class NoiseReductionNode final : public EffectNode
{
public:
    NoiseReductionNode();
    const char* getTypeId() const noexcept override { return "noise_reduction"; }
    /** Spectral: frame - 1. Voice isolation: RNNoise's 20 ms. Both: the sum. */
    int getLatencySamples() const noexcept override;

    enum Param { reduction, threshold, release, voiceBand, method };
    enum Method { spectral, neural, both };

    /** Frame size for a sample rate (power of two, ~10.7 ms). */
    static int frameSizeFor (double sampleRate) noexcept;

    /** Test hook: average gain (dB) applied in the last frame, 0 = nothing removed. */
    float lastAverageGainDb() const noexcept { return lastGainDb.load (std::memory_order_relaxed); }

protected:
    void prepareEffect (double sampleRate, int maxBlockSize) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int numChannels, int n) noexcept override;

private:
    void processFrame (int numChannels) noexcept;
    void processSpectral (float* const* ch, int numChannels, int n) noexcept;
    void processNeural (float* const* ch, int numChannels, int n) noexcept;
    int currentMethod() const noexcept;

    // Neural voice isolation (RNNoise, D25).
    RnnoiseStream rnn;
    dsp::DelayLine rnnDry;
    std::vector<float> rnnMono, rnnOut;
    int lastMethod = -1;

    int frameSize = 0, hop = 0, bins = 0, mask = 0;
    dsp::Fft fft;
    std::vector<float> window;                              // sqrt-Hann (periodic)
    std::array<std::vector<float>, 2> inRing, outAcc, outQueue;
    std::array<std::vector<dsp::Fft::Complex>, 2> spectrum;
    std::vector<float> noiseFloor, prevSnr, rawGain, gain;
    int inPos = 0, hopCount = 0, outPos = 0;
    int framesSeen = 0, learnFrames = 1;
    float riseFactor = 1.0f;                               // noise estimate growth per frame (voice present)
    float noiseAverage = 0.0f;                             // noise estimate smoothing per frame (no voice)
    dsp::BiquadCoeffs highPass, lowPass;
    std::array<std::array<dsp::BiquadState, 3>, 2> bandFilters;   // per channel: HP, HP, LP
    float bandMix = 0.0f, bandStep = 0.0f;
    std::atomic<float> lastGainDb { 0.0f };
};

} // namespace vc
