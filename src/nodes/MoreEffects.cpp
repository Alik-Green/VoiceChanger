#include "MoreEffects.h"

#include <algorithm>
#include <cmath>

namespace vc {

namespace {
constexpr double twoPi = 6.283185307179586;
constexpr double pi = 3.14159265358979323846;
inline float pct (float v) noexcept { return v * 0.01f; }
inline float flushDenormal (float x) noexcept { return std::abs (x) < 1.0e-15f ? 0.0f : x; }

/** LFO shapes, phase in [0, 1). Output -1..1. */
inline float lfo (double phase, int shape) noexcept
{
    switch (shape)
    {
        case 1: return (float) (phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase);   // triangle
        case 2:                                                                            // soft square
        {
            const float s = (float) std::sin (twoPi * phase);
            return std::tanh (6.0f * s) / std::tanh (6.0f);
        }
        default: return (float) std::sin (twoPi * phase);
    }
}

inline void advance (double& phase, double inc) noexcept
{
    phase += inc;
    if (phase >= 1.0)
        phase -= std::floor (phase);
}

/** PolyBLEP correction for band-limited saw / pulse. */
inline double polyBlep (double t, double dt) noexcept
{
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt)
    {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}
} // namespace

//==============================================================================
FilterEffect::FilterEffect()
{
    addParameter (ParamDescriptor::choice ("mode", "Type", { "Low-pass", "High-pass", "Band-pass", "Notch" }, 0));
    addParameter (ParamDescriptor::number ("cutoff_hz", "Cutoff", 20.0f, 20000.0f, 1200.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("resonance", "Resonance", 0.5f, 12.0f, 0.707f, 0.01f).withCentre (2.0f));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void FilterEffect::clearState() noexcept
{
    for (auto& f : svf) f.clear();
    smoothedCutoff = -1.0f;
}

void FilterEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const int m = (int) param (mode);
    const float target = param (cutoff);
    const float q = param (resonance);
    const float wet = pct (param (mix));
    if (smoothedCutoff < 0.0f)
        smoothedCutoff = target;
    const float k = 1.0f - dsp::envCoeff (15.0f, sampleRate);
    for (int i = 0; i < n; ++i)
    {
        // Glide in the log domain: sweeps sound even, no zipper.
        smoothedCutoff = std::exp (std::log (smoothedCutoff) + k * (std::log (target) - std::log (smoothedCutoff)));
        if ((i & 7) == 0)
        {
            svf[0].set (smoothedCutoff, q, sampleRate);
            svf[1].g = svf[0].g; svf[1].k = svf[0].k; svf[1].a1 = svf[0].a1; svf[1].a2 = svf[0].a2; svf[1].a3 = svf[0].a3;
        }
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            const auto o = svf[(size_t) c].process (x);
            float y = o.low;
            if (m == 1) y = o.high;
            else if (m == 2) y = svf[(size_t) c].k * o.band;   // unity gain at the centre
            else if (m == 3) y = o.low + o.high;
            ch[c][i] = x + wet * (y - x);
        }
    }
}

//==============================================================================
TremoloEffect::TremoloEffect()
{
    addParameter (ParamDescriptor::number ("rate_hz", "Rate", 0.1f, 20.0f, 5.0f, 0.01f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("depth", "Depth", 0.0f, 100.0f, 60.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::choice ("shape", "Shape", { "Sine", "Triangle", "Square" }, 0));
    addParameter (ParamDescriptor::choice ("mode", "Mode", { "Tremolo", "Auto-pan" }, 0));
}

void TremoloEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const double inc = param (rate) / sampleRate;
    const float targetDepth = pct (param (depth));
    const int sh = (int) param (shape);
    const bool pan = param (mode) >= 0.5f && nc == 2;
    if (depthNow < 0.0f)
        depthNow = targetDepth;
    const float k = 1.0f - dsp::envCoeff (20.0f, sampleRate);
    for (int i = 0; i < n; ++i)
    {
        depthNow += k * (targetDepth - depthNow);
        const float l = lfo (phase, sh);
        advance (phase, inc);
        if (pan)
        {
            const float p = depthNow * l;   // -1 left .. 1 right
            ch[0][i] *= std::min (1.0f, 1.0f - p);
            ch[1][i] *= std::min (1.0f, 1.0f + p);
        }
        else
        {
            const float g = 1.0f - depthNow * (0.5f - 0.5f * l);
            for (int c = 0; c < nc; ++c)
                ch[c][i] *= g;
        }
    }
}

//==============================================================================
VibratoEffect::VibratoEffect()
{
    addParameter (ParamDescriptor::number ("rate_hz", "Rate", 0.1f, 14.0f, 5.5f, 0.01f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("depth_cents", "Depth", 0.0f, 200.0f, 35.0f, 1.0f, "cents"));
}

float VibratoEffect::swingSamples() const noexcept
{
    // Peak pitch deviation r = 2^(cents/1200) - 1 comes from a delay swing of
    // A samples at rate f: r = 2 pi f A / sr.
    const double r = std::pow (2.0, param (depth) / 1200.0) - 1.0;
    const double a = r * sampleRate / (twoPi * std::max (0.1f, param (rate)));
    return (float) std::min (a, maxSwingMs * 0.001 * sampleRate);
}

int VibratoEffect::getCreativeDelaySamples() const noexcept
{
    return (int) std::lround (swingSamples());
}

void VibratoEffect::prepareEffect (double sr, int)
{
    for (auto& l : lines)
        l.prepare ((int) std::ceil (2.0 * maxSwingMs * 0.001 * sr) + 8);
}

void VibratoEffect::clearState() noexcept
{
    for (auto& l : lines) l.clear();
    phase = 0.0;
    swingNow = -1.0f;
}

void VibratoEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float target = swingSamples();
    if (swingNow < 0.0f)
        swingNow = target;
    const float k = 1.0f - dsp::envCoeff (30.0f, sampleRate);
    const double inc = param (rate) / sampleRate;
    for (int i = 0; i < n; ++i)
    {
        swingNow += k * (target - swingNow);
        const float d = 2.0f + swingNow * (1.0f + (float) std::sin (twoPi * phase));
        advance (phase, inc);
        for (int c = 0; c < nc; ++c)
        {
            lines[(size_t) c].push (ch[c][i]);
            ch[c][i] = lines[(size_t) c].readFrac (d);
        }
    }
}

//==============================================================================
PhaserEffect::PhaserEffect()
{
    addParameter (ParamDescriptor::number ("rate_hz", "Rate", 0.02f, 10.0f, 0.4f, 0.01f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("depth", "Depth", 0.0f, 100.0f, 80.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::choice ("stages", "Stages", { "4", "6", "8", "12" }, 1));
    addParameter (ParamDescriptor::number ("feedback", "Feedback", 0.0f, 90.0f, 40.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
}

void PhaserEffect::clearState() noexcept
{
    for (auto& chain : ap)
        for (auto& a : chain)
            a.clear();
    fbState = { 0.0f, 0.0f };
    phase = 0.0;
}

void PhaserEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    static constexpr int stageCounts[4] = { 4, 6, 8, 12 };
    const int numStages = stageCounts[std::clamp ((int) param (stages), 0, 3)];
    const double inc = param (rate) / sampleRate;
    const float dep = pct (param (depth));
    const float fb = pct (param (feedback));
    const float wet = pct (param (mix));
    constexpr double fMin = 180.0, fMax = 4200.0;
    float coeff[2] = { 0.0f, 0.0f };
    for (int i = 0; i < n; ++i)
    {
        if ((i & 3) == 0)
            for (int c = 0; c < nc; ++c)
            {
                double ph = phase + (c == 1 ? 0.25 : 0.0);
                ph -= std::floor (ph);
                const double sweep = 0.5 + 0.5 * dep * std::sin (twoPi * ph);
                const double f = fMin * std::pow (fMax / fMin, sweep);
                const double t = std::tan (pi * std::min (f, sampleRate * 0.45) / sampleRate);
                coeff[c] = (float) ((t - 1.0) / (t + 1.0));
            }
        advance (phase, inc);
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            float y = x + fb * fbState[(size_t) c];
            for (int s = 0; s < numStages; ++s)
            {
                ap[(size_t) c][(size_t) s].a = coeff[c];
                y = ap[(size_t) c][(size_t) s].process (y);
            }
            fbState[(size_t) c] = flushDenormal (std::tanh (y));
            ch[c][i] = (1.0f - wet) * x + wet * y;
        }
    }
}

//==============================================================================
RingModEffect::RingModEffect()
{
    addParameter (ParamDescriptor::number ("freq_hz", "Frequency", 1.0f, 4000.0f, 30.0f, 0.1f, "Hz").withLog());
    addParameter (ParamDescriptor::choice ("shape", "Shape", { "Sine", "Triangle", "Square" }, 0));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void RingModEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const double inc = param (frequency) / sampleRate;
    const int sh = (int) param (shape);
    const float wet = pct (param (mix));
    for (int i = 0; i < n; ++i)
    {
        const float m = lfo (phase, sh);
        advance (phase, inc);
        const float g = 1.0f - wet + wet * m;
        for (int c = 0; c < nc; ++c)
            ch[c][i] *= g;
    }
}

//==============================================================================
AutoWahEffect::AutoWahEffect()
{
    addParameter (ParamDescriptor::number ("sensitivity_db", "Sensitivity", -12.0f, 36.0f, 12.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("low_hz", "From", 100.0f, 2000.0f, 300.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("high_hz", "To", 500.0f, 8000.0f, 2500.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("resonance", "Resonance", 0.7f, 12.0f, 4.0f, 0.01f));
    addParameter (ParamDescriptor::number ("release_ms", "Release", 10.0f, 1000.0f, 120.0f, 1.0f, "ms").withLog());
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void AutoWahEffect::clearState() noexcept
{
    for (auto& f : svf) f.clear();
    env = 0.0f;
}

void AutoWahEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float sens = dsp::dbToGain (param (sensitivity));
    const float lo = param (low), hi = std::max (param (low) * 1.05f, param (high));
    const float q = param (resonance);
    const float att = dsp::envCoeff (4.0f, sampleRate), rel = dsp::envCoeff (param (release), sampleRate);
    const float wet = pct (param (mix));
    for (int i = 0; i < n; ++i)
    {
        float peak = 0.0f;
        for (int c = 0; c < nc; ++c)
            peak = std::max (peak, std::abs (ch[c][i]));
        env = peak + (peak > env ? att : rel) * (env - peak);
        if ((i & 7) == 0)
        {
            const float e = std::min (1.0f, std::sqrt (env * sens));
            const float f = lo * std::pow (hi / lo, e);
            svf[0].set (f, q, sampleRate);
            svf[1].g = svf[0].g; svf[1].k = svf[0].k; svf[1].a1 = svf[0].a1; svf[1].a2 = svf[0].a2; svf[1].a3 = svf[0].a3;
        }
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            const auto o = svf[(size_t) c].process (x);
            const float y = 1.4f * svf[(size_t) c].k * o.band + 0.15f * o.low;
            ch[c][i] = x + wet * (y - x);
        }
    }
}

//==============================================================================
FrequencyShifterEffect::FrequencyShifterEffect()
{
    addParameter (ParamDescriptor::number ("shift_hz", "Shift", -1000.0f, 1000.0f, 60.0f, 0.1f, "Hz").withCentre (0.0f));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void FrequencyShifterEffect::clearState() noexcept
{
    for (auto& h : hilbert) h.clear();
    phase = 0.0;
}

void FrequencyShifterEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const double inc = param (shift) / sampleRate;
    const float wet = pct (param (mix));
    for (int i = 0; i < n; ++i)
    {
        const float co = (float) std::cos (twoPi * phase), si = (float) std::sin (twoPi * phase);
        phase += inc;
        phase -= std::floor (phase);
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            const auto a = hilbert[(size_t) c].process (x);
            const float y = a.re * co - a.im * si;
            // The dry reference is the (one sample) delayed input the network aligns to.
            ch[c][i] = (1.0f - wet) * a.re + wet * y;
        }
    }
}

//==============================================================================
VocoderEffect::VocoderEffect() : VocoderEffect (false) {}

VocoderEffect::VocoderEffect (bool whisper)
{
    // Same parameter list for both (so the enum stays valid); Whisper shows a
    // noise carrier and hides nothing - its defaults make it a whisper.
    addParameter (ParamDescriptor::choice ("carrier", "Carrier", { "Saw", "Pulse", "Noise (whisper)", "Chord" }, whisper ? 2 : 0));
    addParameter (ParamDescriptor::number ("note_hz", "Note", minNoteHz, maxNoteHz, 110.0f, 0.1f, "Hz").withLog());
    addParameter (ParamDescriptor::choice ("bands", "Bands", { "8", "12", "16", "24", "32" }, whisper ? 3 : 2));
    addParameter (ParamDescriptor::number ("formant_st", "Formant", -12.0f, 12.0f, 0.0f, 0.1f, "st").withCentre (0.0f));
    addParameter (ParamDescriptor::number ("release_ms", "Release", 5.0f, 300.0f, whisper ? 25.0f : 40.0f, 1.0f, "ms").withLog());
    addParameter (ParamDescriptor::number ("noise", "Breath", 0.0f, 100.0f, whisper ? 0.0f : 12.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void VocoderEffect::prepareEffect (double, int)
{
    designedBands = -1;
}

void VocoderEffect::clearState() noexcept
{
    for (auto& b : bandState)
    {
        for (auto& f : b.analysis) f.clear();
        for (auto& f : b.synthesis) f.clear();
        b.env = 0.0f;
        b.carrierEnv = 0.0f;
    }
    phases[0] = phases[1] = phases[2] = 0.0;
    noiseLp = 0.0f;
    designedBands = -1;
}

void VocoderEffect::design (int numBands, float formantSt) noexcept
{
    const double lo = 110.0, hi = std::min (7600.0, sampleRate * 0.42);
    const double ratio = std::pow (hi / lo, 1.0 / (numBands - 1));
    const double q = std::sqrt (ratio) / (ratio - 1.0) * 1.2;
    const double shift = std::pow (2.0, formantSt / 12.0);
    for (int b = 0; b < numBands; ++b)
    {
        const double f = lo * std::pow (ratio, b);
        for (auto& s : bandState[(size_t) b].analysis)
            s.set (f, q, sampleRate);
        for (auto& s : bandState[(size_t) b].synthesis)
            s.set (std::min (f * shift, sampleRate * 0.45), q, sampleRate);
    }
    designedBands = numBands;
    designedFormant = formantSt;
    // Each band's carrier is normalised to the band's own level, so the sum
    // tracks the voice's level; a little headroom for overlapping bands.
    outGain = 0.7f;
}

float VocoderEffect::carrierSample() noexcept
{
    const int kind = (int) param (carrier);
    const double f0 = std::clamp ((double) param (note), (double) minNoteHz, (double) maxNoteHz);
    const float breath = pct (param (noiseMix));
    const float white = noise.next();
    if (kind == 2)
        return white;

    auto saw = [&] (double& ph, double freq)
    {
        const double dt = freq / sampleRate;
        double v = 2.0 * ph - 1.0 - polyBlep (ph, dt);
        ph += dt;
        if (ph >= 1.0) ph -= 1.0;
        return (float) v;
    };
    float tone = 0.0f;
    if (kind == 1)
    {
        const double dt = f0 / sampleRate;
        double ph = phases[0];
        double v = (ph < 0.5 ? 1.0 : -1.0) + polyBlep (ph, dt);
        double ph2 = ph + 0.5; if (ph2 >= 1.0) ph2 -= 1.0;
        v -= polyBlep (ph2, dt);
        phases[0] += dt;
        if (phases[0] >= 1.0) phases[0] -= 1.0;
        tone = (float) v * 0.8f;
    }
    else if (kind == 3)
    {
        tone = 0.5f * (saw (phases[0], f0) + saw (phases[1], f0 * 1.4983) + saw (phases[2], f0 * 2.0));
    }
    else
    {
        tone = saw (phases[0], f0);
    }
    return tone + breath * white;
}

void VocoderEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    static constexpr int bandCounts[5] = { 8, 12, 16, 24, 32 };
    const int numBands = bandCounts[std::clamp ((int) param (bands), 0, 4)];
    const float formantSt = param (formant);
    if (numBands != designedBands || std::abs (formantSt - designedFormant) > 0.01f)
        design (numBands, formantSt);
    const float att = dsp::envCoeff (2.0f, sampleRate), rel = dsp::envCoeff (param (release), sampleRate);
    const float carrierRel = dsp::envCoeff (25.0f, sampleRate);
    const float wet = pct (param (mix));
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int c = 0; c < nc; ++c)
            x += ch[c][i];
        x /= (float) std::max (1, nc);
        const float car = carrierSample();
        float y = 0.0f;
        for (int b = 0; b < numBands; ++b)
        {
            auto& band = bandState[(size_t) b];
            float a = band.analysis[0].k * band.analysis[0].process (x).band;
            a = band.analysis[1].k * band.analysis[1].process (a).band;
            const float level = std::abs (a);
            band.env = level + (level > band.env ? att : rel) * (band.env - level);
            float s = band.synthesis[0].k * band.synthesis[0].process (car).band;
            s = band.synthesis[1].k * band.synthesis[1].process (s).band;
            // Normalise the carrier band to unit level, so the output band
            // follows the voice band whatever the carrier's spectrum is.
            const float cl = std::abs (s);
            band.carrierEnv = cl + carrierRel * (band.carrierEnv - cl);
            y += s * band.env / std::max (band.carrierEnv, 2.0e-4f);
        }
        y = flushDenormal (y * outGain);
        for (int c = 0; c < nc; ++c)
            ch[c][i] = ch[c][i] + wet * (y - ch[c][i]);
    }
}

//==============================================================================
RadioEffect::RadioEffect()
{
    addParameter (ParamDescriptor::choice ("preset", "Sound", { "Telephone", "AM radio", "Walkie-talkie", "Megaphone", "Old record" }, 0));
    addParameter (ParamDescriptor::number ("drive", "Drive", 0.0f, 100.0f, 30.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("noise", "Noise", 0.0f, 100.0f, 25.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void RadioEffect::clearState() noexcept
{
    for (auto& c : st)
        for (auto& s : c)
            s.reset();
    env = crackle = 0.0f;
    squelchLeft = 0;
    talking = false;
    quietFor = 0;
    designed = -1;
}

void RadioEffect::designFor (int p) noexcept
{
    struct Shape { double hp, lp, midF, midDb; };
    static constexpr Shape shapes[5] = {
        { 320.0, 3400.0, 1600.0, 5.0 },    // telephone
        { 200.0, 4500.0, 1200.0, 3.0 },    // AM radio
        { 500.0, 2800.0, 1500.0, 6.0 },    // walkie-talkie
        { 600.0, 4200.0, 2000.0, 10.0 },   // megaphone
        { 160.0, 6000.0, 900.0, 2.0 },     // old record
    };
    const auto& s = shapes[std::clamp (p, 0, 4)];
    hp1 = hp2 = dsp::BiquadDesign::highPass (s.hp, sampleRate);
    lp1 = lp2 = dsp::BiquadDesign::lowPass (s.lp, sampleRate);
    mid = dsp::BiquadDesign::peak (s.midF, s.midDb, 1.0, sampleRate);
    designed = p;
}

void RadioEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const int p = (int) param (preset);
    if (p != designed)
        designFor (p);
    const float g = 1.0f + 19.0f * pct (param (drive)) * pct (param (drive));
    const float norm = 0.5f / std::tanh (0.5f * g);
    const float noiseAmt = pct (param (noise));
    const float wet = pct (param (mix));
    const float envRel = dsp::envCoeff (80.0f, sampleRate);
    const int squelchLen = (int) (0.16 * sampleRate);
    const float hiss = noiseAmt * (p == 4 ? 0.006f : 0.012f);
    for (int i = 0; i < n; ++i)
    {
        float peak = 0.0f;
        for (int c = 0; c < nc; ++c)
            peak = std::max (peak, std::abs (ch[c][i]));
        env = std::max (peak, env * envRel);

        // Walkie-talkie squelch: a short burst of static after you stop talking.
        if (env > 0.02f)
        {
            talking = true;
            quietFor = 0;
        }
        else if (talking && ++quietFor > (int) (0.05 * sampleRate))
        {
            talking = false;
            if (p == 2 && noiseAmt > 0.0f)
                squelchLeft = squelchLen;
        }

        float extra = rng.next() * hiss * (talking ? 1.0f : 0.35f);
        if (squelchLeft > 0)
        {
            const float t = (float) squelchLeft / (float) squelchLen;
            extra += rng.next() * 0.25f * noiseAmt * std::min (1.0f, 4.0f * t);
            --squelchLeft;
        }
        if (p == 4)
        {
            // Crackle: sparse, decaying clicks.
            if (rng.next() > 1.0f - 0.0004f * (0.2f + noiseAmt))
                crackle = rng.next() * 0.3f * noiseAmt;
            extra += crackle;
            crackle *= 0.6f;
        }

        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            auto& s = st[(size_t) c];
            float y = s[0].process (hp1, x + extra);
            y = s[1].process (hp2, y);
            y = s[2].process (mid, y);
            y = std::tanh (g * y) * norm;
            y = s[3].process (lp1, y);
            y = s[4].process (lp2, y);
            ch[c][i] = x + wet * (y - x);
        }
    }
}

//==============================================================================
StutterEffect::StutterEffect()
{
    addParameter (ParamDescriptor::number ("slice_ms", "Slice", 20.0f, maxSliceMs, 120.0f, 1.0f, "ms"));
    addParameter (ParamDescriptor::number ("chance", "Chance", 0.0f, 100.0f, 25.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("repeats", "Repeats", 1.0f, 16.0f, 3.0f, 1.0f));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void StutterEffect::prepareEffect (double sr, int)
{
    const int len = (int) std::ceil (maxSliceMs * 0.001 * sr) + 4;
    for (auto& h : history) h.assign ((size_t) len, 0.0f);
    for (auto& l : loop) l.assign ((size_t) len, 0.0f);
}

void StutterEffect::clearState() noexcept
{
    for (auto& h : history) std::fill (h.begin(), h.end(), 0.0f);
    histPos = loopPos = repeatsLeft = sinceSlice = 0;
    looping = triggerHeld = false;
    fade = 0.0f;
}

void StutterEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const int histLen = (int) history[0].size();
    if (histLen == 0)
        return;
    const int len = std::clamp ((int) std::lround (param (slice) * 0.001 * sampleRate), 16, histLen - 1);
    const auto* trig = eventInput (1);
    const bool triggered = trig != nullptr;   // wired: trigger mode
    const float wet = pct (param (mix));
    const float fadeStep = 1.0f / (float) std::max (8.0, 0.003 * sampleRate);
    const int edge = std::min (len / 4, (int) (0.002 * sampleRate) + 1);
    int ev = 0;

    auto capture = [&]
    {
        sliceLen = len;
        for (int c = 0; c < nc; ++c)
            for (int k = 0; k < len; ++k)
            {
                float v = history[(size_t) c][(size_t) ((histPos - len + k + histLen) % histLen)];
                // Short fades at the slice edges so the loop doesn't click.
                if (k < edge) v *= (float) k / (float) edge;
                else if (k >= len - edge) v *= (float) (len - 1 - k) / (float) edge;
                loop[(size_t) c][(size_t) k] = v;
            }
        loopPos = 0;
        looping = true;
    };

    for (int i = 0; i < n; ++i)
    {
        if (triggered)
            while (ev < trig->count && trig->events[ev].offset <= i)
            {
                const bool on = trig->events[ev].isOn();
                if (on && ! triggerHeld)
                {
                    capture();
                    repeatsLeft = 1 << 30;   // until the trigger ends
                }
                else if (! on && triggerHeld)
                {
                    repeatsLeft = 0;
                }
                triggerHeld = on;
                ++ev;
            }

        if (! triggered && ++sinceSlice >= len)
        {
            sinceSlice = 0;
            if (! looping && rng.next() * 0.5f + 0.5f < pct (param (chance)))
            {
                capture();
                repeatsLeft = (int) param (repeats);
            }
        }

        const bool active = looping && repeatsLeft > 0;
        fade = active ? std::min (1.0f, fade + fadeStep) : std::max (0.0f, fade - fadeStep);
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            history[(size_t) c][(size_t) histPos] = x;
            const float l = looping ? loop[(size_t) c][(size_t) loopPos] : 0.0f;
            const float y = x + fade * (l - x);
            ch[c][i] = x + wet * (y - x);
        }
        histPos = (histPos + 1) % histLen;
        if (looping && ++loopPos >= sliceLen)
        {
            loopPos = 0;
            if (repeatsLeft > 0 && repeatsLeft < (1 << 30))
                --repeatsLeft;
        }
        if (looping && repeatsLeft <= 0 && fade <= 0.0f)
            looping = false;
    }
}

//==============================================================================
DeEsserEffect::DeEsserEffect()
{
    addParameter (ParamDescriptor::number ("freq_hz", "Frequency", 2500.0f, 12000.0f, 5500.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("threshold_db", "Threshold", -60.0f, 0.0f, -28.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("range_db", "Range", 0.0f, 24.0f, 10.0f, 0.5f, "dB"));
}

void DeEsserEffect::clearState() noexcept
{
    for (auto& s : split) s.clear();
    env = 0.0f;
    gain = 1.0f;
    reductionDb.store (0.0f, std::memory_order_relaxed);
}

void DeEsserEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    split[0].set (param (frequency), 0.707, sampleRate);
    split[1] = { split[1].ic1, split[1].ic2, split[0].g, split[0].k, split[0].a1, split[0].a2, split[0].a3 };
    const float thr = param (threshold);
    const float rangeDb = param (range);
    const float att = dsp::envCoeff (1.0f, sampleRate), rel = dsp::envCoeff (60.0f, sampleRate);
    const float gk = 1.0f - dsp::envCoeff (2.0f, sampleRate);
    float minDb = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        float high[2] = { 0.0f, 0.0f };
        float peak = 0.0f;
        for (int c = 0; c < nc; ++c)
        {
            high[c] = split[(size_t) c].process (ch[c][i]).high;
            peak = std::max (peak, std::abs (high[c]));
        }
        env = peak + (peak > env ? att : rel) * (env - peak);
        const float over = dsp::gainToDb (env) - thr;
        const float redDb = over > 0.0f ? -std::min (rangeDb, over * 0.75f) : 0.0f;
        gain += gk * (dsp::dbToGain (redDb) - gain);
        minDb = std::min (minDb, redDb);
        for (int c = 0; c < nc; ++c)
            ch[c][i] = ch[c][i] - high[c] + gain * high[c];   // low band + reduced high band
    }
    reductionDb.store (minDb, std::memory_order_relaxed);
}

//==============================================================================
HumRemoverEffect::HumRemoverEffect()
{
    addParameter (ParamDescriptor::choice ("mains", "Mains", { "50 Hz (UK, Europe)", "60 Hz (Americas)" }, 0));
    addParameter (ParamDescriptor::number ("harmonics", "Harmonics", 1.0f, (float) maxHarmonics, 4.0f, 1.0f));
    addParameter (ParamDescriptor::number ("width_hz", "Notch width", 0.5f, 20.0f, 3.0f, 0.1f, "Hz"));
    addParameter (ParamDescriptor::toggle ("rumble", "Rumble filter", true));
}

void HumRemoverEffect::clearState() noexcept
{
    for (auto& c : st)
        for (auto& s : c)
            s.reset();
    designedKey = -1.0f;
}

void HumRemoverEffect::design() noexcept
{
    const double f0 = param (mains) >= 0.5f ? 60.0 : 50.0;
    const double bw = param (width);
    for (int k = 0; k < maxHarmonics; ++k)
    {
        const double f = f0 * (k + 1);
        if (f >= sampleRate * 0.45)
        {
            notch[(size_t) k] = dsp::BiquadCoeffs::identity();
            continue;
        }
        const double w = 2.0 * pi * f / sampleRate, q = f / bw;
        const double alpha = std::sin (w) / (2.0 * q), c = std::cos (w);
        notch[(size_t) k] = dsp::BiquadDesign::normalise (1.0, -2.0 * c, 1.0, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
    }
    rumbleHp = dsp::BiquadDesign::highPass (f0 * 1.3, sampleRate);
}

void HumRemoverEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float key = param (mains) * 1000.0f + param (width) + 0.0001f;
    if (key != designedKey)
    {
        design();
        designedKey = key;
    }
    const int h = std::clamp ((int) param (harmonics), 1, maxHarmonics);
    const bool rumble = param (HumRemoverEffect::rumble) >= 0.5f;
    for (int c = 0; c < nc; ++c)
    {
        auto& s = st[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            float x = ch[c][i];
            if (rumble)
                x = s[(size_t) maxHarmonics].process (rumbleHp, s[(size_t) maxHarmonics + 1].process (rumbleHp, x));
            for (int k = 0; k < h; ++k)
                x = s[(size_t) k].process (notch[(size_t) k], x);
            ch[c][i] = x;
        }
    }
}

//==============================================================================
StereoEffect::StereoEffect()
{
    addParameter (ParamDescriptor::number ("width", "Width", 0.0f, 200.0f, 100.0f, 1.0f, "%").withCentre (100.0f));
    addParameter (ParamDescriptor::number ("pan", "Pan", -100.0f, 100.0f, 0.0f, 1.0f).withCentre (0.0f));
    addParameter (ParamDescriptor::number ("haas_ms", "Widen (Haas)", 0.0f, maxHaasMs, 0.0f, 0.1f, "ms"));
}

int StereoEffect::getCreativeDelaySamples() const noexcept
{
    return (int) std::lround (param (haas) * 0.001 * sampleRate);
}

void StereoEffect::prepareEffect (double sr, int)
{
    haasLine.prepare ((int) std::ceil (maxHaasMs * 0.001 * sr) + 4);
}

void StereoEffect::clearState() noexcept
{
    haasLine.clear();
    haasNow = -1.0f;
    panNow = -2.0f;
    widthNow = -1.0f;
}

void StereoEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    if (nc < 2)
        return;
    const float haasTarget = param (haas) * 0.001f * (float) sampleRate;
    const float panTarget = param (pan) * 0.01f, widthTarget = param (width) * 0.01f;
    if (haasNow < 0.0f) haasNow = haasTarget;
    if (panNow < -1.5f) panNow = panTarget;
    if (widthNow < 0.0f) widthNow = widthTarget;
    const float k = 1.0f - dsp::envCoeff (20.0f, sampleRate);
    for (int i = 0; i < n; ++i)
    {
        haasNow += k * (haasTarget - haasNow);
        panNow += k * (panTarget - panNow);
        widthNow += k * (widthTarget - widthNow);
        float l = ch[0][i], r = ch[1][i];
        haasLine.push (r);
        if (haasNow > 0.05f)
            r = haasLine.readFrac (std::max (1.0f, haasNow));
        const float m = 0.5f * (l + r), s = 0.5f * (l - r) * widthNow;
        l = m + s;
        r = m - s;
        const double a = (panNow + 1.0) * 0.25 * pi;   // constant power, unity in the centre
        ch[0][i] = l * (float) (std::cos (a) * 1.41421356);
        ch[1][i] = r * (float) (std::sin (a) * 1.41421356);
    }
}

} // namespace vc
