#pragma once

#include "graph/IAudioNode.h"
#include "dsp/PitchDetector.h"
#include "nodes/VoiceIsolation.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace vc {

/**
    Trigger nodes (D23): "if this happens, then do that".

    DETECTORS listen to audio and send trigger events. They sit inline:
    audio passes through unchanged (in place, zero latency) and a second
    output, "Trigger", carries the events. So a detector can go anywhere in a
    chain without splitting the signal.

    LOGIC nodes shape events (delay, toggle, every Nth, chance, cooldown,
    hold, and/or) and have only trigger ports.

    All process() code is REAL-TIME SAFE.
*/

//==============================================================================
/** "On after the condition held for `attack`, off after it was false for
    `release`" (both in samples). Emits events at the chunk end. */
struct ConditionTracker
{
    bool on = false;
    int count = 0;

    void reset() noexcept { on = false; count = 0; }
    /** Returns true when the state changed (event pushed at `offset`). */
    bool step (bool condition, int chunk, int attack, int release, int offset, EventBuffer* out) noexcept
    {
        if (condition == on)
        {
            count = 0;
            return false;
        }
        count += chunk;
        if (count < (on ? release : attack))
            return false;
        on = condition;
        count = 0;
        if (out != nullptr)
            out->push (offset, on ? 1.0f : 0.0f);
        return true;
    }
};

/** Momentary events: "on", then "off" `length` samples later (across
    blocks). Per block: begin(n), any number of fire() in offset order, end().
    Events come out sorted by offset. */
struct PulseGenerator
{
    int remaining = 0;   // pending "off" in a later block: samples from this block's start + 1
    int offAt = -1;      // pending "off" inside the current block

    void reset() noexcept { remaining = 0; offAt = -1; }
    void begin (int n) noexcept
    {
        offAt = -1;
        if (remaining <= 0)
            return;
        if (remaining <= n)
        {
            offAt = remaining - 1;
            remaining = 0;
        }
        else
        {
            remaining -= n;
        }
    }
    void fire (int offset, int n, int length, EventBuffer* out) noexcept
    {
        bool wasOn = remaining > 0;
        if (offAt >= 0)
        {
            if (offAt <= offset)
            {
                if (out != nullptr)
                    out->pushOff (offAt);
            }
            else
            {
                wasOn = true;
            }
            offAt = -1;
        }
        if (wasOn && out != nullptr)
            out->pushOff (offset);   // retrigger: close the previous pulse
        remaining = 0;
        if (out != nullptr)
            out->pushOn (offset);
        const int end = offset + (length < 1 ? 1 : length);
        if (end < n)
            offAt = end;
        else
            remaining = end - n + 1;
    }
    void end (EventBuffer* out) noexcept
    {
        if (offAt >= 0 && out != nullptr)
            out->pushOff (offAt);
        offAt = -1;
    }
    bool isOn() const noexcept { return remaining > 0 || offAt >= 0; }
};

//==============================================================================
/** Base for detectors: audio in -> audio out (unchanged) + trigger out. */
class DetectorNode : public IAudioNode
{
public:
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 2; }
    PortKind getOutputPortKind (int port) const noexcept override { return port == 1 ? PortKind::event : PortKind::audio; }
    std::string getOutputPortName (int port) const override { return port == 1 ? "Trigger" : ""; }
    bool isBypassable() const noexcept override { return true; }

    void prepare (double sampleRate, int maxBlockSize) final;
    void reset() noexcept final;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept final;

    /** Whether the trigger is "on" right now (UI lamp). Any thread. */
    bool isActive() const noexcept { return active.load (std::memory_order_relaxed); }
    /** "On" events sent since prepare (tests, UI). */
    int getFireCount() const noexcept { return fires.load (std::memory_order_relaxed); }

protected:
    virtual void prepareDetector (double sampleRate, int maxBlockSize) = 0;
    virtual void resetDetector() noexcept = 0;
    /** REAL-TIME CRITICAL. `mono` is the input mixed to mono. `out` may be null. */
    virtual void detect (const float* mono, int n, EventBuffer* out) noexcept = 0;

    double sampleRate = 48000.0;
    int msToSamples (float ms) const noexcept { return (int) (ms * 0.001 * sampleRate); }

private:
    std::vector<float> mono;
    std::atomic<bool> active { false };
    std::atomic<int> fires { 0 };
};

//==============================================================================
/** Level: on while the input is louder (or quieter) than a threshold. */
class LevelTriggerNode final : public DetectorNode
{
public:
    LevelTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_level"; }
    std::string getReadout() const override;
    enum Param { mode, threshold, minTime, holdTime };

protected:
    void prepareDetector (double, int) override {}
    void resetDetector() noexcept override;
    void detect (const float* mono, int n, EventBuffer* out) noexcept override;

private:
    float env = 0.0f;
    ConditionTracker tracker;
    std::atomic<float> levelDb { -100.0f };
};

/** Pitch: on while the voice's pitch is above / below / between limits. */
class PitchTriggerNode final : public DetectorNode
{
public:
    PitchTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_pitch"; }
    std::string getReadout() const override;
    enum Param { mode, freq, freq2, minTime, holdTime };

protected:
    void prepareDetector (double sampleRate, int maxBlockSize) override;
    void resetDetector() noexcept override;
    void detect (const float* mono, int n, EventBuffer* out) noexcept override;

private:
    dsp::PitchDetector detector;
    ConditionTracker tracker;
    int sinceUpdate = 0;
    std::atomic<float> hzNow { 0.0f };
};

/** Voice activity: on while someone is speaking (RNNoise's neural voice
    detector, so steady noise, music and clicks don't count). */
class VoiceTriggerNode final : public DetectorNode
{
public:
    VoiceTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_voice"; }
    std::string getReadout() const override;
    enum Param { threshold, minTime, holdTime };

protected:
    void prepareDetector (double sampleRate, int maxBlockSize) override;
    void resetDetector() noexcept override;
    void detect (const float* mono, int n, EventBuffer* out) noexcept override;

private:
    RnnoiseStream stream;
    ConditionTracker tracker;
    std::atomic<float> vadNow { 0.0f };
};

/** Clap / hit: a short event when a sudden loud sound starts. */
class OnsetTriggerNode final : public DetectorNode
{
public:
    OnsetTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_onset"; }
    std::string getReadout() const override;
    enum Param { kind, sensitivity, floorDb, cooldown };

protected:
    void prepareDetector (double sampleRate, int maxBlockSize) override;
    void resetDetector() noexcept override;
    void detect (const float* mono, int n, EventBuffer* out) noexcept override;

private:
    float fast = 0.0f, slow = 0.0f, hpState = 0.0f, hpPrev = 0.0f;
    int sinceFire = 1 << 30;
    int warmup = 0;
    PulseGenerator pulse;
};

//==============================================================================
/** Base for nodes with only trigger ports. Not bypassable. */
class EventLogicNode : public IAudioNode
{
public:
    explicit EventLogicNode (int inputs = 1) : numInputs (inputs) {}
    int getNumInputPorts() const noexcept override { return numInputs; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::event; }
    PortKind getOutputPortKind (int) const noexcept override { return PortKind::event; }
    std::string getInputPortName (int port) const override;
    std::string getOutputPortName (int) const override { return "Trigger"; }
    bool supportsInPlace() const noexcept override { return false; }

    void prepare (double sampleRate, int maxBlockSize) override;
    void process (const std::vector<AudioView>&, std::vector<AudioView>&, int numSamples) noexcept final;

    bool isActive() const noexcept { return active.load (std::memory_order_relaxed); }

protected:
    /** REAL-TIME CRITICAL. `out` may be null (nothing connected). */
    virtual void run (int n, EventBuffer* out) noexcept = 0;
    double sampleRate = 48000.0;
    int msToSamples (float ms) const noexcept { return (int) (ms * 0.001 * sampleRate); }
    /** Tracks the output state for the UI lamp (call after run). */
    void noteOutput (const EventBuffer* out) noexcept;

private:
    const int numInputs;
    std::atomic<bool> active { false };
};

/** Timer: an event every N seconds (while Running is on). */
class TimerTriggerNode final : public EventLogicNode
{
public:
    TimerTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_timer"; }
    int getNumInputPorts() const noexcept override { return 0; }
    void reset() noexcept override { elapsed = 0; pulse.reset(); }
    enum Param { interval, running };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    long long elapsed = 0;
    PulseGenerator pulse;
};

/** Button: fires when you click it in the inspector (testing, manual cues). */
class ButtonTriggerNode final : public EventLogicNode
{
public:
    ButtonTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_button"; }
    int getNumInputPorts() const noexcept override { return 0; }
    void reset() noexcept override { pulse.reset(); }
    /** Any thread: fire once (next block). */
    void press() noexcept { pending.fetch_add (1, std::memory_order_relaxed); }

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    std::atomic<int> pending { 0 };
    PulseGenerator pulse;
};

/** Delay: every event, later. */
class TriggerDelayNode final : public EventLogicNode
{
public:
    TriggerDelayNode();
    const char* getTypeId() const noexcept override { return "trig_delay"; }
    void reset() noexcept override { count = 0; now = 0; }
    enum Param { time };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    struct Pending { long long due; float value; };
    static constexpr int capacity = 64;
    Pending queue[capacity] {};
    int count = 0;
    long long now = 0;
};

/** Toggle: each "on" flips the output between on and off. */
class ToggleTriggerNode final : public EventLogicNode
{
public:
    ToggleTriggerNode() = default;
    const char* getTypeId() const noexcept override { return "trig_toggle"; }
    void reset() noexcept override { state = false; }

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    bool state = false;
};

/** Every Nth: lets one event in N through. */
class CounterTriggerNode final : public EventLogicNode
{
public:
    CounterTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_counter"; }
    void reset() noexcept override { seen = 0; passing = false; }
    std::string getReadout() const override;
    enum Param { every };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    int seen = 0;
    bool passing = false;
    std::atomic<int> shown { 0 };
};

/** Chance: lets each event through with a probability. */
class ChanceTriggerNode final : public EventLogicNode
{
public:
    ChanceTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_chance"; }
    void reset() noexcept override { passing = false; }
    enum Param { chance };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    std::uint32_t rng = 0x9e3779b9u;
    bool passing = false;
};

/** Cooldown: ignores events that come too soon after the last one let through. */
class CooldownTriggerNode final : public EventLogicNode
{
public:
    CooldownTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_cooldown"; }
    void reset() noexcept override { since = 1LL << 40; passing = false; }
    enum Param { time };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    long long since = 1LL << 40;
    bool passing = false;
};

/** Hold: stays on for a set time after each "on" (turns a momentary event
    into "for 3 seconds"). */
class HoldTriggerNode final : public EventLogicNode
{
public:
    HoldTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_hold"; }
    void reset() noexcept override { remaining = 0; on = false; }
    enum Param { time, retrigger };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    bool on = false;
    long long remaining = 0;   // samples until "off", counted from the last event (while on)
};

/** Logic: combines two triggers (both / either / only one / A without B / not A). */
class LogicTriggerNode final : public EventLogicNode
{
public:
    LogicTriggerNode();
    const char* getTypeId() const noexcept override { return "trig_logic"; }
    std::string getInputPortName (int port) const override { return port == 0 ? "A" : "B"; }
    void reset() noexcept override { a = b = false; out = false; started = false; }
    enum Param { mode };

protected:
    void run (int n, EventBuffer* out) noexcept override;

private:
    bool a = false, b = false, out = false, started = false;
    bool evaluate() const noexcept;
};

} // namespace vc
