#include "CreativeNodes.h"
#include "ControlNodes.h"
#include "dsp/GainSmoother.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vc {

namespace {
using PD = ParamDescriptor;
constexpr float kPi = 3.14159265358979323846f;

float coeffMs (double ms, double rate) noexcept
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

float unit (std::uint32_t& s) noexcept { return (float) (xorshift (s) >> 8) * (1.0f / 16777216.0f); }
} // namespace

//==============================================================================
CrossoverNode::CrossoverNode()
{
    addParameter (PD::number ("low", "Low / mid", 40.0f, 2000.0f, 250.0f, 0.0f, "Hz").withLog());
    addParameter (PD::number ("high", "Mid / high", 500.0f, 16000.0f, 4000.0f, 0.0f, "Hz").withLog());
}

void CrossoverNode::reset() noexcept
{
    for (int c = 0; c < kGraphChannels; ++c)
    {
        lo[c].reset();
        hi[c].reset();
    }
    setLo = setHi = -1.0f;
}

void CrossoverNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    const float fl = param (lowHz), fh = std::max (param (highHz), fl * 1.5f);
    if (fl != setLo || fh != setHi)
    {
        for (int c = 0; c < kGraphChannels; ++c)
        {
            lo[c].set (fl, rate);
            hi[c].set (fh, rate);
        }
        setLo = fl;
        setHi = fh;
    }
    for (int c = 0; c < outputs[0].numChannels; ++c)
    {
        const float* x = in.channels[std::min (c, in.numChannels - 1)];
        float* a = outputs[0].channels[c];
        float* b = outputs[1].channels[c];
        float* h = outputs[2].channels[c];
        for (int i = 0; i < n; ++i)
        {
            const float low = lo[c].process (x[i]);
            const float rest = x[i] - low;
            const float mid = hi[c].process (rest);
            a[i] = low;
            b[i] = mid;
            h[i] = rest - mid;
        }
    }
    for (auto& o : outputs)
        o.silent = in.silent;
    for (auto& o : outputs)
        if (! control::isFinite (o, n))
        {
            reset();
            for (auto& z : outputs)
                z.clear (n);
            break;
        }
}

//==============================================================================
TransientShaperEffect::TransientShaperEffect()
{
    addParameter (PD::number ("attack", "Attack", -100.0f, 100.0f, 30.0f, 1.0f, "%").withCentre (0.0f));
    addParameter (PD::number ("sustain", "Sustain", -100.0f, 100.0f, 0.0f, 1.0f, "%").withCentre (0.0f));
    addParameter (PD::number ("output", "Output", -12.0f, 12.0f, 0.0f, 0.1f, "dB"));
}

void TransientShaperEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    // Two envelopes: the fast one leads the slow one on attacks (difference > 0)
    // and lags it in the tails (< 0). Gain = 2^(amount x difference in dB / 6).
    const float kf = coeffMs (1.0, sampleRate), ks = coeffMs (40.0, sampleRate), kr = coeffMs (150.0, sampleRate);
    const float att = param (attack) * 0.01f, sus = param (sustain) * 0.01f;
    const float out = dsp::dbToGain (param (output));
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int c = 0; c < nc; ++c)
            x = std::max (x, std::abs (ch[c][i]));
        fast += (x > fast ? kf : kr) * (x - fast);
        slow += (x > slow ? ks : kr * 0.5f) * (x - slow);
        const float diffDb = 20.0f * std::log10 ((fast + 1.0e-6f) / (slow + 1.0e-6f));
        const float db = std::clamp (diffDb > 0.0f ? att * diffDb : sus * -diffDb, -18.0f, 18.0f);
        const float g = std::pow (10.0f, db / 20.0f) * out;
        for (int c = 0; c < nc; ++c)
            ch[c][i] *= g;
    }
}

//==============================================================================
ExciterEffect::ExciterEffect()
{
    addParameter (PD::number ("frequency", "From", 1000.0f, 12000.0f, 3500.0f, 0.0f, "Hz").withLog());
    addParameter (PD::number ("drive", "Drive", 0.0f, 24.0f, 9.0f, 0.1f, "dB"));
    addParameter (PD::number ("amount", "Amount", 0.0f, 100.0f, 25.0f, 1.0f, "%"));
}

void ExciterEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const auto hpC = dsp::BiquadDesign::highPass (param (frequency), sampleRate);
    const auto postC = dsp::BiquadDesign::highPass (param (frequency) * 0.7, sampleRate);   // removes the DC / lows distortion makes
    const float drv = dsp::dbToGain (param (drive)), amt = param (amount) * 0.01f;
    const float norm = 1.0f / std::tanh (drv);
    for (int c = 0; c < std::min (nc, kGraphChannels); ++c)
        for (int i = 0; i < n; ++i)
        {
            const float h = hp[c].process (hpC, ch[c][i]);
            const float sat = std::tanh (h * drv) * norm - h;   // only the harmonics added by the curve
            ch[c][i] += amt * post[c].process (postC, sat + 0.0f);
        }
}

//==============================================================================
ExpanderEffect::ExpanderEffect()
{
    addParameter (PD::number ("threshold", "Threshold", -80.0f, 0.0f, -45.0f, 0.5f, "dB"));
    addParameter (PD::number ("ratio", "Ratio", 1.0f, 8.0f, 2.0f, 0.1f, ":1"));
    addParameter (PD::number ("attack", "Attack", 0.1f, 50.0f, 2.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("release", "Release", 10.0f, 1000.0f, 150.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("range", "At most", 0.0f, 60.0f, 20.0f, 0.5f, "dB"));
}

void ExpanderEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float th = param (threshold), rt = param (ratio), rg = param (range);
    const float ka = coeffMs (param (attack), sampleRate), kr = coeffMs (param (release), sampleRate);
    const float ke = coeffMs (5.0, sampleRate);
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int c = 0; c < nc; ++c)
            x = std::max (x, std::abs (ch[c][i]));
        env += ke * (x - env);
        const float levelDb = 20.0f * std::log10 (env + 1.0e-9f);
        const float target = levelDb < th ? std::max (-rg, (levelDb - th) * (rt - 1.0f)) : 0.0f;
        gainDb += (target > gainDb ? ka : kr) * (target - gainDb);   // opening = attack, closing = release
        const float g = std::pow (10.0f, gainDb / 20.0f);
        for (int c = 0; c < nc; ++c)
            ch[c][i] *= g;
    }
}

//==============================================================================
MultibandCompressorEffect::MultibandCompressorEffect()
{
    addParameter (PD::number ("low", "Bass / mids", 60.0f, 1000.0f, 200.0f, 0.0f, "Hz", "Bands").withLog());
    addParameter (PD::number ("high", "Mids / highs", 1000.0f, 12000.0f, 3000.0f, 0.0f, "Hz", "Bands").withLog());
    addParameter (PD::number ("threshold", "Threshold", -60.0f, 0.0f, -24.0f, 0.5f, "dB"));
    addParameter (PD::number ("ratio", "Ratio", 1.0f, 20.0f, 3.0f, 0.1f, ":1"));
    addParameter (PD::number ("attack", "Attack", 0.1f, 100.0f, 10.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("release", "Release", 10.0f, 1000.0f, 120.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("makeup", "Makeup", 0.0f, 24.0f, 4.0f, 0.1f, "dB"));
    addParameter (PD::number ("low_amt", "Bass", 0.0f, 100.0f, 100.0f, 1.0f, "%", "Per band"));
    addParameter (PD::number ("mid_amt", "Mids", 0.0f, 100.0f, 100.0f, 1.0f, "%", "Per band"));
    addParameter (PD::number ("high_amt", "Highs", 0.0f, 100.0f, 100.0f, 1.0f, "%", "Per band"));
}

void MultibandCompressorEffect::clearState() noexcept
{
    for (int c = 0; c < kGraphChannels; ++c)
    {
        lo[c].reset();
        hi[c].reset();
    }
    for (int b = 0; b < 3; ++b)
        env[b] = red[b] = 0.0f;
}

std::string MultibandCompressorEffect::getReadout() const
{
    char buf[80];
    std::snprintf (buf, sizeof (buf), "Reduction: bass %.1f, mids %.1f, highs %.1f dB", (double) shown[0].load(), (double) shown[1].load(),
                   (double) shown[2].load());
    return buf;
}

void MultibandCompressorEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const int chans = std::min (nc, kGraphChannels);
    const double fl = param (lowHz), fh = std::max ((double) param (highHz), fl * 1.5);
    for (int c = 0; c < chans; ++c)
    {
        lo[c].set (fl, rate);
        hi[c].set (fh, rate);
    }
    const float th = param (threshold), rt = param (ratio);
    const float ka = coeffMs (param (attack), rate), kr = coeffMs (param (release), rate);
    const float mk = dsp::dbToGain (param (makeup));
    const float amt[3] = { param (lowAmount) * 0.01f, param (midAmount) * 0.01f, param (highAmount) * 0.01f };
    for (int i = 0; i < n; ++i)
    {
        float band[3][kGraphChannels] {};
        float peak[3] {};
        for (int c = 0; c < chans; ++c)
        {
            const float x = ch[c][i];
            const float low = lo[c].process (x);
            const float rest = x - low;
            const float mid = hi[c].process (rest);
            band[0][c] = low;
            band[1][c] = mid;
            band[2][c] = rest - mid;
            for (int b = 0; b < 3; ++b)
                peak[b] = std::max (peak[b], std::abs (band[b][c]));
        }
        float g[3];
        for (int b = 0; b < 3; ++b)
        {
            env[b] += (peak[b] > env[b] ? ka : kr) * (peak[b] - env[b]);
            const float levelDb = 20.0f * std::log10 (env[b] + 1.0e-9f);
            const float over = levelDb - th;
            const float target = over > 0.0f ? over * (1.0f - 1.0f / rt) * amt[b] : 0.0f;
            red[b] = target;
            g[b] = std::pow (10.0f, -red[b] / 20.0f) * (amt[b] > 0.0f ? mk : 1.0f);
        }
        for (int c = 0; c < chans; ++c)
            ch[c][i] = band[0][c] * g[0] + band[1][c] * g[1] + band[2][c] * g[2];
    }
    for (int b = 0; b < 3; ++b)
        shown[b].store (red[b]);
}

//==============================================================================
OctaverEffect::OctaverEffect()
{
    addParameter (PD::number ("dry", "Dry", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (PD::number ("down1", "One octave down", 0.0f, 100.0f, 70.0f, 1.0f, "%"));
    addParameter (PD::number ("down2", "Two octaves down", 0.0f, 100.0f, 0.0f, 1.0f, "%"));
    addParameter (PD::number ("up1", "One octave up", 0.0f, 100.0f, 0.0f, 1.0f, "%"));
    addParameter (PD::number ("tone", "Tone", 200.0f, 8000.0f, 1500.0f, 0.0f, "Hz").withLog());
}

void OctaverEffect::clearState() noexcept
{
    for (int k = 0; k < 2; ++k)
    {
        track[k].reset();
        smooth[k].reset();
        outLp[k].reset();
    }
    env = last = 0.0f;
    flip1 = flip2 = false;
}

void OctaverEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    // Analog-style: the fundamental (low-passed mono) flips a flip-flop on each
    // rising zero crossing (= half the frequency); the square wave is shaped by
    // the input's envelope and filtered. Octave up = full-wave rectified signal.
    const auto trackC = dsp::BiquadDesign::lowPass (700.0, sampleRate);
    const auto toneC = dsp::BiquadDesign::lowPass (param (tone), sampleRate);
    const float dryG = param (dry) * 0.01f, d1 = param (down1) * 0.01f, d2 = param (down2) * 0.01f, u1 = param (up1) * 0.01f;
    const float ke = coeffMs (10.0, sampleRate);
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int c = 0; c < nc; ++c)
            x += ch[c][i];
        x /= (float) std::max (1, nc);
        const float f = smooth[0].process (trackC, track[0].process (trackC, x));
        env += ke * (std::abs (x) - env);
        if (last <= 0.0f && f > 0.0f)
        {
            flip1 = ! flip1;
            if (flip1)
                flip2 = ! flip2;
        }
        last = f;
        const float sub1 = (flip1 ? 1.0f : -1.0f) * env * 1.2f;
        const float sub2 = (flip2 ? 1.0f : -1.0f) * env * 1.2f;
        const float up = (std::abs (x) - env) * 1.5f;
        const float wet = outLp[0].process (toneC, outLp[1].process (toneC, d1 * sub1 + d2 * sub2 + u1 * up));
        for (int c = 0; c < nc; ++c)
            ch[c][i] = ch[c][i] * dryG + wet;
    }
}

//==============================================================================
ReverseEffect::ReverseEffect()
{
    addParameter (PD::number ("slice", "Slice", 50.0f, maxSliceMs, 250.0f, 1.0f, "ms"));
    addParameter (PD::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

int ReverseEffect::getCreativeDelaySamples() const noexcept
{
    return (int) (param (sliceMs) * 0.001 * sampleRate);
}

void ReverseEffect::prepareEffect (double sr, int)
{
    len = (int) std::ceil (maxSliceMs * 0.001 * sr) + 1;
    for (int c = 0; c < kGraphChannels; ++c)
    {
        rec[c].assign ((size_t) len, 0.0f);
        play[c].assign ((size_t) len, 0.0f);
    }
}

void ReverseEffect::clearState() noexcept
{
    for (int c = 0; c < kGraphChannels; ++c)
    {
        std::fill (rec[c].begin(), rec[c].end(), 0.0f);
        std::fill (play[c].begin(), play[c].end(), 0.0f);
    }
    pos = 0;
    sliceLen = 0;
}

void ReverseEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    // Record a slice; when it's full, it plays backwards (with short fades at
    // its ends) while the next one records.
    const int want = std::clamp ((int) (param (sliceMs) * 0.001 * sampleRate), 16, len - 1);
    if (sliceLen == 0)
        sliceLen = want;
    const float wet = param (mix) * 0.01f, dry = 1.0f - wet;
    const int chans = std::min (nc, kGraphChannels);
    for (int i = 0; i < n; ++i)
    {
        const int fadeLen = std::max (1, std::min (sliceLen / 8, (int) (0.01 * sampleRate)));
        const int back = sliceLen - 1 - pos;
        const float fade = std::min (1.0f, (float) std::min (pos, sliceLen - 1 - pos) / (float) fadeLen);
        for (int c = 0; c < chans; ++c)
        {
            const float x = ch[c][i];
            rec[c][(size_t) pos] = x;
            ch[c][i] = dry * x + wet * play[c][(size_t) back] * fade;
        }
        if (++pos >= sliceLen)
        {
            for (int c = 0; c < chans; ++c)
                std::swap (rec[c], play[c]);
            pos = 0;
            sliceLen = want;   // a new length starts with the next slice
        }
    }
}

//==============================================================================
GranularEffect::GranularEffect()
{
    addParameter (PD::number ("grain", "Grain size", 10.0f, 500.0f, 80.0f, 1.0f, "ms").withLog());
    addParameter (PD::number ("density", "Grains per second", 1.0f, 200.0f, 30.0f, 0.0f, "/s").withLog());
    addParameter (PD::number ("spread", "Reach back", 0.0f, 1000.0f, 300.0f, 1.0f, "ms"));
    addParameter (PD::number ("pitch", "Pitch", -24.0f, 24.0f, 0.0f, 0.1f, "st").withCentre (0.0f));
    addParameter (PD::number ("jitter", "Pitch scatter", 0.0f, 12.0f, 0.0f, 0.1f, "st"));
    addParameter (PD::number ("mix", "Mix", 0.0f, 100.0f, 60.0f, 1.0f, "%"));
}

float GranularEffect::nextRandom() noexcept { return unit (seed); }

void GranularEffect::prepareEffect (double sr, int)
{
    size = 1;
    while (size < (int) (sr * 2.2))
        size <<= 1;
    for (auto& b : buf)
        b.assign ((size_t) size, 0.0f);
}

void GranularEffect::clearState() noexcept
{
    for (auto& b : buf)
        std::fill (b.begin(), b.end(), 0.0f);
    write = 0;
    untilNext = 0.0;
    for (auto& g : grains)
        g.on = false;
}

void GranularEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    // Tail effect: `ch` is the (faded) input; we write wet only.
    const int mask = size - 1;
    const int chans = std::min (nc, kGraphChannels);
    const float wet = param (mix) * 0.01f;
    const int grainLen = std::max (16, (int) (param (grainMs) * 0.001 * sampleRate));
    const double interval = sampleRate / std::max (1.0f, param (density));
    const double reach = param (spread) * 0.001 * sampleRate;
    const float norm = 1.0f / std::sqrt (std::max (1.0f, param (density) * param (grainMs) * 0.001f));
    for (int i = 0; i < n; ++i)
    {
        for (int c = 0; c < chans; ++c)
            buf[c][(size_t) write] = ch[c][i];
        if ((untilNext -= 1.0) <= 0.0)
        {
            untilNext += interval * (0.5 + nextRandom());
            for (auto& g : grains)
                if (! g.on)
                {
                    const float st = param (pitch) + param (pitchJitter) * (2.0f * nextRandom() - 1.0f);
                    g.step = std::pow (2.0, st / 12.0);
                    // Start far enough back that a faster grain never overtakes the write head.
                    const double need = std::max (0.0, (g.step - 1.0) * grainLen) + 2.0;
                    g.pos = write - need - nextRandom() * reach;
                    g.length = grainLen;
                    g.age = 0;
                    g.pan = 0.5f + 0.4f * (2.0f * nextRandom() - 1.0f);
                    g.on = true;
                    break;
                }
        }
        float out[kGraphChannels] {};
        for (auto& g : grains)
        {
            if (! g.on)
                continue;
            const float w = 0.5f - 0.5f * std::cos (2.0f * kPi * (float) g.age / (float) g.length);
            double p = g.pos;
            while (p < 0.0)
                p += size;
            const int i0 = (int) p & mask;
            const float fr = (float) (p - std::floor (p));
            for (int c = 0; c < chans; ++c)
            {
                const float s = buf[c][(size_t) i0] + fr * (buf[c][(size_t) ((i0 + 1) & mask)] - buf[c][(size_t) i0]);
                const float panG = chans > 1 ? (c == 0 ? 1.0f - g.pan : g.pan) * 1.4142f : 1.0f;
                out[c] += s * w * panG;
            }
            g.pos += g.step;
            if (++g.age >= g.length)
                g.on = false;
        }
        for (int c = 0; c < chans; ++c)
            ch[c][i] = out[c] * norm * wet;
        write = (write + 1) & mask;
    }
}

//==============================================================================
LooperNode::LooperNode()
{
    addParameter (PD::choice ("mode", "Record trigger", { "Records while on", "Each trigger: record / play", "Each trigger: add a layer / play" }, 0));
    addParameter (PD::number ("level", "Loop level", -60.0f, 6.0f, 0.0f, 0.1f, "dB"));
    addParameter (PD::toggle ("pass", "Also play the input", true));
    addParameter (PD::number ("feedback", "Older layers fade to", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void LooperNode::prepare (double sr, int)
{
    rate = sr;
    capacity = (int) (maxSeconds * sr);
    for (auto& l : loop)
        l.assign ((size_t) capacity, 0.0f);
    reset();
}

void LooperNode::reset() noexcept
{
    length = playPos = recPos = 0;
    recording = playing = false;
    fade = 0.0f;
    state.store (0);
    seconds.store (0.0f);
}

std::string LooperNode::getReadout() const
{
    char b[64];
    const int s = state.load();
    std::snprintf (b, sizeof (b), "%s%s%.1f s", s == 0 ? "Empty" : s == 1 ? "Recording" : s == 2 ? "Playing" : "Stopped", s == 0 ? "" : ", ",
                   s == 0 ? 0.0 : (double) seconds.load());
    return s == 0 ? std::string ("Empty: trigger Record") : std::string (b);
}

void LooperNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    const auto* rec = eventInput (1);
    const auto* stop = eventInput (2);
    const int md = (int) param (mode);
    const float lvl = dsp::dbToGain (param (loopLevel));
    const bool pass = param (passInput) >= 0.5f;
    const float keep = param (overdubFeedback) * 0.01f;
    const float fadeStep = (float) (1.0 / (0.01 * rate));
    int er = 0, es = 0;
    auto startRecording = [this, md]
    {
        if (md == overdub && length > 0)
        {
            recording = true;   // layer on top, in time with the loop
            playing = true;
            return;
        }
        recording = true;
        playing = false;
        length = 0;
        recPos = 0;
    };
    auto stopRecording = [this, md]
    {
        recording = false;
        if (md != overdub || length == 0)
        {
            length = recPos;
            playPos = 0;
        }
        playing = length > 0;
    };
    for (int i = 0; i < n; ++i)
    {
        while (rec != nullptr && er < rec->count && rec->events[er].offset <= i)
        {
            const bool on = rec->events[er++].isOn();
            if (md == recordWhileOn)
            {
                if (on && ! recording)
                    startRecording();
                else if (! on && recording)
                    stopRecording();
            }
            else if (on)
            {
                if (recording)
                    stopRecording();
                else
                    startRecording();
            }
        }
        while (stop != nullptr && es < stop->count && stop->events[es].offset <= i)
            if (stop->events[es++].isOn())
            {
                if (recording)
                    stopRecording();
                playing = ! playing && length > 0;   // Stop again = play again
            }
        fade = std::clamp (fade + (playing ? fadeStep : -fadeStep), 0.0f, 1.0f);
        const bool layering = recording && md == overdub && length > 0;
        for (int c = 0; c < out.numChannels; ++c)
        {
            const float x = in.channels[std::min (c, in.numChannels - 1)][i];
            float y = pass ? x : 0.0f;
            if (c < kGraphChannels)
            {
                auto& l = loop[c];
                if (length > 0 && (playing || fade > 0.0f))
                    y += l[(size_t) playPos] * lvl * fade;
                if (layering)
                    l[(size_t) playPos] = l[(size_t) playPos] * keep + x;
                else if (recording && recPos < capacity)
                    l[(size_t) recPos] = x;
            }
            out.channels[c][i] = y;
        }
        if (recording && ! layering)
        {
            if (++recPos >= capacity)
                stopRecording();
        }
        if (length > 0 && (playing || fade > 0.0f || layering))
            playPos = (playPos + 1) % length;
    }
    out.silent = false;
    control::guard (*this, out, n);
    state.store (recording ? 1 : playing ? 2 : length > 0 ? 3 : 0);
    seconds.store ((float) ((recording && ! (md == overdub && length > 0) ? recPos : length) / rate));
}

//==============================================================================
DopplerNode::DopplerNode()
{
    addParameter (PD::number ("distance", "Distance (unwired)", 0.0f, 300.0f, 10.0f, 0.1f, "m"));
    addParameter (PD::number ("max", "Farthest", 10.0f, 1000.0f, 200.0f, 1.0f, "m").withLog());
    addParameter (PD::number ("loud", "Quieter with distance", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

int DopplerNode::getCreativeDelaySamples() const noexcept
{
    return (int) (param (distance) / speedOfSound * rate);
}

void DopplerNode::prepare (double sr, int)
{
    rate = sr;
    for (auto& l : line)
        l.prepare ((int) std::ceil (1000.0 / speedOfSound * sr) + 8);
    reset();
}

void DopplerNode::reset() noexcept
{
    for (auto& l : line)
        l.clear();
    delayNow = -1.0f;
}

void DopplerNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    if (isBypassActive())
    {
        out.copyFrom (in, n);
        return;
    }
    const float maxD = param (maxDistance), loud = param (loudness) * 0.01f;
    const float k = coeffMs (30.0, rate);   // smooths steps in the distance (no zipper)
    const float maxDelay = (float) line[0].maxDelay() - 2.0f;
    for (int i = 0; i < n; ++i)
    {
        const float d = std::clamp (control::at (inputs[1], i, param (distance)), 0.0f, maxD);
        const float target = std::min (maxDelay, (float) (d / speedOfSound * rate));
        if (delayNow < 0.0f)
            delayNow = target;
        delayNow += k * (target - delayNow);
        const float dist = (float) (delayNow / rate * speedOfSound);
        const float g = std::pow (1.0f / std::max (1.0f, dist), loud);
        for (int c = 0; c < out.numChannels && c < kGraphChannels; ++c)
        {
            line[c].push (in.channels[std::min (c, in.numChannels - 1)][i]);
            out.channels[c][i] = line[c].readFrac (delayNow) * g;
        }
    }
    out.silent = false;
    control::guard (*this, out, n);
}

//==============================================================================
SpectralFreezeNode::SpectralFreezeNode()
{
    addParameter (PD::toggle ("always", "Frozen (without a trigger)", false));
    addParameter (PD::number ("mix", "Mix while frozen", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (PD::number ("level", "Frozen level", -30.0f, 12.0f, 0.0f, 0.1f, "dB"));
}

void SpectralFreezeNode::prepare (double, int)
{
    fft.prepare (kSize);
    window.resize ((size_t) kSize);
    for (int i = 0; i < kSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * kPi * (float) i / (float) kSize);
    inRing.assign ((size_t) kSize, 0.0f);
    outAcc.assign ((size_t) kSize * 2, 0.0f);
    mag.assign ((size_t) kSize / 2 + 1, 0.0f);
    spec.assign ((size_t) kSize, {});
    reset();
}

void SpectralFreezeNode::reset() noexcept
{
    std::fill (inRing.begin(), inRing.end(), 0.0f);
    std::fill (outAcc.begin(), outAcc.end(), 0.0f);
    ringPos = sinceHop = outPos = 0;
    frozen = captured = frozenByTrigger = false;
    wet = 0.0f;
}

void SpectralFreezeNode::frame() noexcept
{
    if (! frozen)
    {
        captured = false;
        return;
    }
    if (! captured)
    {
        // Capture the current spectrum's magnitudes.
        for (int i = 0; i < kSize; ++i)
            spec[(size_t) i] = { inRing[(size_t) ((ringPos + i) % kSize)] * window[(size_t) i], 0.0f };
        fft.forward (spec.data());
        for (int k = 0; k <= kSize / 2; ++k)
            mag[(size_t) k] = std::abs (spec[(size_t) k]);
        captured = true;
    }
    // Resynthesise with random phases, overlap-added (Hann^2 at 75 % overlap sums to 1.5).
    spec[0] = { mag[0], 0.0f };
    spec[(size_t) kSize / 2] = { mag[(size_t) kSize / 2], 0.0f };
    for (int k = 1; k < kSize / 2; ++k)
    {
        const float ph = 2.0f * kPi * unit (seed);
        const dsp::Fft::Complex v (mag[(size_t) k] * std::cos (ph), mag[(size_t) k] * std::sin (ph));
        spec[(size_t) k] = v;
        spec[(size_t) (kSize - k)] = std::conj (v);
    }
    fft.inverse (spec.data());
    const float scale = 1.0f / ((float) kSize * 1.5f);
    for (int i = 0; i < kSize; ++i)
        outAcc[(size_t) ((outPos + i) % (kSize * 2))] += spec[(size_t) i].real() * window[(size_t) i] * scale;
}

void SpectralFreezeNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    const auto* ev = eventInput (1);
    const bool alwaysOn = param (always) >= 0.5f;
    const float mixV = param (mix) * 0.01f, lvl = dsp::dbToGain (param (level));
    const float step = 1.0f / 2400.0f;   // ~50 ms crossfade at 48 kHz
    int e = 0;
    for (int i = 0; i < n; ++i)
    {
        while (ev != nullptr && e < ev->count && ev->events[e].offset <= i)
            frozenByTrigger = ev->events[e++].isOn();
        frozen = alwaysOn || frozenByTrigger;
        float x = 0.0f;
        for (int c = 0; c < in.numChannels; ++c)
            x += in.channels[c][i];
        x /= (float) std::max (1, in.numChannels);
        inRing[(size_t) ringPos] = x;
        ringPos = (ringPos + 1) % kSize;
        if (++sinceHop >= kHop)
        {
            sinceHop = 0;
            frame();
        }
        float& acc = outAcc[(size_t) outPos];
        const float frozenSample = acc * lvl;
        acc = 0.0f;
        outPos = (outPos + 1) % (kSize * 2);
        wet = std::clamp (wet + (frozen && captured ? step : -step), 0.0f, 1.0f);
        const float g = wet * mixV;
        for (int c = 0; c < out.numChannels; ++c)
        {
            const float d = in.channels[std::min (c, in.numChannels - 1)][i];
            out.channels[c][i] = d * (1.0f - g) + frozenSample * g;
        }
    }
    out.silent = false;
    control::guard (*this, out, n);
    frozenShown.store (frozen && captured);
}

} // namespace vc
