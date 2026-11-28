#pragma once

#include <atomic>

namespace vc {

/**
    Tier A mic -> output path (Phase 1). Copies input to output sample-for-sample.

    Zero algorithmic latency by construction: no FIFO, no lookahead, no block
    accumulation, no thread hop. getLatencySamples() is always 0.

    Mute is applied with a short linear gain ramp so it never clicks. While the
    gain is steady at 1.0 the path is a pure copy (bit-exact). While steady at
    0.0 the output is cleared.

    Threading: setMuted() may be called from any thread (atomic). prepare() and
    reset() run on the message thread while the device is stopped. process()
    runs on the audio thread only.

    Channel mapping:
      - equal channel counts           -> per-channel copy
      - mono input, multi-channel out  -> mono duplicated to every output
      - otherwise                      -> min(in, out) copied, extra outputs cleared
      - null channel pointers are treated as silence (input) / skipped (output)
*/
class PassthroughProcessor
{
public:
    static constexpr double defaultRampMs = 5.0;

    void prepare (double sampleRate, int maxBlockSize) noexcept;
    void reset() noexcept;

    /** Thread-safe. Takes effect at the start of the next block, ramped. */
    void setMuted (bool shouldBeMuted) noexcept { muteRequested.store (shouldBeMuted, std::memory_order_relaxed); }
    bool isMuted() const noexcept { return muteRequested.load (std::memory_order_relaxed); }

    /** REAL-TIME CRITICAL: no allocation, no locks, no I/O, no logging. */
    void process (const float* const* input, int numInputChannels,
                  float* const* output, int numOutputChannels,
                  int numSamples) noexcept;

    /** Always 0: this path adds no algorithmic latency. */
    static constexpr int getLatencySamples() noexcept { return 0; }

    double getSampleRate() const noexcept { return sampleRate; }
    int getRampLengthSamples() const noexcept { return rampLengthSamples; }

private:
    void copyChannels (const float* const* input, int numIn,
                       float* const* output, int numOut, int numSamples) noexcept;

    double sampleRate = 48000.0;
    int maxBlockSize = 0;
    int rampLengthSamples = 240;
    float currentGain = 1.0f;          // audio thread only
    std::atomic<bool> muteRequested { false };
};

} // namespace vc
