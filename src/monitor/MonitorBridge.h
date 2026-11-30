#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

namespace vc {

/** Snapshot of the monitor bridge (any thread). */
struct MonitorBridgeStats
{
    bool consumerActive = false;
    bool running = false;          // past priming, audio flowing
    double sourceRate = 0.0;       // main (voice) device rate
    double monitorRate = 0.0;      // monitor device rate
    double fillMs = 0.0;           // smoothed ring fill = the bridge's own latency
    double targetMs = 0.0;         // the fill the controller aims for
    double correctionPpm = 0.0;    // drift correction, ~2 s average (+ = reading faster): the measured clock difference
    std::uint32_t underruns = 0;   // monitor ran dry (silence + re-prime, target grows)
    std::uint32_t overruns = 0;    // ring full: the main callback dropped frames (monitor stalled)
    std::uint32_t resyncs = 0;     // fill far too high: skipped ahead to the target
    bool resampling() const noexcept { return sourceRate > 0.0 && monitorRate > 0.0 && sourceRate != monitorRate; }
};

/**
    Carries the main output (what Discord/OBS hear) to an optional second
    "monitor" device that runs on its OWN clock.

    - Producer: the main audio callback calls push(). Wait-free: it copies
      into a fixed ring and never waits; if the monitor stalls, frames are
      dropped (counted) and the voice path is unaffected.
    - Consumer: the monitor device's callback calls pull(). It reads with a
      fractional step (cubic interpolation) that is
        nominal (sourceRate / monitorRate) x (1 + drift correction),
      where a PI controller keeps the ring fill at a small target. That
      absorbs clock drift between the two devices (typically < 200 ppm) and
      a different monitor sample rate.
    - Underrun: fade to silence, re-prime, and raise the target (the extra
      latency is reported, never hidden). Way too full: skip ahead.

    The ring and all state are allocated in the constructor: push()/pull()
    never allocate, lock or block. The monitor path is NOT the live path: the
    voice going to Discord/OBS is never resampled or delayed by this.

    Threads: push() + setProducerFormat() on the producer side (the format
    call while the main device is stopped); pull() + prepareConsumer() +
    stopConsumer() on the consumer side (prepare/stop while the monitor
    device is stopped); setGainDb()/getStats() anywhere.
*/
class MonitorBridge
{
public:
    static constexpr int kCapacityFrames = 1 << 16;   // 1.36 s at 48 kHz
    static constexpr double kMaxStep = 8.0;            // source / monitor rate ratio limit
    static constexpr double kMaxCorrection = 0.002;    // +-2000 ppm
    static constexpr double kMaxTargetSeconds = 0.1;

    MonitorBridge();

    // Producer (main device) ----------------------------------------------
    void setProducerFormat (double sampleRate, int blockSize) noexcept;
    /** REAL-TIME SAFE. Mono input is duplicated; channels beyond 2 ignored. */
    void push (const float* const* channels, int numChannels, int numSamples) noexcept;

    // Consumer (monitor device) -------------------------------------------
    void prepareConsumer (double sampleRate, int blockSize) noexcept;
    void stopConsumer() noexcept;
    /** REAL-TIME SAFE. Fills every output channel (stereo pairs repeat). */
    void pull (float* const* out, int numChannels, int numSamples) noexcept;

    // Any thread ----------------------------------------------------------
    void setGainDb (float db) noexcept;
    MonitorBridgeStats getStats() const noexcept;
    /** Target fill expressed as latency (seconds) - the bridge's share of the
        monitor latency. 0 if not prepared. */
    double getTargetLatencySeconds() const noexcept;

private:
    void resetConsumer (std::uint64_t writeIndex) noexcept;
    void computeTarget() noexcept;
    float frameAt (std::uint64_t index, int ch) const noexcept { return ring[(size_t) ((index & mask) * 2 + (std::uint64_t) ch)]; }

    static constexpr std::uint64_t mask = (std::uint64_t) kCapacityFrames - 1;
    std::vector<float> ring;   // interleaved stereo

    // Shared
    std::atomic<std::uint64_t> writeIndex { 0 }, readIndex { 0 };
    std::atomic<bool> consumerActive { false };
    std::atomic<double> producerRate { 0.0 };
    std::atomic<int> producerBlock { 0 };
    std::atomic<std::uint32_t> producerGeneration { 0 };
    std::atomic<std::uint32_t> overruns { 0 };
    std::atomic<float> gainTarget { 1.0f };

    // Consumer-only state
    double consumerRate = 0.0;
    int consumerBlock = 0;
    std::uint32_t seenGeneration = ~0u;
    bool needsReset = true;
    bool primed = false;
    double frac = 0.0;
    double fillEma = 0.0;
    double integral = 0.0;
    double correction = 0.0;
    double correctionAverage = 0.0;   // ~2 s average, for display
    double targetFrames = 0.0;
    double extraTarget = 0.0;   // grown by underruns
    float gain = 1.0f;
    float fade = 0.0f;          // 0..1 fade-in after (re)priming
    float lastOut[2] {};

    // Stats (written by the consumer)
    std::atomic<double> statFill { 0.0 }, statTarget { 0.0 }, statCorrection { 0.0 }, statConsumerRate { 0.0 };
    std::atomic<bool> statRunning { false };
    std::atomic<std::uint32_t> underruns { 0 }, resyncs { 0 };
};

} // namespace vc
