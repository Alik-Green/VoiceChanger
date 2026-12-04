#pragma once

#include "AudioView.h"
#include "Events.h"

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vc {

enum class ParamKind { continuous, toggle, choice };

/** What a port carries: audio (kGraphChannels channels), trigger events, or a
    control value (D40): a number per sample (degrees, Hz, 0..1...) carried in
    an audio-sized buffer, both channels equal. Control wires drive settings
    (pitch -> direction, LFO -> pan) and never count for latency. */
enum class PortKind { audio, event, control };

/** Short user-facing name of a port kind ("audio", "trigger", "control"). */
inline const char* portKindName (PortKind k) noexcept
{
    return k == PortKind::event ? "trigger" : k == PortKind::control ? "control" : "audio";
}

/** Describes one node parameter. UIs are generated from these, so adding a
    node or effect type needs no UI code. */
struct ParamDescriptor
{
    std::string id;
    std::string name;
    float minValue = 0.0f;
    float maxValue = 1.0f;
    float defaultValue = 0.0f;
    float step = 0.0f;            // 0 = continuous
    std::string unit;             // "dB", "Hz", "st", "%", "ms", ...
    ParamKind kind = ParamKind::continuous;
    std::vector<std::string> choices;   // for ParamKind::choice; value = index
    bool requiresRebuild = false;       // changing it needs a new node instance (off the audio thread)
    bool logScale = false;              // UI hint (frequencies)
    bool hasCentre = false;             // UI hint: value at the knob's mid position (wide ranges)
    float centre = 0.0f;
    std::string group;                  // UI grouping hint, e.g. "Peak 1"

    float clamp (float v) const noexcept { return v < minValue ? minValue : (v > maxValue ? maxValue : v); }

    static ParamDescriptor number (std::string id, std::string name, float mn, float mx, float def,
                                   float step = 0.0f, std::string unit = {}, std::string group = {})
    {
        ParamDescriptor d;
        d.id = std::move (id);
        d.name = std::move (name);
        d.minValue = mn;
        d.maxValue = mx;
        d.defaultValue = def;
        d.step = step;
        d.unit = std::move (unit);
        d.group = std::move (group);
        return d;
    }

    static ParamDescriptor toggle (std::string id, std::string name, bool def, std::string group = {})
    {
        auto d = number (std::move (id), std::move (name), 0.0f, 1.0f, def ? 1.0f : 0.0f, 1.0f, {}, std::move (group));
        d.kind = ParamKind::toggle;
        return d;
    }

    static ParamDescriptor choice (std::string id, std::string name, std::vector<std::string> options, int def,
                                   std::string group = {}, bool rebuild = false)
    {
        auto d = number (std::move (id), std::move (name), 0.0f, (float) options.size() - 1.0f, (float) def, 1.0f, {}, std::move (group));
        d.kind = ParamKind::choice;
        d.choices = std::move (options);
        d.requiresRebuild = rebuild;
        return d;
    }

    ParamDescriptor& withLog() { logScale = true; return *this; }
    /** Knob mid position shows `c` (finer control below it); min < c < max. */
    ParamDescriptor& withCentre (float c) { hasCentre = true; centre = c; return *this; }
};

/**
    A processing node in the voice graph.

    Threading contract
      - Constructor, prepare(), reset(): message thread, while the node is NOT
        being processed (device stopped, or node not yet in a running plan).
      - process(), canSkip(): audio thread. REAL-TIME SAFE: no allocation,
        locks, I/O or logging.
      - setParameter()/getParameter()/setBypassed(): any thread (atomics).
      - getLatencySamples(): any thread; must be cheap and lock-free.

    Ports: a node declares how many input and output ports it has. Each port
    carries kGraphChannels channels. Multi-input nodes (mixer, add) are
    expressed with several input ports.
*/
class IAudioNode
{
public:
    virtual ~IAudioNode() = default;

    virtual const char* getTypeId() const noexcept = 0;
    virtual int getNumInputPorts() const noexcept = 0;
    virtual int getNumOutputPorts() const noexcept = 0;

    /** Allocate everything the node needs for blocks up to maxBlockSize. */
    virtual void prepare (double sampleRate, int maxBlockSize) = 0;

    /** REAL-TIME CRITICAL. inputs.size() == getNumInputPorts(),
        outputs.size() == getNumOutputPorts(). Views may alias (in-place). */
    virtual void process (const std::vector<AudioView>& inputs,
                          std::vector<AudioView>& outputs,
                          int numSamples) noexcept = 0;

    virtual void reset() noexcept {}

    /** Algorithmic latency added by this node right now (0 for zero-latency nodes). */
    virtual int getLatencySamples() const noexcept { return 0; }

    /** Intentional, audible delay that is part of the effect (echo time, chorus
        delay). NOT latency: it is never compensated and never counted in the
        latency readout, but graph alignment can show it. */
    virtual int getCreativeDelaySamples() const noexcept { return 0; }

    /** True if the node may process with output port 0 aliasing input port 0. */
    virtual bool supportsInPlace() const noexcept { return true; }

    //--- Port details (D23) -----------------------------------------------
    /** Audio (default) or trigger events. Wires only join ports of the same kind. */
    virtual PortKind getInputPortKind (int /*port*/) const noexcept { return PortKind::audio; }
    virtual PortKind getOutputPortKind (int /*port*/) const noexcept { return PortKind::audio; }
    /** Short labels for the editor ("A", "Trigger"); "" = none. */
    virtual std::string getInputPortName (int /*port*/) const { return {}; }
    virtual std::string getOutputPortName (int /*port*/) const { return {}; }

    /** Set by the executor right before process() (audio thread). */
    void setEventIo (const EventIo* io) noexcept { eventIo = io; }

    //--- Text properties (keywords, sound references, subgraph links) -------
    /** Ids of the node's text properties (persisted in the graph JSON "props"). */
    virtual std::vector<std::string> getTextPropertyIds() const { return {}; }
    /** Message thread. Nodes hand the value to the audio thread lock-free. */
    virtual void setTextProperty (const std::string& /*id*/, const std::string& /*value*/) {}
    virtual std::string getTextProperty (const std::string& /*id*/) const { return {}; }

    /** Live readout for the inspector ("Pitch now: 212 Hz"); "" = none. Message thread. */
    virtual std::string getReadout() const { return {}; }

    /** Whether the user can bypass this node. */
    virtual bool isBypassable() const noexcept { return false; }

    /** Message thread: which output ports have at least one wire (bit i =
        port i), told by GraphRuntime whenever a graph is applied. The node may
        still be running in the previous plan, so store it atomically. */
    virtual void setConnectedOutputs (std::uint32_t /*mask*/) noexcept {}

    /** True when the node is a no-op for this block and the executor should
        SKIP it entirely (no processing, no latency). Default: bypassed.
        Nodes override this to also report e.g. "all EQ bands disabled". */
    virtual bool canSkip() const noexcept { return isBypassable() && isBypassActive(); }

    /** The node's own (persisted) bypass switch. */
    void setBypassed (bool b) noexcept { bypassed.store (b, std::memory_order_relaxed); }
    bool isBypassed() const noexcept { return bypassed.load (std::memory_order_relaxed); }

    /** Temporary bypass from outside (the global "Bypass effects" switch). Not
        persisted and independent of setBypassed(), so turning global bypass off
        restores each effect's own state. */
    void setSuspended (bool s) noexcept { suspended.store (s, std::memory_order_relaxed); }
    bool isSuspended() const noexcept { return suspended.load (std::memory_order_relaxed); }

    /** REAL-TIME SAFE. What processing should honour: own bypass OR suspended. */
    bool isBypassActive() const noexcept { return isBypassed() || isSuspended(); }

    //==========================================================================
    const std::vector<ParamDescriptor>& getParameterDescriptors() const noexcept { return descriptors; }

    /** Thread-safe. Returns false for an unknown id. Value is clamped. */
    bool setParameter (std::string_view id, float value) noexcept
    {
        const int i = indexOf (id);
        if (i < 0)
            return false;
        values[(size_t) i].store (descriptors[(size_t) i].clamp (value), std::memory_order_relaxed);
        parameterChanged (i);
        return true;
    }

    /** Thread-safe. Returns the default (or 0) for an unknown id. */
    float getParameter (std::string_view id) const noexcept
    {
        const int i = indexOf (id);
        return i < 0 ? 0.0f : values[(size_t) i].load (std::memory_order_relaxed);
    }

    int indexOf (std::string_view id) const noexcept
    {
        for (size_t i = 0; i < descriptors.size(); ++i)
            if (descriptors[i].id == id)
                return (int) i;
        return -1;
    }

protected:
    /** Constructor-only: declare a parameter. Returns its index. */
    int addParameter (ParamDescriptor d)
    {
        descriptors.push_back (std::move (d));
        auto fresh = std::make_unique<std::atomic<float>[]> (descriptors.size());
        for (size_t i = 0; i + 1 < descriptors.size(); ++i)
            fresh[i].store (values[i].load());
        fresh[descriptors.size() - 1].store (descriptors.back().defaultValue);
        values = std::move (fresh);
        return (int) descriptors.size() - 1;
    }

    /** REAL-TIME SAFE read of a parameter by index. */
    float param (int index) const noexcept { return values[(size_t) index].load (std::memory_order_relaxed); }

    /** Hook called after setParameter (any thread; keep it lock-free). */
    virtual void parameterChanged (int /*index*/) noexcept {}

    /** REAL-TIME SAFE. Events arriving at input `port` this block (null = none). */
    const EventBuffer* eventInput (int port) const noexcept
    {
        return eventIo != nullptr && port >= 0 && port < eventIo->numInputs ? eventIo->inputs[port] : nullptr;
    }
    /** REAL-TIME SAFE. The (already cleared) buffer for output `port` (null if unconnected-free). */
    EventBuffer* eventOutput (int port) const noexcept
    {
        return eventIo != nullptr && port >= 0 && port < eventIo->numOutputs ? eventIo->outputs[port] : nullptr;
    }

private:
    std::vector<ParamDescriptor> descriptors;
    std::unique_ptr<std::atomic<float>[]> values;
    std::atomic<bool> bypassed { false };
    std::atomic<bool> suspended { false };
    const EventIo* eventIo = nullptr;
};

} // namespace vc
