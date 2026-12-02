#include "SpatialNodes.h"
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

float coeff (double ms, double rate) noexcept
{
    return ms <= 0.0 ? 1.0f : (float) (1.0 - std::exp (-1.0 / (ms * 0.001 * rate)));
}

float wrap180 (float a) noexcept
{
    a = std::fmod (a + 180.0f, 360.0f);
    if (a < 0.0f)
        a += 360.0f;
    return a - 180.0f;
}

float angleDelta (float from, float to) noexcept { return wrap180 (to - from); }

std::string sideName (float az)
{
    const float a = std::abs (az);
    if (a < 15.0f) return "in front";
    if (a > 165.0f) return "behind";
    const char* side = az > 0.0f ? "right" : "left";
    return std::string (a < 70.0f ? "front-" : a > 110.0f ? "back-" : "") + side;
}
} // namespace

//==============================================================================
PanNode::PanNode()
{
    addParameter (PD::number ("pan", "Pan (unwired)", -100.0f, 100.0f, 0.0f, 1.0f).withCentre (0.0f));
    addParameter (PD::choice ("mode", "Mode", { "Mono sound -> position", "Balance a stereo sound" }, 0));
    addParameter (PD::choice ("law", "Pan law", { "Equal loudness (-3 dB centre)", "Full level in the centre" }, 0));
}

void PanNode::gains (float p, int law, float& left, float& right) noexcept
{
    p = std::clamp (p, -1.0f, 1.0f);
    if (law == equalPower)
    {
        const float t = (p + 1.0f) * 0.25f * kPi;
        left = std::cos (t);
        right = std::sin (t);
    }
    else
    {
        left = std::min (1.0f, 1.0f - p);
        right = std::min (1.0f, 1.0f + p);
    }
}

void PanNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    if (out.numChannels < 2)
    {
        out.copyFrom (in, n);
        return;
    }
    const bool bal = (int) param (mode) == balance;
    const int lw = bal ? linear : (int) param (law);
    const float k = coeff (10.0, rate);
    const float* l = in.channels[0];
    const float* r = in.channels[std::min (1, in.numChannels - 1)];
    float* ol = out.channels[0];
    float* orr = out.channels[1];
    for (int i = 0; i < n; ++i)
    {
        const float target = std::clamp (control::at (inputs[1], i, param (pan)), -100.0f, 100.0f) * 0.01f;
        if (now < -1.5f)
            now = target;
        now += k * (target - now);
        float gl, gr;
        gains (now, lw, gl, gr);
        const float a = l[i], b = r[i];
        if (bal)
        {
            ol[i] = a * gl;
            orr[i] = b * gr;
        }
        else
        {
            const float m = 0.5f * (a + b);
            ol[i] = m * gl;
            orr[i] = m * gr;
        }
    }
    out.silent = in.silent;
}

//==============================================================================
ChannelRouterEffect::ChannelRouterEffect()
{
    addParameter (PD::choice ("mode", "Do", { "Play only in the left ear", "Play only in the right ear", "Keep only the left channel",
                                              "Keep only the right channel", "Swap left and right", "Mono (both ears the same)",
                                              "Left channel to both ears", "Right channel to both ears", "Flip the left's phase",
                                              "Flip the right's phase" }, 0));
}

void ChannelRouterEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    if (nc < 2)
        return;
    float* l = ch[0];
    float* r = ch[1];
    switch ((int) param (mode))
    {
        case onlyLeftEar:  for (int i = 0; i < n; ++i) { l[i] = 0.5f * (l[i] + r[i]); r[i] = 0.0f; } break;
        case onlyRightEar: for (int i = 0; i < n; ++i) { r[i] = 0.5f * (l[i] + r[i]); l[i] = 0.0f; } break;
        case keepLeft:     std::fill (r, r + n, 0.0f); break;
        case keepRight:    std::fill (l, l + n, 0.0f); break;
        case swap:         for (int i = 0; i < n; ++i) std::swap (l[i], r[i]); break;
        case mono:         for (int i = 0; i < n; ++i) l[i] = r[i] = 0.5f * (l[i] + r[i]); break;
        case leftToBoth:   std::memcpy (r, l, sizeof (float) * (size_t) n); break;
        case rightToBoth:  std::memcpy (l, r, sizeof (float) * (size_t) n); break;
        case invertLeft:   for (int i = 0; i < n; ++i) l[i] = -l[i]; break;
        case invertRight:  for (int i = 0; i < n; ++i) r[i] = -r[i]; break;
        default: break;
    }
}

//==============================================================================
StereoSplitNode::StereoSplitNode()
{
    addParameter (PD::choice ("mode", "Split into", { "Left / Right", "Mid / Side" }, 0));
}

std::string StereoSplitNode::getOutputPortName (int p) const
{
    // Ports must not depend on params (D-ports): names cover both modes.
    return p == 0 ? "Left / Mid" : "Right / Side";
}

void StereoSplitNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    const float* l = in.channels[0];
    const float* r = in.channels[std::min (1, in.numChannels - 1)];
    const bool ms = (int) param (mode) == midSide;
    auto& a = outputs[0];
    auto& b = outputs[1];
    for (int i = 0; i < n; ++i)
    {
        const float x = ms ? 0.5f * (l[i] + r[i]) : l[i];
        const float y = ms ? 0.5f * (l[i] - r[i]) : r[i];
        for (int c = 0; c < a.numChannels; ++c) a.channels[c][i] = x;
        for (int c = 0; c < b.numChannels; ++c) b.channels[c][i] = y;
    }
    a.silent = b.silent = in.silent;
}

//==============================================================================
StereoJoinNode::StereoJoinNode()
{
    addParameter (PD::choice ("mode", "Join from", { "Left / Right", "Mid / Side" }, 0));
}

std::string StereoJoinNode::getInputPortName (int p) const { return p == 0 ? "Left / Mid" : "Right / Side"; }

void StereoJoinNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto mono = [] (const AudioView& v, int i) noexcept
    {
        return v.numChannels > 1 ? 0.5f * (v.channels[0][i] + v.channels[1][i]) : v.channels[0][i];
    };
    const bool ms = (int) param (mode) == midSide;
    auto& out = outputs[0];
    float* l = out.channels[0];
    float* r = out.channels[std::min (1, out.numChannels - 1)];
    for (int i = 0; i < n; ++i)
    {
        const float a = mono (inputs[0], i), b = mono (inputs[1], i);
        l[i] = ms ? a + b : a;
        r[i] = ms ? a - b : b;
    }
    out.silent = inputs[0].silent && inputs[1].silent;
}

//==============================================================================
CrossfeedEffect::CrossfeedEffect()
{
    addParameter (PD::number ("strength", "Strength", 0.0f, 100.0f, 35.0f, 1.0f, "%"));
    addParameter (PD::number ("cutoff", "Tone", 300.0f, 2000.0f, 700.0f, 0.0f, "Hz").withLog());
}

void CrossfeedEffect::prepareEffect (double sr, int)
{
    for (auto& d : line)
        d.prepare ((int) std::ceil (0.001 * sr) + 8);
}

void CrossfeedEffect::clearState() noexcept
{
    for (auto& d : line)
        d.clear();
    lp[0] = lp[1] = 0.0f;
}

void CrossfeedEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    if (nc < 2)
        return;
    const float s = param (strength) * 0.006f;   // 100 % = 0.6
    const float norm = 1.0f / (1.0f + s);
    const auto a = (float) (1.0 - std::exp (-2.0 * 3.14159265358979 * param (cutoff) / sampleRate));
    const float d = (float) (0.0003 * sampleRate);
    for (int i = 0; i < n; ++i)
    {
        const float l = ch[0][i], r = ch[1][i];
        line[0].push (l);
        line[1].push (r);
        lp[0] += a * (line[0].readFrac (d) - lp[0]);
        lp[1] += a * (line[1].readFrac (d) - lp[1]);
        ch[0][i] = (l + s * lp[1]) * norm;
        ch[1][i] = (r + s * lp[0]) * norm;
    }
}

//==============================================================================
Panner3DNode::Panner3DNode()
{
    addParameter (PD::number ("azimuth", "Direction (unwired)", -180.0f, 180.0f, 90.0f, 1.0f, "deg").withCentre (0.0f));
    addParameter (PD::number ("elevation", "Height (unwired)", -40.0f, 90.0f, 0.0f, 1.0f, "deg"));
    addParameter (PD::number ("distance", "Distance (unwired)", 0.25f, 50.0f, 1.0f, 0.01f, "m").withLog());
    addParameter (PD::number ("dist_loud", "Quieter with distance", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (PD::number ("glide", "Movement glide", 0.0f, 2000.0f, 60.0f, 1.0f, "ms"));
    addParameter (PD::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (PD::choice ("source", "Use", { "Both channels (mono mix)", "Left channel", "Right channel" }, 0));
}

std::string Panner3DNode::getInputPortName (int p) const
{
    switch (p)
    {
        case 1: return "Direction";
        case 2: return "Height";
        case 3: return "Distance";
        default: return "Audio";
    }
}

void Panner3DNode::prepare (double sampleRate, int)
{
    rate = sampleRate;
    hrtf = dsp::HrtfSet::forRate (sampleRate);
    taps = hrtf->getNumTaps();
    for (int e = 0; e < 2; ++e)
    {
        hCur[e].assign ((size_t) taps, 0.0f);
        hNext[e].assign ((size_t) taps, 0.0f);
        hist[e].assign ((size_t) taps * 2, 0.0f);
        ear[e].prepare ((int) std::ceil (hrtf->getMaxDelay()) + 8);
    }
    reset();
}

void Panner3DNode::reset() noexcept
{
    for (int e = 0; e < 2; ++e)
    {
        std::fill (hist[e].begin(), hist[e].end(), 0.0f);
        ear[e].clear();
    }
    histPos[0] = histPos[1] = 0;
    primed = false;
    airLp = 0.0f;
    lastAz = lastEl = 1.0e9f;
}

std::string Panner3DNode::getReadout() const
{
    char b[96];
    const float az = azShown.load(), el = elShown.load();
    std::snprintf (b, sizeof (b), "%s (%.0f deg), height %.0f deg, %.1f m", sideName (az).c_str(), (double) az, (double) el,
                   (double) distShown.load());
    return b;
}

void Panner3DNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    auto& out = outputs[0];
    if (hrtf == nullptr || out.numChannels < 2 || taps == 0)
    {
        out.copyFrom (in, n);
        return;
    }
    const float* l = in.channels[0];
    const float* r = in.channels[std::min (1, in.numChannels - 1)];
    const int src = (int) param (source);
    const float wet = param (mix) * 0.01f, dry = 1.0f - wet;
    const float loud = param (distanceLoudness) * 0.01f;
    float* ol = out.channels[0];
    float* orr = out.channels[1];

    for (int start = 0; start < n; start += kSubBlock)
    {
        const int len = std::min (kSubBlock, n - start);
        // Targets from the control inputs at the start of the sub-block.
        const float azT = wrap180 (control::at (inputs[1], start, param (azimuth)));
        const float elT = std::clamp (control::at (inputs[2], start, param (elevation)), -40.0f, 90.0f);
        const float diT = std::clamp (control::at (inputs[3], start, param (distance)), 0.1f, 1000.0f);
        if (! primed)
        {
            azNow = azT;
            elNow = elT;
            distNow = diT;
            gainNow = std::pow (1.0f / std::max (distNow, 0.25f), loud);
        }
        const float k = coeff (param (glideMs), rate / len);
        azNow = wrap180 (azNow + k * angleDelta (azNow, azT));
        elNow += k * (elT - elNow);
        distNow += k * (diT - distNow);

        // A new response when the direction moved; crossfaded over this sub-block.
        const bool moved = std::abs (angleDelta (lastAz, azNow)) > 0.25f || std::abs (lastEl - elNow) > 0.25f;
        if (moved)
        {
            dsp::HrtfSet::Pair p { hNext[0].data(), hNext[1].data() };
            hrtf->lookup (azNow, elNow, p);
            dNext[0] = p.delayLeft;
            dNext[1] = p.delayRight;
            lastAz = azNow;
            lastEl = elNow;
            if (! primed)
            {
                for (int e = 0; e < 2; ++e)
                {
                    hCur[e] = hNext[e];   // same size: no allocation
                    dCur[e] = dNext[e];
                }
            }
        }
        primed = true;

        // Distance: 1/r loudness (scaled by "Quieter with distance") and air absorption.
        const float gainT = std::pow (1.0f / std::max (distNow, 0.25f), loud);
        const float gainStep = (gainT - gainNow) / (float) len;
        const float airA = (float) (1.0 - std::exp (-2.0 * 3.14159265358979 * std::min (20000.0 / (1.0 + distNow / 20.0), rate * 0.45) / rate));

        for (int i = start; i < start + len; ++i)
        {
            const float t = moved ? (float) (i - start + 1) / (float) len : 1.0f;
            float x = src == leftOnly ? l[i] : src == rightOnly ? r[i] : 0.5f * (l[i] + r[i]);
            airLp += airA * (x - airLp);
            x = airLp * gainNow;
            gainNow += gainStep;
            float y[2];
            for (int e = 0; e < 2; ++e)
            {
                ear[e].push (x);
                const float d = moved ? dCur[e] + (dNext[e] - dCur[e]) * t : dCur[e];
                const float xd = ear[e].readFrac (d);
                float* h = hist[e].data();
                const int w = histPos[e];
                h[w] = xd;
                h[w + taps] = xd;
                const float* recent = h + w + taps;   // recent[-k] = sample k ago
                float a = 0.0f, b = 0.0f;
                const float* hc = hCur[e].data();
                const float* hn = hNext[e].data();
                if (moved)
                {
                    for (int q = 0; q < taps; ++q)
                    {
                        a += hc[q] * recent[-q];
                        b += hn[q] * recent[-q];
                    }
                    y[e] = a + (b - a) * t;
                }
                else
                {
                    for (int q = 0; q < taps; ++q)
                        a += hc[q] * recent[-q];
                    y[e] = a;
                }
                histPos[e] = (w + 1) % taps;
            }
            ol[i] = dry * l[i] + wet * y[0];
            orr[i] = dry * r[i] + wet * y[1];
        }
        if (moved)
            for (int e = 0; e < 2; ++e)
            {
                std::swap (hCur[e], hNext[e]);
                dCur[e] = dNext[e];
            }
    }
    out.silent = false;
    if (! std::isfinite (airLp) || ! control::isFinite (out, n))
    {
        reset();
        out.clear (n);
    }
    azShown.store (azNow);
    elShown.store (elNow);
    distShown.store (distNow);
}

//==============================================================================
DirectionDetectorNode::DirectionDetectorNode()
{
    addParameter (PD::choice ("method", "Input is", { "Binaural (headphone / game audio)", "A stereo mix (panned)" }, 0));
    addParameter (PD::choice ("range", "Answer", { "Front only (-90..90)", "Guess front / back too" }, 0));
    addParameter (PD::number ("smooth", "Smoothing", 0.0f, 2000.0f, 150.0f, 1.0f, "ms"));
    addParameter (PD::number ("gate", "Ignore below", -90.0f, -10.0f, -55.0f, 1.0f, "dB"));
}

void DirectionDetectorNode::prepare (double sampleRate, int)
{
    rate = sampleRate;
    size = 1;
    while (size < (int) (sampleRate * 0.02))
        size <<= 1;
    hop = size / 2;
    maxLag = (int) std::ceil (0.001 * sampleRate);
    fft.prepare (size);
    ringL.assign ((size_t) size, 0.0f);
    ringR.assign ((size_t) size, 0.0f);
    window.resize ((size_t) size);
    for (int i = 0; i < size; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * kPi * (float) i / (float) size);
    spec.assign ((size_t) size, {});
    corr.assign ((size_t) size, {});
    bandEdges = { 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 14000.0f };
    const int nb = (int) bandEdges.size() - 1;
    bandLo.assign ((size_t) nb, 0);
    bandHi.assign ((size_t) nb, 0);
    for (int b = 0; b < nb; ++b)
    {
        bandLo[(size_t) b] = std::max (1, (int) std::floor (bandEdges[(size_t) b] * size / sampleRate));
        bandHi[(size_t) b] = std::min (size / 2, (int) std::floor (bandEdges[(size_t) b + 1] * size / sampleRate));
    }
    ildNow.assign ((size_t) nb, 0.0f);
    // Templates from the HRTF table, every 5 degrees round the head.
    const auto set = dsp::HrtfSet::forRate (sampleRate);
    templates.clear();
    for (int a = -180; a < 180; a += 5)
    {
        Template t;
        t.az = (float) a;
        set->interauralCues (t.az, bandEdges, t.itd, t.ild);
        templates.push_back (std::move (t));
    }
    reset();
}

void DirectionDetectorNode::reset() noexcept
{
    std::fill (ringL.begin(), ringL.end(), 0.0f);
    std::fill (ringR.begin(), ringR.end(), 0.0f);
    writePos = 0;
    sinceHop = 0;
    azSmooth = 0.0f;
    confSmooth = 0.0f;
    rawAz.store (0.0f);
}

std::string DirectionDetectorNode::getReadout() const
{
    const float c = confShown.load();
    if (c < 0.05f)
        return "Listening... (no clear sound)";
    char b[96];
    const float az = azShown.load();
    std::snprintf (b, sizeof (b), "%s (%.0f deg), confidence %.0f %%", sideName (az).c_str(), (double) az, (double) (c * 100.0f));
    return b;
}

void DirectionDetectorNode::analyse() noexcept
{
    // Packed FFT: z = l + i r, one transform gives both spectra.
    double el = 0.0, er = 0.0, lr = 0.0;
    for (int i = 0; i < size; ++i)
    {
        const int j = (writePos + i) % size;   // oldest first
        const float w = window[(size_t) i];
        const float a = ringL[(size_t) j] * w, b = ringR[(size_t) j] * w;
        spec[(size_t) i] = { a, b };
        el += (double) a * a;
        er += (double) b * b;
        lr += (double) a * b;
    }
    const double windowPower = (double) size * 0.375;
    const double levelDb = 10.0 * std::log10 (std::max (1.0e-12, (el + er) * 0.5 / windowPower));
    const float hopSec = (float) (hop / rate);
    const float k = 1.0f - std::exp (-hopSec / std::max (0.001f, param (smoothMs) * 0.001f));
    if (levelDb < param (gateDb))
    {
        confSmooth += k * (0.0f - confSmooth);
        return;
    }

    float az = 0.0f, conf = 0.0f;
    if ((int) param (method) == levelBalance)
    {
        const float theta = std::atan2 ((float) std::sqrt (er), (float) std::sqrt (el));   // 0 = left .. pi/2 = right
        az = (theta / (0.25f * kPi) - 1.0f) * 90.0f;
        conf = (float) std::clamp (std::abs (lr) / std::sqrt (std::max (1.0e-20, el * er)), 0.0, 1.0);
    }
    else
    {
        fft.forward (spec.data());
        const int nb = (int) ildNow.size();
        std::vector<float>& ild = ildNow;
        std::fill (ild.begin(), ild.end(), 0.0f);
        const int lo = std::max (1, (int) (200.0 * size / rate)), hi = std::min (size / 2 - 1, (int) (8000.0 * size / rate));
        std::fill (corr.begin(), corr.end(), dsp::Fft::Complex {});
        double bandL[8] {}, bandR[8] {};
        for (int q = 1; q < size / 2; ++q)
        {
            const auto z = spec[(size_t) q], zc = std::conj (spec[(size_t) (size - q)]);
            const dsp::Fft::Complex L = 0.5f * (z + zc);
            const dsp::Fft::Complex R = dsp::Fft::Complex (0.0f, -0.5f) * (z - zc);
            for (int b = 0; b < nb; ++b)
                if (q >= bandLo[(size_t) b] && q < bandHi[(size_t) b])
                {
                    bandL[b] += std::norm (L);
                    bandR[b] += std::norm (R);
                }
            if (q >= lo && q <= hi)
            {
                const dsp::Fft::Complex c (L.real() * R.real() + L.imag() * R.imag(), L.imag() * R.real() - L.real() * R.imag());   // L conj(R)
                const float m = std::abs (c);
                const dsp::Fft::Complex u = m > 1.0e-20f ? c / m : dsp::Fft::Complex {};
                corr[(size_t) q] = u;
                corr[(size_t) (size - q)] = std::conj (u);
            }
        }
        fft.inverse (corr.data());
        int best = 0;
        float bestV = -1.0e30f;
        for (int lag = -maxLag; lag <= maxLag; ++lag)
        {
            const float v = corr[(size_t) ((lag + size) % size)].real();
            if (v > bestV)
            {
                bestV = v;
                best = lag;
            }
        }
        // Parabolic refinement.
        const float ym = corr[(size_t) ((best - 1 + size) % size)].real(), yp = corr[(size_t) ((best + 1) % size)].real();
        const float den = ym - 2.0f * bestV + yp;
        const float frac = std::abs (den) > 1.0e-12f ? std::clamp (0.5f * (ym - yp) / den, -0.5f, 0.5f) : 0.0f;
        const float itd = ((float) best + frac) / (float) rate;   // + = left later = right first
        conf = std::clamp (bestV / (float) (2 * (hi - lo + 1)), 0.0f, 1.0f);
        for (int b = 0; b < nb; ++b)
            ild[(size_t) b] = (float) (10.0 * std::log10 ((bandR[b] + 1.0e-12) / (bandL[b] + 1.0e-12)));

        // Nearest template; ITD in units of 50 us, ILD of 3 dB.
        const bool front = (int) param (range) == frontOnly;
        float bestCost = 1.0e30f;
        for (const auto& t : templates)
        {
            if (front && std::abs (t.az) > 90.0f)
                continue;
            const float di = (itd - t.itd) / 50.0e-6f;
            float cost = di * di;
            for (int b = 0; b < nb; ++b)
            {
                const float dl = (ild[(size_t) b] - t.ild[(size_t) b]) / 3.0f;
                cost += dl * dl / (float) nb;
            }
            if (cost < bestCost)
            {
                bestCost = cost;
                az = t.az;
            }
        }
    }
    rawAz.store (az);
    azSmooth = wrap180 (azSmooth + k * angleDelta (azSmooth, az));
    confSmooth += k * (conf - confSmooth);
}

void DirectionDetectorNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    outputs[0].copyFrom (in, n);
    const float* l = in.channels[0];
    const float* r = in.channels[std::min (1, in.numChannels - 1)];
    float* oa = outputs[1].channels[0];
    float* oc = outputs[2].channels[0];
    for (int i = 0; i < n; ++i)
    {
        ringL[(size_t) writePos] = l[i];
        ringR[(size_t) writePos] = r[i];
        writePos = (writePos + 1) % size;
        if (++sinceHop >= hop)
        {
            sinceHop = 0;
            analyse();
        }
        oa[i] = azSmooth;
        oc[i] = confSmooth;
    }
    control::finish (outputs[1], n);
    control::finish (outputs[2], n);
    if (! std::isfinite (azSmooth) || ! std::isfinite (confSmooth))
    {
        reset();
        outputs[1].clear (n);
        outputs[2].clear (n);
    }
    azShown.store (azSmooth);
    confShown.store (confSmooth);
}

//==============================================================================
DirectionEnhancerEffect::DirectionEnhancerEffect()
{
    addParameter (PD::number ("amount", "Exaggerate directions", 100.0f, 400.0f, 200.0f, 1.0f, "%"));
    addParameter (PD::number ("max_boost", "At most", 1.0f, 18.0f, 9.0f, 0.1f, "dB"));
    addParameter (PD::number ("width", "Width", 0.0f, 200.0f, 100.0f, 1.0f, "%").withCentre (100.0f));
    addParameter (PD::toggle ("keep_bass", "Keep the bass centred", false));
}

void DirectionEnhancerEffect::prepareEffect (double sr, int)
{
    const double edges[kBands - 1] = { 300.0, 1500.0, 5000.0 };
    for (int s = 0; s < kBands - 1; ++s)
        for (auto& f : split[s])
            f.c = dsp::BiquadDesign::lowPass (edges[s], sr);
    envK = 1.0f - dsp::envCoeff (15.0f, sr);
    gainK = 1.0f - dsp::envCoeff (30.0f, sr);
}

void DirectionEnhancerEffect::clearState() noexcept
{
    for (auto& s : split)
        for (auto& f : s)
        {
            f.a.reset();
            f.b.reset();
        }
    for (int b = 0; b < kBands; ++b)
    {
        envL[b] = envR[b] = 0.0f;
        gL[b] = gR[b] = 1.0f;
    }
}

void DirectionEnhancerEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    if (nc < 2)
        return;
    const float amt = param (amount) * 0.01f, lim = param (maxBoost);
    const float side = param (width) * 0.01f;
    const bool bassMono = param (keepBass) >= 0.5f;
    for (int start = 0; start < n; start += 16)
    {
        const int len = std::min (16, n - start);
        // Target gains from the band envelopes (dB math once per 16 samples).
        float tL[kBands], tR[kBands];
        for (int b = 0; b < kBands; ++b)
        {
            const float ild = 10.0f * std::log10 ((envR[b] + 1.0e-10f) / (envL[b] + 1.0e-10f));
            const float extra = std::clamp ((amt - 1.0f) * ild * 0.5f, -lim, lim);
            tR[b] = std::pow (10.0f, extra / 20.0f);
            tL[b] = 1.0f / tR[b];
        }
        for (int i = start; i < start + len; ++i)
        {
            float restL = ch[0][i], restR = ch[1][i], yl = 0.0f, yr = 0.0f;
            for (int b = 0; b < kBands; ++b)
            {
                // Complementary split: band = LP(rest), rest -= band. The bands always add back up exactly.
                float bl = restL, br = restR;
                if (b < kBands - 1)
                {
                    bl = split[b][0].process (restL);
                    br = split[b][1].process (restR);
                    restL -= bl;
                    restR -= br;
                }
                envL[b] += envK * (bl * bl - envL[b]);
                envR[b] += envK * (br * br - envR[b]);
                gL[b] += gainK * (tL[b] - gL[b]);
                gR[b] += gainK * (tR[b] - gR[b]);
                if (b == 0 && bassMono)
                {
                    const float m = 0.5f * (bl + br);
                    yl += m;
                    yr += m;
                }
                else
                {
                    yl += bl * gL[b];
                    yr += br * gR[b];
                }
            }
            const float m = 0.5f * (yl + yr), s = 0.5f * (yl - yr) * side;
            ch[0][i] = m + s;
            ch[1][i] = m - s;
        }
    }
}

//==============================================================================
DuckerNode::DuckerNode()
{
    addParameter (PD::number ("threshold", "Duck when the sidechain is above", -70.0f, 0.0f, -40.0f, 1.0f, "dB"));
    addParameter (PD::number ("depth", "Turn down by", 0.0f, 60.0f, 15.0f, 0.5f, "dB"));
    addParameter (PD::number ("attack", "Attack", 1.0f, 500.0f, 30.0f, 0.0f, "ms").withLog());
    addParameter (PD::number ("hold", "Hold", 0.0f, 3000.0f, 300.0f, 1.0f, "ms"));
    addParameter (PD::number ("release", "Release", 10.0f, 5000.0f, 600.0f, 0.0f, "ms").withLog());
}

std::string DuckerNode::getReadout() const
{
    char b[48];
    std::snprintf (b, sizeof (b), "Turned down %.1f dB", (double) shown.load());
    return b;
}

void DuckerNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    const auto& in = inputs[0];
    const auto& sc = inputs[1];
    auto& out = outputs[0];
    const float th = dsp::dbToGain (param (thresholdDb));
    const float depth = isBypassActive() ? 0.0f : param (depthDb);
    const float envA = 1.0f - dsp::envCoeff (5.0f, rate), envR = 1.0f - dsp::envCoeff (80.0f, rate);
    const float att = coeff (param (attackMs), rate), rel = coeff (param (releaseMs), rate);
    const int holdN = (int) (param (holdMs) * 0.001 * rate);
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int c = 0; c < sc.numChannels; ++c)
            x = std::max (x, std::abs (sc.channels[c][i]));
        env += (x > env ? envA : envR) * (x - env);
        if (env > th)
            holdLeft = holdN + 1;
        const float target = holdLeft > 0 ? depth : 0.0f;
        if (holdLeft > 0)
            --holdLeft;
        reductionDb += (target > reductionDb ? att : rel) * (target - reductionDb);
        const float g = std::pow (10.0f, -reductionDb / 20.0f);
        for (int c = 0; c < out.numChannels; ++c)
            out.channels[c][i] = in.channels[std::min (c, in.numChannels - 1)][i] * g;
    }
    out.silent = in.silent;
    if (! std::isfinite (env) || ! std::isfinite (reductionDb))
        reset();
    shown.store (reductionDb);
}

//==============================================================================
AutoLevelEffect::AutoLevelEffect()
{
    addParameter (PD::number ("target", "Target level", -40.0f, -6.0f, -20.0f, 0.5f, "dB"));
    addParameter (PD::number ("max_boost", "Boost at most", 0.0f, 30.0f, 12.0f, 0.5f, "dB"));
    addParameter (PD::number ("max_cut", "Cut at most", 0.0f, 30.0f, 12.0f, 0.5f, "dB"));
    addParameter (PD::number ("speed", "Reaction time", 0.2f, 20.0f, 3.0f, 0.1f, "s").withLog());
    addParameter (PD::number ("gate", "Don't boost below", -90.0f, -20.0f, -50.0f, 1.0f, "dB"));
}

std::string AutoLevelEffect::getReadout() const
{
    char b[48];
    std::snprintf (b, sizeof (b), "Gain now %+.1f dB", (double) shown.load());
    return b;
}

void AutoLevelEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float powK = 1.0f - dsp::envCoeff (400.0f, sampleRate);
    const float sec = param (speed);
    for (int start = 0; start < n; start += 32)
    {
        const int len = std::min (32, n - start);
        for (int i = start; i < start + len; ++i)
        {
            float x = 0.0f;
            for (int c = 0; c < nc; ++c)
                x += ch[c][i] * ch[c][i];
            power += powK * (x / (float) std::max (1, nc) - power);
        }
        const float levelDb = 10.0f * std::log10 (power + 1.0e-12f);
        const float before = gainDb;
        if (levelDb > param (gateDb))
        {
            const float want = std::clamp (param (targetDb) - levelDb, -param (maxCutDb), param (maxBoostDb));
            // Loud jumps are caught 4x faster than quiet stretches are lifted.
            const float t = want < gainDb ? sec * 0.25f : sec;
            gainDb += (want - gainDb) * (1.0f - std::exp (-(float) len / (float) (t * sampleRate)));
        }
        const float g0 = dsp::dbToGain (before), g1 = dsp::dbToGain (gainDb);
        for (int i = 0; i < len; ++i)
        {
            const float g = g0 + (g1 - g0) * (float) (i + 1) / (float) len;
            for (int c = 0; c < nc; ++c)
                ch[c][start + i] *= g;
        }
    }
    shown.store (gainDb);
}

} // namespace vc
