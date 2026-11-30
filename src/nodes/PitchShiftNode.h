#pragma once

#include "EffectNode.h"
#include "dsp/DelayLine.h"

#include <array>
#include <memory>

namespace vc {

/**
    Two-tap granular pitch shifter (rotating delay-line taps with triangular
    crossfades). Very cheap, latency = window / 2, no formant control, some
    "chorusy" artefacts on big shifts. REAL-TIME SAFE after prepare().
*/
class GranularShifter
{
public:
    void prepare (double sampleRate, double windowMs = 24.0);
    void clear() noexcept;
    void setRatio (float r) noexcept { ratio = r; }
    int getLatencySamples() const noexcept { return window / 2; }
    /** REAL-TIME CRITICAL: in may alias out. */
    void process (const float* const* in, float* const* out, int numChannels, int n) noexcept;

private:
    std::array<dsp::DelayLine, 2> lines;
    int window = 1024;
    float ratio = 1.0f;
    double phase = 0.0;
};

/**
    Pitch shift. Modes (each reports its own latency; CI measures it with a
    cross-correlation test and checks it equals the reported value):
      0 Lowest latency  - Signalsmith Stretch, 16 ms blocks (20 ms latency)
      1 Balanced        - Stretch, 40 ms blocks (50 ms latency)
      2 Best quality    - Stretch, 96 ms blocks (120 ms latency)
      3 Fast (granular) - GranularShifter (lowest latency, no formants)
    The Stretch modes spread each frame's work over several callbacks
    (splitComputation) to keep the worst block short; see configureModes().
    Semitones + cents, formant shift and "preserve formants" (Stretch modes).
    Dry/wet below 100 %: the dry path is DELAYED by the pitch latency so both
    stay aligned (no comb filtering); so the whole path then has that latency.
    All engines are allocated in prepare(); switching modes is allocation-free.
*/
class PitchShiftNode final : public EffectNode
{
public:
    PitchShiftNode();
    ~PitchShiftNode() override;
    const char* getTypeId() const noexcept override { return "pitch_shift"; }
    int getLatencySamples() const noexcept override;

    enum Param { semitones, cents, formant, preserveFormants, mode, mix };
    enum Mode { lowest, balanced, best, granular, numModes };
    static const char* modeName (int m) noexcept;
    /** Latency of a mode at the prepared rate (samples). */
    int latencyForMode (int m) const noexcept;

protected:
    void prepareEffect (double sampleRate, int maxBlockSize) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int numChannels, int n) noexcept override;

private:
    struct Stretchers;
    std::unique_ptr<Stretchers> stretch;
    GranularShifter granularShifter;
    void configureModes (double sampleRate);
    std::array<int, numModes> latencies {};
    std::array<std::vector<float>, 2> inCopy;
    std::array<dsp::DelayLine, 2> dryDelay;
    int activeMode = -1;
    float lastShift = 1.0e9f, lastFormant = 1.0e9f;
    bool lastPreserve = false;
};

} // namespace vc
