#pragma once

#include "dsp/DelayLine.h"

#include <array>
#include <memory>

namespace vc {

/**
    A pitch-shifting engine, independent of the graph. PitchShiftNode owns one
    per mode; other nodes (e.g. a future neural voice's pitch control) can use
    the same engines.

    Threading: prepare() allocates (message thread, not while processing).
    Everything else is REAL-TIME SAFE.
*/
class IPitchShifter
{
public:
    virtual ~IPitchShifter() = default;

    virtual const char* getName() const noexcept = 0;
    /** Allocates for up to 2 channels and blocks of `maxBlockSize`. */
    virtual void prepare (double sampleRate, int maxBlockSize) = 0;
    virtual void reset() noexcept = 0;
    /** Constant for a prepared engine (samples). */
    virtual int getLatencySamples() const noexcept = 0;
    virtual bool supportsFormants() const noexcept = 0;
    /** Cheap to call every block: engines skip work when nothing changed. */
    virtual void setShift (float semitones, float formantSemitones, bool preserveFormants) noexcept = 0;
    /** `in` and `out` must not alias. Both have `numChannels` (1 or 2) channels. */
    virtual void process (const float* const* in, float* const* out, int numChannels, int n) noexcept = 0;
};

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

/** GranularShifter as an IPitchShifter ("Fast (granular)"). */
class GranularPitchShifter final : public IPitchShifter
{
public:
    const char* getName() const noexcept override { return "Fast (granular)"; }
    void prepare (double sampleRate, int) override { shifter.prepare (sampleRate); }
    void reset() noexcept override { shifter.clear(); }
    int getLatencySamples() const noexcept override { return shifter.getLatencySamples(); }
    bool supportsFormants() const noexcept override { return false; }
    void setShift (float semitones, float, bool) noexcept override;
    void process (const float* const* in, float* const* out, int numChannels, int n) noexcept override
    {
        shifter.process (in, out, numChannels, n);
    }

private:
    GranularShifter shifter;
    float lastSemitones = 1.0e9f;
};

/**
    Signalsmith Stretch (MIT) as an IPitchShifter. `blockSeconds` /
    `intervalSeconds` set the STFT; computation is split across callbacks
    (see PitchShiftNode::configureModes for why). Latency is what the library
    reports (inputLatency + outputLatency), measured equal in CI.
*/
class SignalsmithShifter final : public IPitchShifter
{
public:
    SignalsmithShifter (const char* name, double blockSeconds, double intervalSeconds, int seed);
    ~SignalsmithShifter() override;

    const char* getName() const noexcept override { return name; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    int getLatencySamples() const noexcept override { return latency; }
    bool supportsFormants() const noexcept override { return true; }
    void setShift (float semitones, float formantSemitones, bool preserveFormants) noexcept override;
    void process (const float* const* in, float* const* out, int numChannels, int n) noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    const char* name;
    double block, interval;
    int latency = 0;
    float lastShift = 1.0e9f, lastFormant = 1.0e9f;
    bool lastPreserve = false;
};

} // namespace vc
