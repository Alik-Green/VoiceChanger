#include "ControlNodes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vc {

namespace {
constexpr float kPi = 3.14159265358979323846f;

using PD = ParamDescriptor;

/** One-pole coefficient for a time constant in ms (0 = instant). */
float coeff (double ms, double rate) noexcept
{
    return ms <= 0.0 ? 1.0f : (float) (1.0 - std::exp (-1.0 / (ms * 0.001 * rate)));
}

std::uint32_t xorshift (std::uint32_t& s) noexcept
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

float unit (std::uint32_t& s) noexcept { return (float) (xorshift (s) >> 8) * (1.0f / 16777216.0f); }   // 0..1

/** Shortest signed difference b - a between two angles (degrees). */
float angleDelta (float a, float b) noexcept
{
    float d = std::fmod (b - a, 360.0f);
    if (d > 180.0f) d -= 360.0f;
    if (d < -180.0f) d += 360.0f;
    return d;
}

float wrap180 (float a) noexcept
{
    a = std::fmod (a + 180.0f, 360.0f);
    if (a < 0.0f)
        a += 360.0f;
    return a - 180.0f;
}

constexpr float kBig = 20000.0f;
} // namespace

//==============================================================================
namespace control {
void fill (AudioView& out, float v, int n) noexcept
{
    for (int c = 0; c < out.numChannels; ++c)
        std::fill (out.channels[c], out.channels[c] + n, v);
    out.silent = false;
}

void finish (AudioView& out, int n) noexcept
{
    for (int c = 1; c < out.numChannels; ++c)
        std::memcpy (out.channels[c], out.channels[0], sizeof (float) * (size_t) n);
    out.silent = false;
}

bool isFinite (const AudioView& v, int n) noexcept
{
    float acc = 0.0f;
    for (int c = 0; c < v.numChannels; ++c)
        for (int i = 0; i < n; ++i)
            acc += v.channels[c][i] * 0.0f;   // NaN / inf * 0 = NaN
    return acc == 0.0f;
}

std::string format (float v)
{
    char buf[32];
    const float a = std::abs (v);
    std::snprintf (buf, sizeof (buf), a >= 100.0f ? "%.0f" : a >= 10.0f ? "%.1f" : "%.2f", (double) v);
    return buf;
}
} // namespace control

//==============================================================================
ValueNode::ValueNode()
{
    addParameter (PD::number ("value", "Value", -kBig, kBig, 0.0f, 0.0f));
    addParameter (PD::number ("glide", "Glide", 0.0f, 2000.0f, 20.0f, 1.0f, "ms"));
}

void ValueNode::process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept
{
    auto& out = outputs[0];
    const float target = param (value), k = coeff (param (glide), rate);
    float* o = out.channels[0];
    for (int i = 0; i < n; ++i)
        o[i] = now += k * (target - now);
    control::finish (out, n);
    show (now);
}

//==============================================================================
LfoNode::LfoNode()
{
    addParameter (PD::choice ("shape", "Shape", { "Sine", "Triangle", "Saw up", "Saw down", "Square", "Random steps", "Random smooth" }, 0));
    addParameter (PD::number ("rate", "Rate", 0.01f, 20.0f, 0.25f, 0.0f, "Hz").withLog());
    addParameter (PD::number ("from", "From", -kBig, kBig, -1.0f));
    addParameter (PD::number ("to", "To", -kBig, kBig, 1.0f));
    addParameter (PD::number ("phase", "Start phase", 0.0f, 360.0f, 0.0f, 1.0f, "deg"));
}

void LfoNode::reset() noexcept
{
    phase = param (phaseDeg) / 360.0;
    held = nextRandom();
    previous = held;
}

float LfoNode::nextRandom() noexcept { return unit (seed) * 2.0f - 1.0f; }

void LfoNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    auto& out = outputs[0];
    float* o = out.channels[0];
    const int sh = (int) param (shape);
    const float lo = param (from), hi = param (to), fallbackRate = param (rateHz);
    const auto* restart = eventInput (0);
    int ev = 0;
    for (int i = 0; i < n; ++i)
    {
        while (restart != nullptr && ev < restart->count && restart->events[ev].offset <= i)
            if (restart->events[ev++].isOn())
                phase = param (phaseDeg) / 360.0;
        const float hz = std::clamp (control::at (inputs[1], i, fallbackRate), 0.0f, 200.0f);
        const auto p = (float) phase;
        float w = 0.0f;   // -1..1
        switch (sh)
        {
            case sine:         w = std::sin (2.0f * kPi * p); break;
            case triangle:     w = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; break;
            case sawUp:        w = 2.0f * p - 1.0f; break;
            case sawDown:      w = 1.0f - 2.0f * p; break;
            case square:       w = p < 0.5f ? 1.0f : -1.0f; break;
            case randomSteps:  w = held; break;
            default:           w = previous + (held - previous) * (0.5f - 0.5f * std::cos (kPi * p)); break;
        }
        o[i] = lo + (hi - lo) * (0.5f + 0.5f * w);
        phase += hz / rate;
        if (phase >= 1.0)
        {
            phase -= std::floor (phase);
            previous = held;
            held = nextRandom();
        }
    }
    control::finish (out, n);
    show (o[n - 1]);
}

//==============================================================================
EnvelopeFollowerNode::EnvelopeFollowerNode()
{
    addParameter (PD::number ("attack", "Attack", 0.1f, 500.0f, 10.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("release", "Release", 1.0f, 5000.0f, 150.0f, 0.0f, "ms").withLog());
    addParameter (PD::choice ("output", "Output", { "Level 0..1", "Level in dB" }, 0));
    addParameter (PD::number ("gain", "Sensitivity", -24.0f, 24.0f, 0.0f, 0.1f, "dB"));
}

void EnvelopeFollowerNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    float* o = out.channels[0];
    const float att = coeff (param (attackMs), rate), rel = coeff (param (releaseMs), rate);
    const float g = std::pow (10.0f, param (gainDb) / 20.0f);
    const bool db = (int) param (output) == decibels;
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int c = 0; c < in.numChannels; ++c)
            x = std::max (x, std::abs (in.channels[c][i]));
        x *= g;
        env += (x > env ? att : rel) * (x - env);
        o[i] = db ? 20.0f * std::log10 (std::max (env, 1.0e-5f)) : env;
    }
    control::finish (out, n);
    control::guard (*this, out, n);
    show (o[n - 1]);
}

//==============================================================================
PitchFollowerNode::PitchFollowerNode()
{
    addParameter (PD::choice ("unit", "Output", { "Hz", "Note number (A4 = 69)" }, 0));
    addParameter (PD::toggle ("hold", "Hold the last pitch in pauses", true));
    addParameter (PD::number ("smooth", "Smoothing", 0.0f, 1000.0f, 40.0f, 1.0f, "ms"));
    addParameter (PD::number ("idle", "Value before any pitch", -kBig, kBig, 0.0f));
}

void PitchFollowerNode::prepare (double sr, int)
{
    rate = sr;
    detector.prepare (sr);
    reset();
}

void PitchFollowerNode::reset() noexcept
{
    detector.reset();
    any = false;
    voiced = 0.0f;
    target = now = param (idleValue);
}

std::string PitchFollowerNode::getReadout() const
{
    return voicedShown.load (std::memory_order_relaxed) ? "Pitch now: " + control::format (shown.load()) : "No clear pitch (" + control::format (shown.load()) + ")";
}

void PitchFollowerNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    float* o = outputs[0].channels[0];
    float* v = outputs[1].channels[0];
    const bool noteUnit = (int) param (unit) == note;
    const bool holdIt = param (hold) >= 0.5f;
    const float k = coeff (param (smoothMs), rate);
    for (int i = 0; i < n; ++i)
    {
        float x = in.channels[0][i];
        if (in.numChannels > 1)
            x = 0.5f * (x + in.channels[1][i]);
        if (detector.push (x))
        {
            const float hz = detector.getHz();
            if (hz > 0.0f)
            {
                voiced = 1.0f;
                const float value = noteUnit ? 69.0f + 12.0f * std::log2 (hz / 440.0f) : hz;
                if (! any)
                    now = value;   // first pitch: no glide up from the idle value
                target = value;
                any = true;
            }
            else
            {
                voiced = 0.0f;
                if (! holdIt)
                    target = param (idleValue);
            }
        }
        now += k * (target - now);
        o[i] = now;
        v[i] = voiced;
    }
    control::finish (outputs[0], n);
    control::finish (outputs[1], n);
    control::guard (*this, outputs[0], n);
    show (now);
    voicedShown.store (voiced > 0.5f, std::memory_order_relaxed);
}

//==============================================================================
MapRangeNode::MapRangeNode()
{
    addParameter (PD::number ("in_min", "In from", -kBig, kBig, 80.0f));
    addParameter (PD::number ("in_max", "In to", -kBig, kBig, 400.0f));
    addParameter (PD::number ("out_min", "Out from", -kBig, kBig, -90.0f));
    addParameter (PD::number ("out_max", "Out to", -kBig, kBig, 90.0f));
    addParameter (PD::choice ("curve", "Curve", { "Straight", "S-curve", "Exponential", "Logarithmic (pitch, Hz)" }, 0));
    addParameter (PD::toggle ("clamp", "Stay inside Out", true));
}

float MapRangeNode::map (float x, float inLo, float inHi, float outLo, float outHi, int curve, bool clampIt) noexcept
{
    float t = 0.0f;
    if (curve == logarithmic && inLo > 0.0f && inHi > 0.0f && inLo != inHi)
        t = std::log (std::max (x, 1.0e-6f) / inLo) / std::log (inHi / inLo);
    else
        t = inHi != inLo ? (x - inLo) / (inHi - inLo) : 0.0f;
    if (clampIt)
        t = std::clamp (t, 0.0f, 1.0f);
    switch (curve)
    {
        case smooth: { const float c = std::clamp (t, 0.0f, 1.0f); t = c * c * (3.0f - 2.0f * c); break; }
        case exponential: t = (std::exp (3.0f * t) - 1.0f) / (std::exp (3.0f) - 1.0f); break;
        default: break;
    }
    return outLo + (outHi - outLo) * t;
}

std::string MapRangeNode::getReadout() const
{
    return control::format (inShown.load()) + " -> " + control::format (shown.load());
}

void MapRangeNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    float* o = outputs[0].channels[0];
    const float a = param (inMin), b = param (inMax), c = param (outMin), d = param (outMax);
    const int cv = (int) param (curve);
    const bool cl = param (clamp) >= 0.5f;
    float last = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        last = control::at (in, i, a);
        o[i] = map (last, a, b, c, d, cv, cl);
    }
    control::finish (outputs[0], n);
    inShown.store (last);
    show (o[n - 1]);
}

//==============================================================================
ControlMathNode::ControlMathNode()
{
    addParameter (PD::choice ("op", "Operation", { "A + B", "A - B", "A x B", "A / B", "Smaller", "Larger", "Average",
                                                  "Absolute A", "Minus A", "A as an angle (-180..180)" }, 0));
    addParameter (PD::number ("a", "A (unwired)", -kBig, kBig, 0.0f));
    addParameter (PD::number ("b", "B (unwired)", -kBig, kBig, 1.0f));
}

float ControlMathNode::apply (int o, float x, float y) noexcept
{
    switch (o)
    {
        case add:       return x + y;
        case subtract:  return x - y;
        case multiply:  return x * y;
        case divide:    return std::abs (y) > 1.0e-9f ? x / y : 0.0f;
        case minimum:   return std::min (x, y);
        case maximum:   return std::max (x, y);
        case average:   return 0.5f * (x + y);
        case absolute:  return std::abs (x);
        case negate:    return -x;
        case wrapAngle: return wrap180 (x);
        default:        return x;
    }
}

void ControlMathNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    float* o = outputs[0].channels[0];
    const int which = (int) param (op);
    const float fa = param (a), fb = param (b);
    for (int i = 0; i < n; ++i)
        o[i] = apply (which, control::at (inputs[0], i, fa), control::at (inputs[1], i, fb));
    control::finish (outputs[0], n);
    show (o[n - 1]);
}

//==============================================================================
SmoothNode::SmoothNode()
{
    addParameter (PD::choice ("mode", "Mode", { "Glide", "Speed limit" }, 0));
    addParameter (PD::number ("time", "Glide time", 1.0f, 5000.0f, 200.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("speed", "Speed limit", 0.1f, 20000.0f, 90.0f, 0.0f, "/s").withLog());
    addParameter (PD::toggle ("angle", "Angle (takes the short way round)", false));
}

void SmoothNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    float* o = outputs[0].channels[0];
    const bool slewMode = (int) param (mode) == slew, ang = param (angle) >= 0.5f;
    const float k = coeff (param (timeMs), rate), step = (float) (param (ratePerSec) / rate);
    for (int i = 0; i < n; ++i)
    {
        const float x = control::at (inputs[0], i, now);
        if (! primed)
        {
            now = x;
            primed = true;
        }
        const float d = ang ? angleDelta (now, x) : x - now;
        now += slewMode ? std::clamp (d, -step, step) : k * d;
        if (ang)
            now = wrap180 (now);
        o[i] = now;
    }
    control::finish (outputs[0], n);
    control::guard (*this, outputs[0], n);
    show (now);
}

//==============================================================================
TriggerToValueNode::TriggerToValueNode()
{
    addParameter (PD::number ("off", "Off value", -kBig, kBig, 0.0f));
    addParameter (PD::number ("on", "On value", -kBig, kBig, 1.0f));
    addParameter (PD::number ("rise", "Rise time", 0.0f, 5000.0f, 10.0f, 1.0f, "ms"));
    addParameter (PD::number ("fall", "Fall time", 0.0f, 5000.0f, 200.0f, 1.0f, "ms"));
}

void TriggerToValueNode::process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept
{
    float* o = outputs[0].channels[0];
    if (! primed)
    {
        now = param (offValue);
        primed = true;
    }
    const auto* ev = eventInput (0);
    const float rise = coeff (param (riseMs), rate), fall = coeff (param (fallMs), rate);
    int e = 0;
    for (int i = 0; i < n; ++i)
    {
        while (ev != nullptr && e < ev->count && ev->events[e].offset <= i)
            on = ev->events[e++].isOn();
        const float target = on ? param (onValue) : param (offValue);
        now += (on ? rise : fall) * (target - now);
        o[i] = now;
    }
    control::finish (outputs[0], n);
    show (now);
}

//==============================================================================
SampleHoldNode::SampleHoldNode()
{
    addParameter (PD::number ("initial", "Value before the first trigger", -kBig, kBig, 0.0f));
}

void SampleHoldNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    float* o = outputs[0].channels[0];
    const auto* ev = eventInput (1);
    if (! primed)
    {
        held = param (initial);
        primed = true;
    }
    int e = 0;
    for (int i = 0; i < n; ++i)
    {
        while (ev != nullptr && e < ev->count && ev->events[e].offset <= i)
            if (ev->events[e++].isOn())
                held = control::at (inputs[0], i, held);
        o[i] = held;
    }
    control::finish (outputs[0], n);
    show (held);
}

//==============================================================================
RandomValueNode::RandomValueNode()
{
    addParameter (PD::number ("min", "From", -kBig, kBig, -180.0f));
    addParameter (PD::number ("max", "To", -kBig, kBig, 180.0f));
    addParameter (PD::number ("every", "Also every (0 = only on triggers)", 0.0f, 60.0f, 0.0f, 0.1f, "s"));
    addParameter (PD::number ("glide", "Glide", 0.0f, 5000.0f, 0.0f, 1.0f, "ms"));
}

void RandomValueNode::reset() noexcept
{
    sincePick = 0.0;
    pick();
    now = target;
}

void RandomValueNode::pick() noexcept
{
    target = param (minValue) + (param (maxValue) - param (minValue)) * unit (seed);
}

void RandomValueNode::process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept
{
    float* o = outputs[0].channels[0];
    const auto* ev = eventInput (0);
    const float k = coeff (param (glideMs), rate);
    const double every = param (everySec);
    int e = 0;
    for (int i = 0; i < n; ++i)
    {
        while (ev != nullptr && e < ev->count && ev->events[e].offset <= i)
            if (ev->events[e++].isOn())
            {
                pick();
                sincePick = 0.0;
            }
        sincePick += 1.0 / rate;
        if (every > 0.0 && sincePick >= every)
        {
            pick();
            sincePick = 0.0;
        }
        now += k * (target - now);
        o[i] = now;
    }
    control::finish (outputs[0], n);
    show (now);
}

//==============================================================================
ValueTriggerNode::ValueTriggerNode()
{
    addParameter (PD::choice ("mode", "On while the value is", { "Above", "Below" }, 0));
    addParameter (PD::number ("threshold", "Threshold", -kBig, kBig, 0.5f));
    addParameter (PD::number ("hysteresis", "Hysteresis", 0.0f, 1000.0f, 0.05f));
}

std::string ValueTriggerNode::getReadout() const
{
    return std::string (onShown.load() ? "On" : "Off") + " (value " + control::format (shown.load()) + ")";
}

void ValueTriggerNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>&, int n) noexcept
{
    auto* out = eventOutput (0);
    const bool aboveMode = (int) param (mode) == above;
    const float th = param (threshold), hy = param (hysteresis) * 0.5f;
    float x = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        x = control::at (inputs[0], i, 0.0f);
        const bool want = aboveMode ? (on ? x > th - hy : x > th + hy) : (on ? x < th + hy : x < th - hy);
        if (want != on)
        {
            on = want;
            if (out != nullptr)
                out->push (i, on ? 1.0f : 0.0f);
        }
    }
    onShown.store (on);
    show (x);
}

//==============================================================================
ControlGainNode::ControlGainNode()
{
    addParameter (PD::choice ("mode", "Control value is", { "A multiplier (0..1)", "Decibels" }, 0));
    addParameter (PD::number ("gain", "Gain (unwired)", -60.0f, 24.0f, 0.0f, 0.1f, "dB"));
}

void ControlGainNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    const bool db = (int) param (mode) == decibels;
    const float fixed = std::pow (10.0f, param (gainDb) / 20.0f);
    const float k = coeff (2.0, rate);
    for (int i = 0; i < n; ++i)
    {
        float g = fixed;
        if (inputs[1].connected)
        {
            const float c = inputs[1].channels[0][i];
            g = db ? std::pow (10.0f, std::clamp (c, -120.0f, 40.0f) / 20.0f) : std::clamp (c, -100.0f, 100.0f);
        }
        if (now < 0.0f)
            now = g;
        now += k * (g - now);
        for (int c = 0; c < out.numChannels; ++c)
            out.channels[c][i] = in.channels[std::min (c, in.numChannels - 1)][i] * now;
    }
    out.silent = in.silent;
    if (! std::isfinite (now))
        now = -1.0f;
}

//==============================================================================
SweepFilterNode::SweepFilterNode()
{
    addParameter (PD::choice ("type", "Type", { "Low-pass", "High-pass", "Band-pass", "Notch" }, 0));
    addParameter (PD::number ("cutoff", "Cutoff (unwired)", 20.0f, 20000.0f, 1000.0f, 0.0f, "Hz").withLog());
    addParameter (PD::number ("resonance", "Resonance", 0.5f, 12.0f, 1.5f, 0.01f));
}

void SweepFilterNode::reset() noexcept
{
    for (auto& f : svf)
        f.clear();
    cutNow = -1.0f;
}

void SweepFilterNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    const int t = (int) param (type);
    const float q = param (resonance);
    const float nyq = (float) (rate * 0.45);
    for (int start = 0; start < n; start += 16)
    {
        const int len = std::min (16, n - start);
        const float want = std::clamp (control::at (inputs[1], start, param (cutoff)), 20.0f, nyq);
        cutNow = cutNow < 0.0f ? want : cutNow + 0.5f * (want - cutNow);
        for (auto& f : svf)
            f.set (cutNow, q, rate);
        for (int c = 0; c < out.numChannels; ++c)
        {
            const float* x = in.channels[std::min (c, in.numChannels - 1)];
            float* y = out.channels[c];
            for (int i = start; i < start + len; ++i)
            {
                const auto r = svf[c].process (x[i]);
                y[i] = t == lowPass ? r.low : t == highPass ? r.high : t == bandPass ? r.band : r.low + r.high;
            }
        }
    }
    out.silent = false;
    control::guard (*this, out, n);
}

//==============================================================================
ToneGeneratorNode::ToneGeneratorNode()
{
    addParameter (PD::choice ("wave", "Wave", { "Sine", "Triangle", "Square", "Saw", "White noise", "Pink noise" }, 0));
    addParameter (PD::number ("frequency", "Pitch (unwired)", 20.0f, 8000.0f, 440.0f, 0.0f, "Hz").withLog());
    addParameter (PD::number ("level", "Level", -60.0f, 0.0f, -18.0f, 0.1f, "dB"));
}

void ToneGeneratorNode::reset() noexcept
{
    phase = 0.0;
    std::fill (std::begin (pink), std::end (pink), 0.0f);
    levelNow = 0.0f;
}

void ToneGeneratorNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    auto& out = outputs[0];
    const bool off = isBypassActive();
    const float target = off ? 0.0f : std::pow (10.0f, param (levelDb) / 20.0f);
    if (off && levelNow < 1.0e-5f)
    {
        out.clear (n);
        levelNow = 0.0f;
        return;
    }
    const int w = (int) param (wave);
    const float k = coeff (5.0, rate);
    float* o = out.channels[0];
    for (int i = 0; i < n; ++i)
    {
        const double hz = std::clamp ((double) control::at (inputs[0], i, param (frequency)), 0.0, rate * 0.45);
        const auto p = (float) phase;
        float v = 0.0f;
        switch (w)
        {
            case sine:     v = std::sin (2.0f * kPi * p); break;
            case triangle: v = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; break;
            case square:   v = p < 0.5f ? 0.7f : -0.7f; break;
            case saw:      v = 0.7f * (2.0f * p - 1.0f); break;
            case whiteNoise: v = unit (seed) * 2.0f - 1.0f; break;
            default:
            {
                // Paul Kellet's pink noise filter.
                const float white = unit (seed) * 2.0f - 1.0f;
                pink[0] = 0.99886f * pink[0] + white * 0.0555179f;
                pink[1] = 0.99332f * pink[1] + white * 0.0750759f;
                pink[2] = 0.96900f * pink[2] + white * 0.1538520f;
                pink[3] = 0.86650f * pink[3] + white * 0.3104856f;
                pink[4] = 0.55000f * pink[4] + white * 0.5329522f;
                pink[5] = -0.7616f * pink[5] - white * 0.0168980f;
                v = (pink[0] + pink[1] + pink[2] + pink[3] + pink[4] + pink[5] + pink[6] + white * 0.5362f) * 0.11f;
                pink[6] = white * 0.115926f;
                break;
            }
        }
        levelNow += k * (target - levelNow);
        o[i] = v * levelNow;
        phase += hz / rate;
        phase -= std::floor (phase);
    }
    for (int c = 1; c < out.numChannels; ++c)
        std::memcpy (out.channels[c], o, sizeof (float) * (size_t) n);
    out.silent = false;
}

} // namespace vc
