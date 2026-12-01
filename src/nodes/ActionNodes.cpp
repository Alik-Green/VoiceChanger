#include "ActionNodes.h"

#include "dsp/GainSmoother.h"
#include "sound/SoundboardEngine.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vc {

//==============================================================================
void SharedText::set (const std::string& s) noexcept
{
    char buf[capacity] = {};
    std::memcpy (buf, s.data(), std::min (s.size(), (size_t) capacity - 1));
    version.fetch_add (1, std::memory_order_acq_rel);   // odd: writing
    for (int w = 0; w < words; ++w)
    {
        std::uint64_t v;
        std::memcpy (&v, buf + w * 8, 8);
        data[w].store (v, std::memory_order_relaxed);
    }
    version.fetch_add (1, std::memory_order_release);   // even: stable
}

void SharedText::read (char* dst) const noexcept
{
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        const auto v1 = version.load (std::memory_order_acquire);
        if (v1 & 1u)
            continue;
        for (int w = 0; w < words; ++w)
        {
            const auto v = data[w].load (std::memory_order_relaxed);
            std::memcpy (dst + w * 8, &v, 8);
        }
        std::atomic_thread_fence (std::memory_order_acquire);
        if (version.load (std::memory_order_relaxed) == v1)
            break;
    }
    dst[capacity - 1] = 0;
}

std::string SharedText::get() const
{
    char buf[capacity];
    read (buf);
    return buf;
}

//==============================================================================
void AppActionNodeBase::process (const std::vector<AudioView>&, std::vector<AudioView>&, int) noexcept
{
    // REAL-TIME CRITICAL
    const auto* in = eventInput (0);
    if (in == nullptr || isBypassActive())
        return;
    for (int e = 0; e < in->count; ++e)
    {
        AppAction a;
        a.source = (std::uint32_t) reinterpret_cast<std::uintptr_t> (this);
        if (! onEvent (in->events[e], a))
            continue;
        if (queue != nullptr && queue->push (a))
            sent.fetch_add (1, std::memory_order_relaxed);
    }
}

std::string AppActionNodeBase::getReadout() const
{
    const int n = getSentCount();
    return n == 0 ? std::string ("Not triggered yet") : "Triggered " + std::to_string (n) + (n == 1 ? " time" : " times");
}

//==============================================================================
PlaySoundActionNode::PlaySoundActionNode (AppActionQueue* q, SoundboardEngine* sb)
    : AppActionNodeBase (q), soundboard (sb), bus (SoundboardEngine::newBusId())
{
    addParameter (ParamDescriptor::choice ("action", "Action", { "Play", "Stop", "Play while on", "Stop all sounds" }, 0));
}

void PlaySoundActionNode::setTextProperty (const std::string& id, const std::string& value)
{
    if (id == "pad")
        pad.set (value);
}

std::string PlaySoundActionNode::getTextProperty (const std::string& id) const
{
    return id == "pad" ? pad.get() : std::string();
}

void PlaySoundActionNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    AppActionNodeBase::process (inputs, outputs, n);
    if (outputs.empty())
        return;
    auto& out = outputs[0];
    if (soundboard == nullptr || out.numChannels < 2 || ! wired.load (std::memory_order_relaxed))
    {
        out.clear (n);
        return;
    }
    out.silent = ! soundboard->renderBus (bus, out.channels[0], out.channels[1], n);
}

bool PlaySoundActionNode::onEvent (const TriggerEvent& e, AppAction& a) noexcept
{
    const int act = (int) std::lround (param (action));
    if (act == 3)
    {
        a.type = AppAction::Type::stopAllSounds;
        return e.isOn();
    }
    pad.read (a.text);
    if (a.text[0] == 0)
        return false;
    a.bus = wired.load (std::memory_order_relaxed) ? bus : 0u;
    if (act == 2)
    {
        a.type = e.isOn() ? AppAction::Type::playPad : AppAction::Type::stopPad;
        return true;
    }
    a.type = act == 0 ? AppAction::Type::playPad : AppAction::Type::stopPad;
    return e.isOn();
}

//==============================================================================
AppActionNode::AppActionNode (AppActionQueue* q) : AppActionNodeBase (q)
{
    addParameter (ParamDescriptor::choice ("action", "Action",
                                           { "Mute / unmute mic", "Mute mic while on", "Mute mic", "Unmute mic",
                                             "Bypass effects on / off", "Next voice", "Previous voice" }, 0));
}

bool AppActionNode::onEvent (const TriggerEvent& e, AppAction& a) noexcept
{
    using T = AppAction::Type;
    switch ((int) std::lround (param (action)))
    {
        case 0: a.type = T::toggleMute; return e.isOn();
        case 1: a.type = e.isOn() ? T::muteOn : T::muteOff; return true;
        case 2: a.type = T::muteOn; return e.isOn();
        case 3: a.type = T::muteOff; return e.isOn();
        case 4: a.type = T::toggleBypass; return e.isOn();
        case 5: a.type = T::nextVoice; return e.isOn();
        default: a.type = T::previousVoice; return e.isOn();
    }
}

//==============================================================================
void NotifyActionNode::setTextProperty (const std::string& id, const std::string& value)
{
    if (id == "message")
        message.set (value);
}

std::string NotifyActionNode::getTextProperty (const std::string& id) const
{
    return id == "message" ? message.get() : std::string();
}

bool NotifyActionNode::onEvent (const TriggerEvent& e, AppAction& a) noexcept
{
    if (! e.isOn())
        return false;
    a.type = AppAction::Type::notify;
    message.read (a.text);
    if (a.text[0] == 0)
        std::memcpy (a.text, "Trigger!", 9);
    return true;
}

//==============================================================================
namespace {
/** Applies a gain ramp from `from` towards `to` over the block, sample by sample. */
float fadeStep (double sr, float ms) { return ms <= 0.0f ? 1.0f : (float) (1.0 / std::max (1.0, ms * 0.001 * sr)); }
} // namespace

TriggerGateNode::TriggerGateNode()
{
    addParameter (ParamDescriptor::choice ("mode", "Audio", { "Plays while on", "Muted while on", "Each trigger switches" }, 0));
    addParameter (ParamDescriptor::number ("closed_db", "When closed", -100.0f, 0.0f, -100.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("fade_ms", "Fade", 0.0f, 2000.0f, 10.0f, 1.0f, "ms").withCentre (200.0f));
}

void TriggerGateNode::prepare (double sr, int)
{
    sampleRate = sr;
    reset();
}

void TriggerGateNode::reset() noexcept
{
    triggered = toggled = false;
    gain = -1.0f;
}

void TriggerGateNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    const auto& in = inputs[0];
    auto& out = outputs[0];
    out.copyFrom (in, n);
    const int m = (int) std::lround (param (mode));
    const float closed = dsp::dbToGain (param (closedLevel));
    const float step = fadeStep (sampleRate, param (fade));
    auto openFor = [&] { return m == 0 ? triggered : m == 1 ? ! triggered : toggled; };
    if (gain < 0.0f)
        gain = openFor() ? 1.0f : closed;

    const auto* ev = eventInput (1);
    int e = 0;
    bool anyChange = false;
    for (int i = 0; i < n; ++i)
    {
        while (ev != nullptr && e < ev->count && ev->events[e].offset <= i)
        {
            const bool on = ev->events[e].isOn();
            if (on && ! triggered)
                toggled = ! toggled;
            triggered = on;
            ++e;
        }
        const float target = openFor() ? 1.0f : closed;
        if (gain != target)
        {
            gain = gain < target ? std::min (target, gain + step) : std::max (target, gain - step);
            anyChange = true;
        }
        if (gain != 1.0f || anyChange)
            for (int c = 0; c < out.numChannels; ++c)
                out.channels[c][i] *= gain;
    }
    if (gain == 0.0f && ! anyChange)
        out.silent = true;
    openNow.store (openFor(), std::memory_order_relaxed);
}

std::string TriggerGateNode::getReadout() const
{
    return openNow.load (std::memory_order_relaxed) ? "Open" : "Closed";
}

//==============================================================================
TriggerSwitchNode::TriggerSwitchNode()
{
    addParameter (ParamDescriptor::choice ("mode", "Plays B", { "While on", "Each trigger switches" }, 0));
    addParameter (ParamDescriptor::number ("fade_ms", "Crossfade", 0.0f, 2000.0f, 20.0f, 1.0f, "ms").withCentre (200.0f));
}

void TriggerSwitchNode::prepare (double sr, int)
{
    sampleRate = sr;
    reset();
}

void TriggerSwitchNode::reset() noexcept
{
    triggered = toggled = false;
    pos = 0.0f;
}

void TriggerSwitchNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    const auto& a = inputs[0];
    const auto& b = inputs[1];
    auto& out = outputs[0];
    const bool hold = param (mode) < 0.5f;
    const float step = fadeStep (sampleRate, param (fade));
    const auto* ev = eventInput (2);
    int e = 0;
    bool silent = true;
    for (int i = 0; i < n; ++i)
    {
        while (ev != nullptr && e < ev->count && ev->events[e].offset <= i)
        {
            const bool on = ev->events[e].isOn();
            if (on && ! triggered)
                toggled = ! toggled;
            triggered = on;
            ++e;
        }
        const float target = (hold ? triggered : toggled) ? 1.0f : 0.0f;
        pos = pos < target ? std::min (target, pos + step) : std::max (target, pos - step);
        // Equal-power crossfade.
        const float ga = std::cos (pos * 1.5707963f), gb = std::sin (pos * 1.5707963f);
        for (int c = 0; c < out.numChannels; ++c)
        {
            const float xa = a.silent ? 0.0f : a.channels[std::min (c, a.numChannels - 1)][i];
            const float xb = b.silent ? 0.0f : b.channels[std::min (c, b.numChannels - 1)][i];
            const float y = (pos <= 0.0f ? xa : pos >= 1.0f ? xb : ga * xa + gb * xb);
            out.channels[c][i] = y;
            silent = silent && y == 0.0f;
        }
    }
    out.silent = silent;
    onB.store (pos >= 0.5f, std::memory_order_relaxed);
}

std::string TriggerSwitchNode::getReadout() const
{
    return onB.load (std::memory_order_relaxed) ? "Playing B" : "Playing A";
}

} // namespace vc
