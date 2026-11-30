#include "ParametricEqNode.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace vc {

namespace {
constexpr int kChunk = 16;               // coefficient update interval while gliding
constexpr double kGlideMs = 20.0;
constexpr double kIdleGainDb = 0.05;
constexpr double kHpfIdleHz = 5.0;
} // namespace

const char* ParametricEqNode::bandPrefix (int b) noexcept
{
    static const char* p[] = { "hpf", "ls", "p1", "p2", "p3", "hs" };
    return p[b];
}

const char* ParametricEqNode::bandName (int b) noexcept
{
    static const char* p[] = { "High-pass", "Low shelf", "Peak 1", "Peak 2", "Peak 3", "High shelf" };
    return p[b];
}

ParametricEqNode::ParametricEqNode()
{
    struct Def { double f, q; };
    const Def defs[numBands] = { { 80, 0.707 }, { 120, 0.707 }, { 300, 1.0 }, { 1500, 1.0 }, { 4000, 1.0 }, { 8000, 0.707 } };

    for (int b = 0; b < numBands; ++b)
    {
        const std::string pre = bandPrefix (b);
        const std::string grp = bandName (b);
        auto& band = bands[(size_t) b];

        band.onIdx = addParameter (ParamDescriptor::toggle (pre + "_on", grp, false, grp));
        band.freqIdx = addParameter (ParamDescriptor::number (pre + "_freq", "Frequency", 20, 20000, (float) defs[b].f, 0, "Hz", grp).withLog());
        if (b != hpf)
            band.gainIdx = addParameter (ParamDescriptor::number (pre + "_gain", "Gain", -24, 24, 0, 0.1f, "dB", grp));
        if (b >= peak1 && b <= peak3)
            band.qIdx = addParameter (ParamDescriptor::number (pre + "_q", "Q", 0.1f, 18.0f, (float) defs[b].q, 0.01f, "", grp).withLog());
    }
}

int ParametricEqNode::paramIndex (int band, const char* field) const noexcept
{
    const auto& b = bands[(size_t) band];
    const std::string_view f (field);
    if (f == "on") return b.onIdx;
    if (f == "freq") return b.freqIdx;
    if (f == "gain") return b.gainIdx;
    if (f == "q") return b.qIdx;
    return -1;
}

bool ParametricEqNode::bandWantsOn (int b) const noexcept
{
    const auto& band = bands[(size_t) b];
    if (isBypassActive() || param (band.onIdx) < 0.5f)
        return false;
    if (band.gainIdx >= 0 && std::abs (param (band.gainIdx)) < kIdleGainDb)
        return false;
    return true;
}

void ParametricEqNode::targetFor (int b, double& f, double& g, double& q, bool& wantsOn) const noexcept
{
    const auto& band = bands[(size_t) b];
    wantsOn = bandWantsOn (b);
    f = param (band.freqIdx);
    g = band.gainIdx >= 0 ? param (band.gainIdx) : 0.0;
    q = band.qIdx >= 0 ? param (band.qIdx) : 0.707;
    if (! wantsOn)
    {
        // Glide towards identity.
        if (b == hpf)
            f = kHpfIdleHz;
        else
            g = 0.0;
    }
}

dsp::BiquadCoeffs ParametricEqNode::design (int b, double f, double g, double q) const noexcept
{
    using D = dsp::BiquadDesign;
    switch (b)
    {
        case hpf:       return D::highPass (f, sr);
        case lowShelf:  return D::lowShelf (f, g, sr);
        case highShelf: return D::highShelf (f, g, sr);
        default:        return D::peak (f, g, q, sr);
    }
}

void ParametricEqNode::prepare (double sampleRate, int)
{
    sr = sampleRate;
    reset();
}

void ParametricEqNode::reset() noexcept
{
    bool any = false;
    for (int b = 0; b < numBands; ++b)
    {
        auto& band = bands[(size_t) b];
        bool wants = false;
        targetFor (b, band.freq, band.gain, band.q, wants);
        band.active = wants;
        band.k = design (b, band.freq, band.gain, band.q);
        for (auto& s : band.state)
            s.reset();
        any = any || wants;
    }
    anyActive.store (any, std::memory_order_relaxed);
}

bool ParametricEqNode::canSkip() const noexcept
{
    // REAL-TIME SAFE
    if (anyActive.load (std::memory_order_relaxed))
        return false;
    for (int b = 0; b < numBands; ++b)
        if (bandWantsOn (b))
            return false;
    return true;
}

void ParametricEqNode::updateBand (int b, double coeff, bool snap) noexcept
{
    // REAL-TIME CRITICAL
    auto& band = bands[(size_t) b];
    double tf, tg, tq;
    bool wants;
    targetFor (b, tf, tg, tq, wants);

    if (wants && ! band.active)
    {
        // Start from identity so enabling glides in.
        band.active = true;
        for (auto& s : band.state)
            s.reset();
        if (b == hpf)
            band.freq = kHpfIdleHz;
        else
        {
            band.gain = 0.0;
            band.freq = tf;
            band.q = tq;
        }
    }
    if (! band.active)
        return;

    const bool moving = std::abs (std::log (band.freq / tf)) > 1e-4 || std::abs (band.gain - tg) > 1e-3
                        || std::abs (band.q - tq) > 1e-4;
    if (moving && ! snap)
    {
        band.freq = std::exp (std::log (band.freq) + (std::log (tf) - std::log (band.freq)) * coeff);
        band.gain += (tg - band.gain) * coeff;
        band.q += (tq - band.q) * coeff;
        band.k = design (b, band.freq, band.gain, band.q);
    }
    else if (moving || snap)
    {
        band.freq = tf;
        band.gain = tg;
        band.q = tq;
        band.k = design (b, band.freq, band.gain, band.q);
    }

    if (! wants && ! moving)
        band.active = false; // reached identity: stop processing this band
}

void ParametricEqNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    auto& out = outputs[0];
    out.copyFrom (inputs[0], n);
    out.silent = false;

    const double coeff = 1.0 - std::exp (-(double) kChunk / (sr * kGlideMs * 0.001));

    for (int start = 0; start < n; start += kChunk)
    {
        const int len = std::min (kChunk, n - start);
        bool any = false;
        for (int b = 0; b < numBands; ++b)
        {
            updateBand (b, coeff, false);
            auto& band = bands[(size_t) b];
            if (! band.active)
                continue;
            any = true;
            for (int c = 0; c < out.numChannels; ++c)
            {
                float* x = out.channels[c] + start;
                auto& st = band.state[(size_t) c];
                for (int i = 0; i < len; ++i)
                    x[i] = st.process (band.k, x[i]);
            }
        }
        anyActive.store (any, std::memory_order_relaxed);
    }

    // Safety net: a NaN / inf (bad driver data, denormal storm) would stick in
    // the biquad state forever. Replace it and restart the filters clean.
    bool finite = true;
    for (int c = 0; c < out.numChannels; ++c)
        for (int i = 0; i < n; ++i)
            finite = finite && std::isfinite (out.channels[c][i]);
    if (! finite)
    {
        for (int c = 0; c < out.numChannels; ++c)
            for (int i = 0; i < n; ++i)
                if (! std::isfinite (out.channels[c][i]))
                    out.channels[c][i] = 0.0f;
        for (auto& band : bands)
            for (auto& st : band.state)
                st = {};
    }
}

double ParametricEqNode::responseDb (double f) const noexcept
{
    double total = 0.0;
    for (int b = 0; b < numBands; ++b)
    {
        double tf, tg, tq;
        bool wants;
        targetFor (b, tf, tg, tq, wants);
        if (wants)
            total += design (b, tf, tg, tq).magnitudeDb (f, sr);
    }
    return total;
}

} // namespace vc
