#pragma once

#include "graph/IAudioNode.h"
#include "dsp/PitchDetector.h"
#include "dsp/Svf.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>

namespace vc {

/**
    Control nodes (D40): they make, shape and use CONTROL values - numbers
    that change over time (a direction in degrees, a pitch in Hz, a level
    0..1) carried on square ports. A control output writes its value into
    both channels of an audio-sized buffer every sample; a control input
    that isn't wired falls back to the node's own setting.

    All REAL-TIME SAFE in process(); readouts are atomics.
*/
namespace control {
/** Value of control input `in` at sample i, or `fallback` when unwired (or not a number). */
inline float at (const AudioView& in, int i, float fallback) noexcept
{
    if (! in.connected || in.numChannels <= 0)
        return fallback;
    const float v = in.channels[0][i];
    return std::isfinite (v) ? v : fallback;
}
/** True if every sample of `v` is finite. Nodes with feedback state call it
    after processing: a NaN / inf that got in resets them (never stuck). */
bool isFinite (const AudioView& v, int n) noexcept;
/** The guard: resets `node` and silences `out` when `out` isn't finite. */
template <typename Node>
void guard (Node& node, AudioView& out, int n) noexcept
{
    if (! isFinite (out, n))
    {
        node.reset();
        out.clear (n);
    }
}
/** Writes a constant over n samples of both channels. */
void fill (AudioView& out, float v, int n) noexcept;
/** Writes v[i] into both channels (v = out.channels[0] is fine). */
void finish (AudioView& out, int n) noexcept;
/** "123.4", "-12", "0.25" - short value text for readouts. */
std::string format (float v);
} // namespace control

/** Base for nodes whose outputs are all control values: never skipped,
    value readout. */
class ControlNodeBase : public IAudioNode
{
public:
    bool supportsInPlace() const noexcept override { return false; }
    bool canSkip() const noexcept override { return false; }
    std::string getReadout() const override { return "Value now: " + control::format (shown.load (std::memory_order_relaxed)); }

protected:
    void show (float v) noexcept { shown.store (v, std::memory_order_relaxed); }
    std::atomic<float> shown { 0.0f };
};

/** A knob as a control value. */
class ValueNode final : public ControlNodeBase
{
public:
    ValueNode();
    const char* getTypeId() const noexcept override { return "ctl_value"; }
    int getNumInputPorts() const noexcept override { return 0; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getOutputPortName (int) const override { return "Value"; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override { now = param (value); }
    void process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Param { value, glide };

private:
    double rate = 48000.0;
    float now = 0.0f;
};

/** Low-frequency oscillator: a value that swings between From and To. */
class LfoNode final : public ControlNodeBase
{
public:
    LfoNode();
    const char* getTypeId() const noexcept override { return "ctl_lfo"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 0 ? PortKind::event : PortKind::control; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Restart" : "Rate"; }
    std::string getOutputPortName (int) const override { return "Value"; }
    void prepare (double sr, int) override { rate = sr; reset(); }
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Shape { sine, triangle, sawUp, sawDown, square, randomSteps, randomSmooth };
    enum Param { shape, rateHz, from, to, phaseDeg };

private:
    float nextRandom() noexcept;
    double rate = 48000.0, phase = 0.0;
    float held = 0.0f, previous = 0.0f;
    std::uint32_t seed = 0x2545F491u;
};

/** Audio level -> control value. */
class EnvelopeFollowerNode final : public ControlNodeBase
{
public:
    EnvelopeFollowerNode();
    const char* getTypeId() const noexcept override { return "ctl_envelope"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getOutputPortName (int) const override { return "Level"; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override { env = 0.0f; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Output { linear, decibels };
    enum Param { attackMs, releaseMs, output, gainDb };

private:
    double rate = 48000.0;
    float env = 0.0f;
};

/** Audio pitch -> control value (Hz or note number) and "voiced" 0/1. */
class PitchFollowerNode final : public ControlNodeBase
{
public:
    PitchFollowerNode();
    const char* getTypeId() const noexcept override { return "ctl_pitch"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 2; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getOutputPortName (int p) const override { return p == 0 ? "Pitch" : "Voiced"; }
    std::string getReadout() const override;
    void prepare (double sr, int) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Unit { hertz, note };
    enum Param { unit, hold, smoothMs, idleValue };

private:
    dsp::PitchDetector detector;
    double rate = 48000.0;
    float target = 0.0f, now = 0.0f, voiced = 0.0f;
    std::atomic<bool> voicedShown { false };
    bool any = false;
};

/** Maps a value from one range to another (pitch 80-400 Hz -> -90..90 degrees). */
class MapRangeNode final : public ControlNodeBase
{
public:
    MapRangeNode();
    const char* getTypeId() const noexcept override { return "ctl_map"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::control; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int) const override { return "In"; }
    std::string getOutputPortName (int) const override { return "Out"; }
    std::string getReadout() const override;
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Curve { linear, smooth, exponential, logarithmic };
    enum Param { inMin, inMax, outMin, outMax, curve, clamp };
    /** The mapping (tests). */
    static float map (float x, float inLo, float inHi, float outLo, float outHi, int curve, bool clampIt) noexcept;

private:
    std::atomic<float> inShown { 0.0f };
};

/** Arithmetic on two values. */
class ControlMathNode final : public ControlNodeBase
{
public:
    ControlMathNode();
    const char* getTypeId() const noexcept override { return "ctl_math"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::control; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int p) const override { return p == 0 ? "A" : "B"; }
    std::string getOutputPortName (int) const override { return "Out"; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Op { add, subtract, multiply, divide, minimum, maximum, average, absolute, negate, wrapAngle };
    enum Param { op, a, b };
    static float apply (int op, float a, float b) noexcept;
};

/** Smooths a value (glide) or limits how fast it may change. Angle mode
    takes the short way round (170 -> -170 goes through 180, not 0). */
class SmoothNode final : public ControlNodeBase
{
public:
    SmoothNode();
    const char* getTypeId() const noexcept override { return "ctl_smooth"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::control; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int) const override { return "In"; }
    std::string getOutputPortName (int) const override { return "Out"; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override { primed = false; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Mode { glide, slew };
    enum Param { mode, timeMs, ratePerSec, angle };

private:
    double rate = 48000.0;
    float now = 0.0f;
    bool primed = false;
};

/** Trigger -> value: On value while the trigger is on, Off value otherwise, with ramps. */
class TriggerToValueNode final : public ControlNodeBase
{
public:
    TriggerToValueNode();
    const char* getTypeId() const noexcept override { return "ctl_from_trigger"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::event; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int) const override { return "Trigger"; }
    std::string getOutputPortName (int) const override { return "Value"; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override { on = false; primed = false; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Param { offValue, onValue, riseMs, fallMs };

private:
    double rate = 48000.0;
    float now = 0.0f;
    bool on = false, primed = false;
};

/** Holds its input's value each time a trigger arrives. */
class SampleHoldNode final : public ControlNodeBase
{
public:
    SampleHoldNode();
    const char* getTypeId() const noexcept override { return "ctl_hold"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 0 ? PortKind::control : PortKind::event; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int p) const override { return p == 0 ? "In" : "Sample"; }
    std::string getOutputPortName (int) const override { return "Held"; }
    void prepare (double, int) override {}
    void reset() noexcept override { primed = false; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Param { initial };

private:
    float held = 0.0f;
    bool primed = false;
};

/** A new random value on each trigger (and/or every few seconds), with glide. */
class RandomValueNode final : public ControlNodeBase
{
public:
    RandomValueNode();
    const char* getTypeId() const noexcept override { return "ctl_random"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::event; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int) const override { return "Next"; }
    std::string getOutputPortName (int) const override { return "Value"; }
    void prepare (double sr, int) override { rate = sr; reset(); }
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Param { minValue, maxValue, everySec, glideMs };

private:
    void pick() noexcept;
    double rate = 48000.0, sincePick = 0.0;
    float target = 0.0f, now = 0.0f;
    std::uint32_t seed = 0x9E3779B9u;
};

/** Value -> trigger: on while the value is above (or below) a threshold. */
class ValueTriggerNode final : public ControlNodeBase
{
public:
    ValueTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_value"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::control; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::event; }
    std::string getInputPortName (int) const override { return "Value"; }
    std::string getOutputPortName (int) const override { return "Trigger"; }
    std::string getReadout() const override;
    void prepare (double, int) override {}
    void reset() noexcept override { on = false; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Mode { above, below };
    enum Param { mode, threshold, hysteresis };

private:
    bool on = false;
    std::atomic<bool> onShown { false };
};

//==============================================================================
/** Audio x control value: a volume a control can move (VCA). */
class ControlGainNode final : public IAudioNode
{
public:
    ControlGainNode();
    const char* getTypeId() const noexcept override { return "ctl_gain"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 1 ? PortKind::control : PortKind::audio; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : "Gain"; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override { now = -1.0f; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Mode { linear, decibels };
    enum Param { mode, gainDb };

private:
    double rate = 48000.0;
    float now = -1.0f;
};

/** Resonant filter whose cutoff a control value can sweep. */
class SweepFilterNode final : public IAudioNode
{
public:
    SweepFilterNode();
    const char* getTypeId() const noexcept override { return "ctl_filter"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 1 ? PortKind::control : PortKind::audio; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : "Cutoff"; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double sr, int) override { rate = sr; reset(); }
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Type { lowPass, highPass, bandPass, notch };
    enum Param { type, cutoff, resonance };

private:
    double rate = 48000.0;
    dsp::Svf svf[kGraphChannels];
    float cutNow = -1.0f;
};

/** Test tones and noise; the pitch can come from a control value. */
class ToneGeneratorNode final : public IAudioNode
{
public:
    ToneGeneratorNode();
    const char* getTypeId() const noexcept override { return "tone"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::control; }
    std::string getInputPortName (int) const override { return "Pitch"; }
    bool isBypassable() const noexcept override { return true; }
    bool canSkip() const noexcept override { return false; }   // input 0 is a control port: never copied to the output
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Wave { sine, triangle, square, saw, whiteNoise, pinkNoise };
    enum Param { wave, frequency, levelDb };

private:
    double rate = 48000.0, phase = 0.0;
    float pink[7] {};
    float levelNow = 0.0f;
    std::uint32_t seed = 0x1234567u;
};

} // namespace vc
