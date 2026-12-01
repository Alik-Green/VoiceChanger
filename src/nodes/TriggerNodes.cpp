#include "TriggerNodes.h"

#include "dsp/DelayLine.h"

#include <algorithm>
#include <cmath>

namespace vc {

namespace {
constexpr int kChunk = 32;   // detectors decide every 32 samples (< 1 ms)

std::string formatHz (float hz)
{
    return hz > 0.0f ? std::to_string ((int) std::lround (hz)) + " Hz" : "no voice";
}

/** Momentary output pulse length for detectors and logic (10 ms). */
int pulseLength (double sr) { return std::max (1, (int) (0.010 * sr)); }
} // namespace

//==============================================================================
void DetectorNode::prepare (double sr, int maxBlockSize)
{
    sampleRate = sr;
    mono.assign ((size_t) std::max (1, maxBlockSize), 0.0f);
    prepareDetector (sr, maxBlockSize);
    reset();
}

void DetectorNode::reset() noexcept
{
    resetDetector();
    active.store (false, std::memory_order_relaxed);
}

void DetectorNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    const auto& in = inputs[0];
    outputs[0].copyFrom (in, numSamples);   // no-op in place
    const int n = std::min (numSamples, (int) mono.size());
    if (in.silent || in.numChannels == 0)
    {
        std::fill (mono.begin(), mono.begin() + n, 0.0f);
    }
    else
    {
        const float scale = 1.0f / (float) in.numChannels;
        for (int i = 0; i < n; ++i)
        {
            float s = 0.0f;
            for (int c = 0; c < in.numChannels; ++c)
                s += in.channels[c][i];
            mono[(size_t) i] = s * scale;
        }
    }
    auto* out = eventOutput (1);
    const int before = out != nullptr ? out->count : 0;
    detect (mono.data(), n, out);
    if (out != nullptr)
    {
        bool on = active.load (std::memory_order_relaxed);
        for (int e = before; e < out->count; ++e)
        {
            on = out->events[e].isOn();
            if (on)
                fires.fetch_add (1, std::memory_order_relaxed);
        }
        active.store (on, std::memory_order_relaxed);
    }
}

//==============================================================================
LevelTriggerNode::LevelTriggerNode()
{
    addParameter (ParamDescriptor::choice ("mode", "When", { "Louder than", "Quieter than" }, 0));
    addParameter (ParamDescriptor::number ("threshold_db", "Level", -80.0f, 0.0f, -30.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("min_ms", "For at least", 0.0f, 5000.0f, 30.0f, 1.0f, "ms").withCentre (300.0f));
    addParameter (ParamDescriptor::number ("hold_ms", "Stay on for", 0.0f, 5000.0f, 200.0f, 1.0f, "ms").withCentre (500.0f));
}

void LevelTriggerNode::resetDetector() noexcept
{
    env = 0.0f;
    tracker.reset();
}

void LevelTriggerNode::detect (const float* x, int n, EventBuffer* out) noexcept
{
    // Fast release: "Stay on for" is the deliberate hang time, the meter
    // shouldn't add another hidden one.
    const float att = dsp::envCoeff (5.0f, sampleRate), rel = dsp::envCoeff (20.0f, sampleRate);
    const float thr = param (threshold);
    const bool louder = param (mode) < 0.5f;
    const int attack = msToSamples (param (minTime)), release = msToSamples (param (holdTime));
    for (int start = 0; start < n; start += kChunk)
    {
        const int len = std::min (kChunk, n - start);
        for (int i = start; i < start + len; ++i)
        {
            const float a = std::abs (x[i]);
            env = a + (a > env ? att : rel) * (env - a);
        }
        const float db = dsp::gainToDb (env);
        tracker.step (louder ? db > thr : db < thr, len, attack, release, start + len - 1, out);
    }
    levelDb.store (dsp::gainToDb (env), std::memory_order_relaxed);
}

std::string LevelTriggerNode::getReadout() const
{
    const float db = levelDb.load (std::memory_order_relaxed);
    return "Level now: " + (db <= -99.0f ? std::string ("silence") : std::to_string ((int) std::lround (db)) + " dB")
           + (isActive() ? "  -  ON" : "");
}

//==============================================================================
PitchTriggerNode::PitchTriggerNode()
{
    addParameter (ParamDescriptor::choice ("mode", "When pitch is", { "Above", "Below", "Between", "Outside" }, 0));
    addParameter (ParamDescriptor::number ("freq_hz", "Pitch", 60.0f, 1000.0f, 300.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("freq2_hz", "Upper pitch", 60.0f, 1000.0f, 500.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("min_ms", "For at least", 0.0f, 3000.0f, 80.0f, 1.0f, "ms").withCentre (300.0f));
    addParameter (ParamDescriptor::number ("hold_ms", "Stay on for", 0.0f, 3000.0f, 150.0f, 1.0f, "ms").withCentre (300.0f));
}

void PitchTriggerNode::prepareDetector (double sr, int)
{
    detector.prepare (sr);
}

void PitchTriggerNode::resetDetector() noexcept
{
    detector.reset();
    tracker.reset();
    sinceUpdate = 0;
    hzNow.store (0.0f, std::memory_order_relaxed);
}

void PitchTriggerNode::detect (const float* x, int n, EventBuffer* out) noexcept
{
    const int m = (int) std::lround (param (mode));
    const float lo = std::min (param (freq), param (freq2)), hi = std::max (param (freq), param (freq2));
    const int attack = msToSamples (param (minTime)), release = msToSamples (param (holdTime));
    for (int i = 0; i < n; ++i)
    {
        ++sinceUpdate;
        if (! detector.push (x[i]))
            continue;
        const float hz = detector.getHz();
        bool cond = false;
        if (hz > 0.0f)
        {
            switch (m)
            {
                case 0: cond = hz > param (freq); break;
                case 1: cond = hz < param (freq); break;
                case 2: cond = hz >= lo && hz <= hi; break;
                default: cond = hz < lo || hz > hi; break;
            }
        }
        tracker.step (cond, sinceUpdate, attack, release, i, out);
        sinceUpdate = 0;
        hzNow.store (hz, std::memory_order_relaxed);
    }
}

std::string PitchTriggerNode::getReadout() const
{
    return "Pitch now: " + formatHz (hzNow.load (std::memory_order_relaxed)) + (isActive() ? "  -  ON" : "");
}

//==============================================================================
VoiceTriggerNode::VoiceTriggerNode()
{
    addParameter (ParamDescriptor::number ("threshold", "Confidence", 5.0f, 95.0f, 60.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("min_ms", "For at least", 0.0f, 3000.0f, 60.0f, 1.0f, "ms").withCentre (300.0f));
    addParameter (ParamDescriptor::number ("hold_ms", "Stay on for", 0.0f, 5000.0f, 300.0f, 1.0f, "ms").withCentre (500.0f));
}

void VoiceTriggerNode::prepareDetector (double sr, int maxBlockSize)
{
    stream.prepare (sr, maxBlockSize, false);
}

void VoiceTriggerNode::resetDetector() noexcept
{
    stream.reset();
    tracker.reset();
    vadNow.store (0.0f, std::memory_order_relaxed);
}

void VoiceTriggerNode::detect (const float* x, int n, EventBuffer* out) noexcept
{
    const int attack = msToSamples (param (minTime)), release = msToSamples (param (holdTime));
    const float thr = param (threshold) * 0.01f;
    for (int start = 0; start < n; start += kChunk)
    {
        const int len = std::min (kChunk, n - start);
        stream.process (x + start, nullptr, len);
        tracker.step (stream.getVoiceProbability() >= thr, len, attack, release, start + len - 1, out);
    }
    vadNow.store (stream.getVoiceProbability(), std::memory_order_relaxed);
}

std::string VoiceTriggerNode::getReadout() const
{
    return "Voice now: " + std::to_string ((int) std::lround (vadNow.load (std::memory_order_relaxed) * 100.0f)) + " %"
           + (isActive() ? "  -  ON" : "");
}

//==============================================================================
OnsetTriggerNode::OnsetTriggerNode()
{
    addParameter (ParamDescriptor::choice ("kind", "Listen for", { "Any hit", "Claps and snaps" }, 0));
    addParameter (ParamDescriptor::number ("sensitivity", "Sensitivity", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("floor_db", "Ignore below", -70.0f, -6.0f, -40.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("cooldown_ms", "Cooldown", 30.0f, 3000.0f, 250.0f, 1.0f, "ms").withCentre (500.0f));
}

void OnsetTriggerNode::prepareDetector (double, int) {}

void OnsetTriggerNode::resetDetector() noexcept
{
    fast = slow = hpState = hpPrev = 0.0f;
    sinceFire = 1 << 30;
    warmup = msToSamples (100.0f);   // let the envelopes settle after a reset
    pulse.reset();
}

void OnsetTriggerNode::detect (const float* x, int n, EventBuffer* out) noexcept
{
    // Transient = the 1 ms envelope jumps far above the 150 ms envelope.
    // "Claps and snaps" listens above ~1.5 kHz only, so speech (mostly
    // below) rarely triggers it.
    const float fastC = dsp::envCoeff (1.0f, sampleRate), fastR = dsp::envCoeff (30.0f, sampleRate);
    const float slowC = dsp::envCoeff (150.0f, sampleRate);
    const float ratioDb = 22.0f - 0.16f * param (sensitivity);    // 22 dB (strict) .. 6 dB (sensitive)
    const float ratio = dsp::dbToGain (ratioDb);
    const float floorGain = dsp::dbToGain (param (floorDb));
    const bool bright = param (kind) >= 0.5f;
    const float hpA = (float) std::exp (-2.0 * 3.14159265358979 * 1500.0 / sampleRate);
    const int cool = msToSamples (param (cooldown));
    const int len = pulseLength (sampleRate);
    pulse.begin (n);
    for (int i = 0; i < n; ++i)
    {
        float s = x[i];
        if (bright)
        {
            hpState = hpA * (hpState + s - hpPrev);   // one-pole high-pass
            hpPrev = s;
            s = hpState;
        }
        const float a = std::abs (s);
        fast = a + (a > fast ? fastC : fastR) * (fast - a);
        slow = a + slowC * (slow - a);
        if (sinceFire < (1 << 30))
            ++sinceFire;
        if (warmup > 0)
        {
            --warmup;
            continue;
        }
        if (fast > floorGain && fast > slow * ratio && sinceFire >= cool)
        {
            pulse.fire (i, n, len, out);
            sinceFire = 0;
        }
    }
    pulse.end (out);
}

std::string OnsetTriggerNode::getReadout() const
{
    return "Hits: " + std::to_string (getFireCount());
}

//==============================================================================
std::string EventLogicNode::getInputPortName (int port) const
{
    return numInputs > 1 ? std::string (1, (char) ('A' + port)) : "Trigger";
}

void EventLogicNode::prepare (double sr, int)
{
    sampleRate = sr;
    reset();
}

void EventLogicNode::process (const std::vector<AudioView>&, std::vector<AudioView>&, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    auto* out = eventOutput (0);
    run (numSamples, out);
    noteOutput (out);
}

void EventLogicNode::noteOutput (const EventBuffer* out) noexcept
{
    if (out != nullptr && out->count > 0)
        active.store (out->events[out->count - 1].isOn(), std::memory_order_relaxed);
}

//==============================================================================
TimerTriggerNode::TimerTriggerNode() : EventLogicNode (0)
{
    addParameter (ParamDescriptor::number ("interval_s", "Every", 0.1f, 600.0f, 5.0f, 0.1f, "s").withCentre (10.0f));
    addParameter (ParamDescriptor::toggle ("running", "Running", true));
}

void TimerTriggerNode::run (int n, EventBuffer* out) noexcept
{
    pulse.begin (n);
    if (param (running) >= 0.5f)
    {
        const long long period = std::max (1LL, (long long) (param (interval) * sampleRate));
        for (int i = 0; i < n; ++i)
            if (++elapsed >= period)
            {
                elapsed = 0;
                pulse.fire (i, n, pulseLength (sampleRate), out);
            }
    }
    else
    {
        elapsed = 0;
    }
    pulse.end (out);
}

ButtonTriggerNode::ButtonTriggerNode() : EventLogicNode (0) {}

void ButtonTriggerNode::run (int n, EventBuffer* out) noexcept
{
    pulse.begin (n);
    if (pending.load (std::memory_order_relaxed) > 0)
    {
        pending.fetch_sub (1, std::memory_order_relaxed);
        pulse.fire (0, n, std::max (1, (int) (0.05 * sampleRate)), out);
    }
    pulse.end (out);
}

//==============================================================================
TriggerDelayNode::TriggerDelayNode()
{
    addParameter (ParamDescriptor::number ("time_ms", "Delay", 0.0f, 60000.0f, 1000.0f, 1.0f, "ms").withCentre (2000.0f));
}

void TriggerDelayNode::run (int n, EventBuffer* out) noexcept
{
    const long long d = (long long) msToSamples (param (time));
    if (const auto* in = eventInput (0))
        for (int e = 0; e < in->count && count < capacity; ++e)
            queue[count++] = { now + in->events[e].offset + d, in->events[e].value };
    const long long end = now + n;
    int keep = 0;
    for (int k = 0; k < count; ++k)   // queue is in time order (FIFO with a fixed delay)
    {
        if (queue[k].due < end)
        {
            if (out != nullptr)
                out->insert ((int) std::max (0LL, queue[k].due - now), queue[k].value);   // sorted even if Delay changed
        }
        else
        {
            queue[keep++] = queue[k];
        }
    }
    count = keep;
    now = end;
}

//==============================================================================
void ToggleTriggerNode::run (int, EventBuffer* out) noexcept
{
    if (const auto* in = eventInput (0))
        for (int e = 0; e < in->count; ++e)
            if (in->events[e].isOn())
            {
                state = ! state;
                if (out != nullptr)
                    out->push (in->events[e].offset, state ? 1.0f : 0.0f);
            }
}

//==============================================================================
CounterTriggerNode::CounterTriggerNode()
{
    addParameter (ParamDescriptor::number ("every", "Every", 1.0f, 100.0f, 3.0f, 1.0f, "times"));
}

void CounterTriggerNode::run (int, EventBuffer* out) noexcept
{
    const int every = std::max (1, (int) std::lround (param (CounterTriggerNode::every)));
    if (const auto* in = eventInput (0))
        for (int e = 0; e < in->count; ++e)
        {
            const auto& ev = in->events[e];
            if (ev.isOn())
            {
                seen = (seen + 1) % every;
                passing = seen == 0;
                if (passing && out != nullptr)
                    out->push (ev.offset, ev.value);
            }
            else if (passing)
            {
                if (out != nullptr)
                    out->push (ev.offset, ev.value);
                passing = false;
            }
        }
    shown.store (seen, std::memory_order_relaxed);
}

std::string CounterTriggerNode::getReadout() const
{
    const int every = std::max (1, (int) std::lround (getParameter ("every")));
    return "Count: " + std::to_string (shown.load (std::memory_order_relaxed)) + " of " + std::to_string (every);
}

//==============================================================================
ChanceTriggerNode::ChanceTriggerNode()
{
    addParameter (ParamDescriptor::number ("chance", "Chance", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
}

void ChanceTriggerNode::run (int, EventBuffer* out) noexcept
{
    if (const auto* in = eventInput (0))
        for (int e = 0; e < in->count; ++e)
        {
            const auto& ev = in->events[e];
            if (ev.isOn())
            {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                passing = (float) (rng >> 8) * (1.0f / 16777216.0f) * 100.0f < param (chance);
                if (passing && out != nullptr)
                    out->push (ev.offset, ev.value);
            }
            else if (passing)
            {
                if (out != nullptr)
                    out->push (ev.offset, ev.value);
                passing = false;
            }
        }
}

//==============================================================================
CooldownTriggerNode::CooldownTriggerNode()
{
    addParameter (ParamDescriptor::number ("time_ms", "Cooldown", 0.0f, 600000.0f, 3000.0f, 1.0f, "ms").withCentre (10000.0f));
}

void CooldownTriggerNode::run (int n, EventBuffer* out) noexcept
{
    const long long cool = msToSamples (param (time));
    int last = 0;
    if (const auto* in = eventInput (0))
        for (int e = 0; e < in->count; ++e)
        {
            const auto& ev = in->events[e];
            since += ev.offset - last;
            last = ev.offset;
            if (ev.isOn())
            {
                passing = since >= cool;
                if (passing)
                {
                    since = 0;
                    if (out != nullptr)
                        out->push (ev.offset, ev.value);
                }
            }
            else if (passing)
            {
                if (out != nullptr)
                    out->push (ev.offset, ev.value);
                passing = false;
            }
        }
    since = std::min (since + (n - last), 1LL << 40);
}

//==============================================================================
HoldTriggerNode::HoldTriggerNode()
{
    addParameter (ParamDescriptor::number ("time_ms", "Stay on for", 1.0f, 600000.0f, 3000.0f, 1.0f, "ms").withCentre (10000.0f));
    addParameter (ParamDescriptor::toggle ("retrigger", "Restart on each trigger", true));
}

void HoldTriggerNode::run (int n, EventBuffer* out) noexcept
{
    const long long len = std::max (1, msToSamples (param (time)));
    const bool restart = param (retrigger) >= 0.5f;
    int pos = 0;
    if (const auto* in = eventInput (0))
        for (int e = 0; e < in->count; ++e)
        {
            if (! in->events[e].isOn())
                continue;
            const int t = in->events[e].offset;
            if (on && pos + remaining <= t)
            {
                if (out != nullptr)
                    out->pushOff ((int) (pos + remaining));
                on = false;
            }
            else if (on)
            {
                remaining -= (t - pos);
            }
            pos = t;
            if (! on)
            {
                if (out != nullptr)
                    out->pushOn (t);
                on = true;
                remaining = len;
            }
            else if (restart)
            {
                remaining = len;
            }
        }
    if (on)
    {
        if (pos + remaining < n)
        {
            if (out != nullptr)
                out->pushOff ((int) (pos + remaining));
            on = false;
        }
        else
        {
            remaining -= (n - pos);
        }
    }
}

//==============================================================================
LogicTriggerNode::LogicTriggerNode() : EventLogicNode (2)
{
    addParameter (ParamDescriptor::choice ("mode", "On while", { "A and B", "A or B", "Only one of A, B", "A but not B", "Not A" }, 0));
}

bool LogicTriggerNode::evaluate() const noexcept
{
    switch ((int) std::lround (param (mode)))
    {
        case 0: return a && b;
        case 1: return a || b;
        case 2: return a != b;
        case 3: return a && ! b;
        default: return ! a;
    }
}

void LogicTriggerNode::run (int n, EventBuffer* o) noexcept
{
    auto emitIfChanged = [&] (int offset)
    {
        const bool now = evaluate();
        if (now != out || ! started)
        {
            if (now != out && o != nullptr)
                o->push (offset, now ? 1.0f : 0.0f);
            out = now;
            started = true;
        }
    };
    if (! started)
        emitIfChanged (0);   // "Not A" starts on
    const auto* ia = eventInput (0);
    const auto* ib = eventInput (1);
    int i = 0, j = 0;
    const int na = ia != nullptr ? ia->count : 0, nb = ib != nullptr ? ib->count : 0;
    while (i < na || j < nb)
    {
        const bool takeA = j >= nb || (i < na && ia->events[i].offset <= ib->events[j].offset);
        const auto& ev = takeA ? ia->events[i++] : ib->events[j++];
        (takeA ? a : b) = ev.isOn();
        emitIfChanged (ev.offset);
    }
    // Mode changes while idle take effect at the end of the block.
    emitIfChanged (n - 1);
}

} // namespace vc
