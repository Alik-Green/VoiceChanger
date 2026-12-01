#pragma once

#include "graph/IAudioNode.h"

#include <atomic>
#include <cstdint>
#include <string>

namespace vc {

class SoundboardEngine;

/** A short string the message thread writes and the audio thread reads
    without locks (seqlock over atomic words, so it is race-free). */
class SharedText
{
public:
    static constexpr int capacity = 64;   // bytes including the terminating NUL

    /** Message thread (single writer). Truncates to 63 bytes. */
    void set (const std::string& s) noexcept;
    /** Any thread. `dst` gets `capacity` bytes, NUL-terminated. */
    void read (char* dst) const noexcept;
    std::string get() const;

private:
    static constexpr int words = capacity / 8;
    std::atomic<std::uint64_t> data[words] {};
    std::atomic<std::uint32_t> version { 0 };
};

/**
    Action nodes (D23): the "then do that" end of a trigger.

    App actions (play a soundboard sound, mute, change voice, show a message)
    run on the message thread: the node pushes an AppAction into the queue
    from NodeContext and AudioEngine::tick() carries it out (~30 times a
    second, so up to ~35 ms after the trigger). Audio actions (Trigger Gate,
    Switch) act on the audio itself, sample-accurately.
*/
class AppActionNodeBase : public IAudioNode
{
public:
    explicit AppActionNodeBase (AppActionQueue* q) : queue (q) {}
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 0; }
    PortKind getInputPortKind (int) const noexcept override { return PortKind::event; }
    std::string getInputPortName (int) const override { return "Trigger"; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>&, std::vector<AudioView>&, int) noexcept override;
    std::string getReadout() const override;

    int getSentCount() const noexcept { return sent.load (std::memory_order_relaxed); }

protected:
    /** REAL-TIME CRITICAL: one input event. Fill `a` and return true to send it. */
    virtual bool onEvent (const TriggerEvent& e, AppAction& a) noexcept = 0;

private:
    AppActionQueue* queue;
    std::atomic<int> sent { 0 };
};

/**
    Play sound: plays / stops a soundboard pad, and outputs it.

    The pad plays on the node's OWN soundboard bus and comes out of its Sound
    output port, so it can be wired anywhere (an effect, a mixer, an output),
    without a Soundboard node. With nothing wired to Sound, the pad plays on the
    soundboard mix instead, which goes to the output even when the graph has no
    Soundboard node. Zero latency (the trigger itself takes up to ~35 ms: the
    pad is looked up on the message thread).
*/
class PlaySoundActionNode final : public AppActionNodeBase
{
public:
    explicit PlaySoundActionNode (AppActionQueue* q, SoundboardEngine* sb = nullptr);
    const char* getTypeId() const noexcept override { return "act_sound"; }
    int getNumOutputPorts() const noexcept override { return 1; }
    std::string getOutputPortName (int) const override { return "Sound"; }
    bool supportsInPlace() const noexcept override { return false; }   // input 0 is a trigger port
    // Bypass stops new triggers but lets playing sounds finish on the port.
    bool canSkip() const noexcept override { return false; }
    void setConnectedOutputs (std::uint32_t mask) noexcept override { wired.store ((mask & 1u) != 0, std::memory_order_relaxed); }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    std::uint32_t getBus() const noexcept { return bus; }
    bool isOutputWired() const noexcept { return wired.load (std::memory_order_relaxed); }
    std::vector<std::string> getTextPropertyIds() const override { return { "pad" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;
    enum Param { action };

protected:
    bool onEvent (const TriggerEvent& e, AppAction& a) noexcept override;

private:
    SharedText pad;   // pad id ("pad_3")
    SoundboardEngine* soundboard;
    const std::uint32_t bus;
    std::atomic<bool> wired { false };
};

/** App action: mute, bypass, next / previous voice. */
class AppActionNode final : public AppActionNodeBase
{
public:
    explicit AppActionNode (AppActionQueue* q);
    const char* getTypeId() const noexcept override { return "act_app"; }
    enum Param { action };

protected:
    bool onEvent (const TriggerEvent& e, AppAction& a) noexcept override;
};

/** Show message: a notification in the app (handy to test triggers). */
class NotifyActionNode final : public AppActionNodeBase
{
public:
    explicit NotifyActionNode (AppActionQueue* q) : AppActionNodeBase (q) {}
    const char* getTypeId() const noexcept override { return "act_notify"; }
    std::vector<std::string> getTextPropertyIds() const override { return { "message" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;

protected:
    bool onEvent (const TriggerEvent& e, AppAction& a) noexcept override;

private:
    SharedText message;
};

//==============================================================================
/** Trigger gate: lets audio through (or mutes / ducks it) while triggered. */
class TriggerGateNode final : public IAudioNode
{
public:
    TriggerGateNode();
    const char* getTypeId() const noexcept override { return "act_gate"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int port) const noexcept override { return port == 1 ? PortKind::event : PortKind::audio; }
    std::string getInputPortName (int port) const override { return port == 1 ? "Trigger" : ""; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept override;
    std::string getReadout() const override;
    enum Param { mode, closedLevel, fade };

private:
    double sampleRate = 48000.0;
    bool triggered = false, toggled = false;
    float gain = -1.0f;   // < 0: not started
    std::atomic<bool> openNow { false };
};

/** Switch: plays input A, or B while triggered (or toggled). */
class TriggerSwitchNode final : public IAudioNode
{
public:
    TriggerSwitchNode();
    const char* getTypeId() const noexcept override { return "act_switch"; }
    int getNumInputPorts() const noexcept override { return 3; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int port) const noexcept override { return port == 2 ? PortKind::event : PortKind::audio; }
    std::string getInputPortName (int port) const override { return port == 0 ? "A" : port == 1 ? "B" : "Trigger"; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept override;
    std::string getReadout() const override;
    enum Param { mode, fade };

private:
    double sampleRate = 48000.0;
    bool triggered = false, toggled = false;
    float pos = 0.0f;   // 0 = A, 1 = B
    std::atomic<bool> onB { false };
};

} // namespace vc
