#include "Effects.h"

#include <algorithm>
#include <cmath>

namespace vc {

namespace {
constexpr double twoPi = 6.283185307179586;

/** Smooth saturator for feedback loops: |out| < 3, ~linear for small x. REAL-TIME SAFE. */
inline float softClip (float x) noexcept
{
    x = std::clamp (x, -3.0f, 3.0f);
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}
inline float pct (float v) noexcept { return v * 0.01f; }
/** Equal-loudness-ish dry/wet: both 1 at 50 %. */
inline float dryFor (float mix) noexcept { return std::min (1.0f, 2.0f * (1.0f - mix)); }
inline float wetFor (float mix) noexcept { return std::min (1.0f, 2.0f * mix); }
inline float flushDenormal (float x) noexcept { return std::abs (x) < 1.0e-15f ? 0.0f : x; }
} // namespace

//==============================================================================
GainEffect::GainEffect()
{
    addParameter (ParamDescriptor::number ("gain_db", "Gain", minGainDb, maxGainDb, 0.0f, 0.1f, "dB").withCentre (0.0f));
}

void GainEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float target = dsp::dbToGain (param (0));
    if (current < 0.0f)
        current = target;
    const float k = 1.0f - dsp::envCoeff (5.0f, sampleRate);
    for (int i = 0; i < n; ++i)
    {
        current += k * (target - current);
        for (int c = 0; c < nc; ++c)
            ch[c][i] *= current;
    }
}

//==============================================================================
GateEffect::GateEffect()
{
    addParameter (ParamDescriptor::number ("threshold_db", "Threshold", -80.0f, 0.0f, -50.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("attack_ms", "Attack", 0.1f, 50.0f, 1.0f, 0.1f, "ms"));
    addParameter (ParamDescriptor::number ("hold_ms", "Hold", 0.0f, 500.0f, 50.0f, 1.0f, "ms"));
    addParameter (ParamDescriptor::number ("release_ms", "Release", 5.0f, 2000.0f, 150.0f, 1.0f, "ms"));
    addParameter (ParamDescriptor::number ("range_db", "Range", -80.0f, 0.0f, -60.0f, 0.5f, "dB"));
}

void GateEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float thr = dsp::dbToGain (param (threshold));
    const float floorGain = dsp::dbToGain (param (range));
    const float aC = dsp::envCoeff (param (attack), sampleRate);
    const float rC = dsp::envCoeff (param (release), sampleRate);
    const float envRelease = dsp::envCoeff (10.0f, sampleRate);
    const int holdSamples = (int) (param (hold) * 0.001 * sampleRate);
    const float closeAt = thr * 0.5f;   // 6 dB hysteresis: a level hovering at the threshold doesn't chatter
    for (int i = 0; i < n; ++i)
    {
        float peak = 0.0f;
        for (int c = 0; c < nc; ++c)
            peak = std::max (peak, std::abs (ch[c][i]));
        env = peak > env ? peak : env * envRelease;
        const bool above = env >= (open ? closeAt : thr);
        if (above)
        {
            open = true;
            holdLeft = holdSamples;
        }
        else if (holdLeft > 0)
        {
            --holdLeft;
        }
        else
        {
            open = false;
        }
        const float target = (above || holdLeft > 0) ? 1.0f : floorGain;
        const float coeff = target > gain ? aC : rC;
        gain = target + coeff * (gain - target);
        for (int c = 0; c < nc; ++c)
            ch[c][i] *= gain;
    }
}

//==============================================================================
CompressorEffect::CompressorEffect()
{
    addParameter (ParamDescriptor::number ("threshold_db", "Threshold", -60.0f, 0.0f, -18.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("ratio", "Ratio", 1.0f, 20.0f, 4.0f, 0.1f, ":1"));
    addParameter (ParamDescriptor::number ("attack_ms", "Attack", 0.1f, 100.0f, 5.0f, 0.1f, "ms"));
    addParameter (ParamDescriptor::number ("release_ms", "Release", 10.0f, 1000.0f, 120.0f, 1.0f, "ms"));
    addParameter (ParamDescriptor::number ("knee_db", "Knee", 0.0f, 24.0f, 6.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("makeup_db", "Makeup", 0.0f, 36.0f, 0.0f, 0.1f, "dB"));
}

float CompressorEffect::gainChangeDb (float in, float thr, float ratio, float knee) noexcept
{
    const float over = in - thr;
    const float slope = 1.0f / std::max (1.0f, ratio) - 1.0f;
    if (knee > 0.0f && std::abs (over) <= knee * 0.5f)
    {
        const float x = over + knee * 0.5f;
        return slope * x * x / (2.0f * knee);
    }
    return over > 0.0f ? slope * over : 0.0f;
}

void CompressorEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float thr = param (threshold), r = param (ratio), knee = param (CompressorEffect::knee);
    const float aC = dsp::envCoeff (param (attack), sampleRate);
    const float rC = dsp::envCoeff (param (release), sampleRate);
    const float makeupDb = param (makeup);
    for (int i = 0; i < n; ++i)
    {
        float peak = 0.0f;
        for (int c = 0; c < nc; ++c)
            peak = std::max (peak, std::abs (ch[c][i]));
        const float want = gainChangeDb (dsp::gainToDb (peak), thr, r, knee);
        const float coeff = want < reductionDb ? aC : rC;
        reductionDb = want + coeff * (reductionDb - want);
        const float g = dsp::dbToGain (reductionDb + makeupDb);
        for (int c = 0; c < nc; ++c)
            ch[c][i] *= g;
    }
}

//==============================================================================
DelayEffect::DelayEffect()
{
    addParameter (ParamDescriptor::number ("time_ms", "Time", 1.0f, maxTimeMs, 250.0f, 1.0f, "ms").withCentre (500.0f));
    // Default 0: ONE echo (D22). Repeats feed the echo back into the line;
    // each repeat is that much quieter (35 % = about 4 audible repeats).
    addParameter (ParamDescriptor::number ("feedback", "Repeats", 0.0f, 95.0f, 0.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("tone_hz", "Tone", 500.0f, 20000.0f, 6000.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::toggle ("ping_pong", "Ping-pong", false));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 35.0f, 1.0f, "%"));
}

int DelayEffect::getCreativeDelaySamples() const noexcept
{
    return (int) std::lround (param (time) * 0.001 * sampleRate);
}

void DelayEffect::prepareEffect (double sr, int)
{
    for (auto& l : lines)
        l.prepare ((int) std::ceil (maxTimeMs * 0.001 * sr) + 2);
}

void DelayEffect::clearState() noexcept
{
    for (auto& l : lines) l.clearFast();   // O(1): a 10 s line is MBs, too much to zero on the audio thread
    for (auto& t : tones) t.clear();
    smoothedDelay = -1.0f;
}

float DelayEffect::dryLevel() const noexcept { return dryFor (pct (param (mix))); }

void DelayEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float target = std::max (1.0f, param (time) * 0.001f * (float) sampleRate);
    if (smoothedDelay < 0.0f)
        smoothedDelay = target;
    const float glide = 1.0f - dsp::envCoeff (60.0f, sampleRate);
    const float fb = std::min (0.95f, pct (param (feedback)));
    const float wet = wetFor (pct (param (mix)));
    const bool pp = param (pingPong) >= 0.5f && nc == 2;
    for (auto& t : tones)
        t.setCutoff (param (tone), sampleRate);

    for (int i = 0; i < n; ++i)
    {
        smoothedDelay += glide * (target - smoothedDelay);
        float y[2] = { 0.0f, 0.0f };
        for (int c = 0; c < nc; ++c)
            y[c] = lines[(size_t) c].readFrac (smoothedDelay);
        if (pp)
        {
            const float mono = 0.5f * (ch[0][i] + ch[1][i]);
            lines[0].push (flushDenormal (mono + softClip (fb * tones[0].process (y[1]))));
            lines[1].push (flushDenormal (softClip (fb * tones[1].process (y[0]))));
        }
        else
        {
            for (int c = 0; c < nc; ++c)
                lines[(size_t) c].push (flushDenormal (ch[c][i] + softClip (fb * tones[(size_t) c].process (y[c]))));
        }
        for (int c = 0; c < nc; ++c)
            ch[c][i] = y[c] * wet;
    }
}

//==============================================================================
namespace {
constexpr int combTuning[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
constexpr int allpassTuning[4] = { 556, 441, 341, 225 };
constexpr int stereoSpread = 23;
} // namespace

ReverbEffect::ReverbEffect()
{
    addParameter (ParamDescriptor::number ("size", "Size", 0.0f, 100.0f, 55.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("damping", "Damping", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("predelay_ms", "Pre-delay", 0.0f, maxPredelayMs, 10.0f, 1.0f, "ms").withCentre (100.0f));
    addParameter (ParamDescriptor::number ("width", "Width", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 25.0f, 1.0f, "%"));
}

void ReverbEffect::prepareEffect (double sr, int)
{
    const double scale = sr / 44100.0;
    for (int c = 0; c < 2; ++c)
    {
        for (int k = 0; k < 8; ++k)
            combs[(size_t) c][(size_t) k].buf.assign ((size_t) std::max (1, (int) ((combTuning[k] + c * stereoSpread) * scale)), 0.0f);
        for (int k = 0; k < 4; ++k)
            allpasses[(size_t) c][(size_t) k].buf.assign ((size_t) std::max (1, (int) ((allpassTuning[k] + c * stereoSpread) * scale)), 0.0f);
        pre[(size_t) c].prepare ((int) std::ceil (maxPredelayMs * 0.001 * sr) + 2);
    }
}

void ReverbEffect::clearState() noexcept
{
    for (auto& side : combs)
        for (auto& cb : side) { std::fill (cb.buf.begin(), cb.buf.end(), 0.0f); cb.pos = 0; cb.store = 0.0f; }
    for (auto& side : allpasses)
        for (auto& ap : side) { std::fill (ap.buf.begin(), ap.buf.end(), 0.0f); ap.pos = 0; }
    for (auto& p : pre) p.clear();
}

float ReverbEffect::dryLevel() const noexcept { return dryFor (pct (param (mix))); }

void ReverbEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float feedback = 0.7f + 0.25f * pct (param (size));   // <= 0.95: long but bounded
    const float damp = 0.4f * pct (param (damping));
    const float wet = 3.0f * wetFor (pct (param (mix)));
    const float width = pct (param (ReverbEffect::width));
    const float wet1 = wet * (width * 0.5f + 0.5f), wet2 = wet * ((1.0f - width) * 0.5f);
    const int preSamples = std::max (1, (int) (param (predelay) * 0.001 * sampleRate));
    for (int i = 0; i < n; ++i)
    {
        const float inL = ch[0][i], inR = nc > 1 ? ch[1][i] : inL;
        pre[0].push (0.5f * (inL + inR));
        const float input = pre[0].read (preSamples) * 0.015f;
        float out[2] = { 0.0f, 0.0f };
        for (int c = 0; c < 2; ++c)
        {
            float acc = 0.0f;
            for (auto& cb : combs[(size_t) c])
            {
                const float y = cb.buf[(size_t) cb.pos];
                cb.store = flushDenormal (y * (1.0f - damp) + cb.store * damp);
                cb.buf[(size_t) cb.pos] = input + cb.store * feedback;
                if (++cb.pos >= (int) cb.buf.size()) cb.pos = 0;
                acc += y;
            }
            for (auto& ap : allpasses[(size_t) c])
            {
                const float b = ap.buf[(size_t) ap.pos];
                ap.buf[(size_t) ap.pos] = flushDenormal (acc + b * 0.5f);
                if (++ap.pos >= (int) ap.buf.size()) ap.pos = 0;
                acc = b - acc;
            }
            out[c] = acc;
        }
        ch[0][i] = out[0] * wet1 + out[1] * wet2;
        if (nc > 1)
            ch[1][i] = out[1] * wet1 + out[0] * wet2;
    }
}

//==============================================================================
ChorusEffect::ChorusEffect()
{
    addParameter (ParamDescriptor::choice ("mode", "Mode", { "Chorus", "Flanger" }, 0));
    addParameter (ParamDescriptor::number ("rate_hz", "Rate", 0.05f, 10.0f, 0.8f, 0.01f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("depth", "Depth", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("feedback", "Feedback", -90.0f, 90.0f, 0.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
}

int ChorusEffect::getCreativeDelaySamples() const noexcept
{
    return (int) std::lround ((param (mode) >= 0.5f ? 0.001 : 0.012) * sampleRate);
}

void ChorusEffect::prepareEffect (double sr, int)
{
    for (auto& l : lines)
        l.prepare ((int) std::ceil (0.03 * sr) + 4);
}

void ChorusEffect::clearState() noexcept
{
    for (auto& l : lines) l.clear();
    fb = {};
    phase = 0.0;
    baseNow = depthNow = -1.0;
}

void ChorusEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const bool flanger = param (mode) >= 0.5f;
    const double baseTarget = (flanger ? 0.001 : 0.012) * sampleRate;
    const double depthTarget = pct (param (ChorusEffect::depth)) * (flanger ? 0.004 : 0.008) * sampleRate;
    if (baseNow < 0.0)
    {
        baseNow = baseTarget;
        depthNow = depthTarget;
    }
    const double glide = 1.0 - std::exp (-1.0 / (0.02 * sampleRate));
    const float feedback = std::clamp (pct (param (ChorusEffect::feedback)), -0.9f, 0.9f);
    const float mix = pct (param (ChorusEffect::mix));
    const double inc = twoPi * param (rate) / sampleRate;
    for (int i = 0; i < n; ++i)
    {
        baseNow += glide * (baseTarget - baseNow);
        depthNow += glide * (depthTarget - depthNow);
        for (int c = 0; c < nc; ++c)
        {
            const double lfo = 0.5 + 0.5 * std::sin (phase + (c == 1 ? twoPi * 0.25 : 0.0));
            const float y = lines[(size_t) c].readFrac ((float) (baseNow + depthNow * lfo));
            lines[(size_t) c].push (flushDenormal (ch[c][i] + softClip (feedback * y)));
            ch[c][i] = ch[c][i] * (1.0f - mix) + y * mix;
        }
        phase += inc;
        if (phase > twoPi)
            phase -= twoPi;
    }
}

//==============================================================================
DistortionEffect::DistortionEffect()
{
    addParameter (ParamDescriptor::choice ("type", "Type", { "Soft", "Hard", "Fuzz" }, 0));
    addParameter (ParamDescriptor::number ("drive_db", "Drive", 0.0f, 40.0f, 12.0f, 0.5f, "dB"));
    addParameter (ParamDescriptor::number ("tone_hz", "Tone", 500.0f, 12000.0f, 5000.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("output_db", "Output", -36.0f, 12.0f, -6.0f, 0.1f, "dB"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::toggle ("antialias", "Anti-alias (adds 0.7 ms)", false));
}

void DistortionEffect::prepareEffect (double, int maxBlockSize)
{
    for (auto& o : os) o.prepare (maxBlockSize);
    for (auto& d : dryDelay) d.prepare (dsp::Oversampler4x::kLatency + 4);
    wet.assign ((size_t) maxBlockSize, 0.0f);
}

void DistortionEffect::clearState() noexcept
{
    for (auto& t : tones) t.clear();
    for (auto& d : dc) d.clear();
    for (auto& o : os) o.reset();
    for (auto& d : dryDelay) d.clear();
}

namespace {
inline float shapeSample (int type, float d, dsp::DcBlocker& dc) noexcept
{
    if (type == 1)
        return std::clamp (d, -1.0f, 1.0f);
    if (type == 2)
        return dc.process (d > 0.0f ? 1.0f - std::exp (-d) : -0.6f * (1.0f - std::exp (d / 0.6f)));
    return std::tanh (d);
}
} // namespace

void DistortionEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const int t = (int) std::lround (param (type));
    const float drive = dsp::dbToGain (param (DistortionEffect::drive));
    const float outGain = dsp::dbToGain (param (output));
    const float mix = pct (param (DistortionEffect::mix));
    const bool aa = param (antiAlias) >= 0.5f && (int) wet.size() >= n;
    if (aa != wasOversampling)
    {
        clearState();   // different rate inside: start the filters clean
        wasOversampling = aa;
    }
    for (auto& tn : tones)
        tn.setCutoff (param (tone), sampleRate * (aa ? dsp::Oversampler4x::kFactor : 1));
    for (int c = 0; c < nc; ++c)
    {
        auto& tn = tones[(size_t) c];
        auto& blocker = dc[(size_t) c];
        if (! aa)
        {
            for (int i = 0; i < n; ++i)
            {
                const float x = ch[c][i];
                const float y = tn.process (shapeSample (t, std::clamp (x * drive, -50.0f, 50.0f), blocker)) * outGain;
                ch[c][i] = x * (1.0f - mix) + y * mix;
            }
            continue;
        }
        float* high = os[(size_t) c].up (ch[c], n);
        for (int i = 0; i < n * dsp::Oversampler4x::kFactor; ++i)
            high[i] = tn.process (shapeSample (t, std::clamp (high[i] * drive, -50.0f, 50.0f), blocker)) * outGain;
        os[(size_t) c].down (high, wet.data(), n);
        auto& dl = dryDelay[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            dl.push (ch[c][i]);
            ch[c][i] = dl.read (dsp::Oversampler4x::kLatency) * (1.0f - mix) + wet[(size_t) i] * mix;
        }
    }
}

//==============================================================================
BitcrusherEffect::BitcrusherEffect()
{
    addParameter (ParamDescriptor::number ("bits", "Bits", 1.0f, 16.0f, 8.0f, 1.0f, "bit"));
    addParameter (ParamDescriptor::number ("downsample", "Downsample", 1.0f, 64.0f, 4.0f, 1.0f, "x").withCentre (8.0f));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::toggle ("antialias", "Anti-alias (adds 0.7 ms)", false));
}

void BitcrusherEffect::prepareEffect (double, int maxBlockSize)
{
    for (auto& o : os) o.prepare (maxBlockSize);
    for (auto& d : dryDelay) d.prepare (dsp::Oversampler4x::kLatency + 4);
    wet.assign ((size_t) maxBlockSize, 0.0f);
}

void BitcrusherEffect::clearState() noexcept
{
    held = {};
    phase = 1.0;
    for (auto& o : os) o.reset();
    for (auto& d : dryDelay) d.clear();
}

void BitcrusherEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float levels = std::pow (2.0f, std::round (param (bits)) - 1.0f);
    // "Downsample 4x" means 48 kHz / 4 = 12 kHz at ANY device rate, so the
    // sound doesn't change when Auto picks 96 kHz (a sample counter would halve
    // the effect). Phase accumulator, so non-integer ratios (44.1 kHz) work.
    const double factor = std::max (1.0, (double) std::lround (param (downsample)));
    const bool aa = param (antiAlias) >= 0.5f && (int) wet.size() >= n;
    if (aa != wasOversampling)
    {
        clearState();
        wasOversampling = aa;
    }
    const int over = aa ? dsp::Oversampler4x::kFactor : 1;
    const double step = std::min (1.0, (48000.0 / factor) / (sampleRate * over));
    const float mix = pct (param (BitcrusherEffect::mix));
    if (! aa)
    {
        for (int i = 0; i < n; ++i)
        {
            const bool take = phase >= 1.0;
            if (take)
                phase -= 1.0;
            phase += step;
            for (int c = 0; c < nc; ++c)
            {
                if (take)
                    held[(size_t) c] = std::round (std::clamp (ch[c][i], -1.0f, 1.0f) * levels) / levels;
                ch[c][i] = ch[c][i] * (1.0f - mix) + held[(size_t) c] * mix;
            }
        }
        return;
    }
    // Oversampled: the same sample-and-hold clock, run at 4x, so the steps
    // land between device samples and the images above Nyquist are filtered.
    float* high[2] = { nullptr, nullptr };
    for (int c = 0; c < nc; ++c)
        high[c] = os[(size_t) c].up (ch[c], n);
    for (int i = 0; i < n * over; ++i)
    {
        const bool take = phase >= 1.0;
        if (take)
            phase -= 1.0;
        phase += step;
        for (int c = 0; c < nc; ++c)
        {
            if (take)
                held[(size_t) c] = std::round (std::clamp (high[c][i], -1.0f, 1.0f) * levels) / levels;
            high[c][i] = held[(size_t) c];
        }
    }
    for (int c = 0; c < nc; ++c)
    {
        os[(size_t) c].down (high[c], wet.data(), n);
        auto& dl = dryDelay[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            dl.push (ch[c][i]);
            ch[c][i] = dl.read (dsp::Oversampler4x::kLatency) * (1.0f - mix) + wet[(size_t) i] * mix;
        }
    }
}

//==============================================================================
RobotEffect::RobotEffect()
{
    addParameter (ParamDescriptor::number ("pitch_hz", "Pitch", 40.0f, 800.0f, 120.0f, 1.0f, "Hz").withLog());
    addParameter (ParamDescriptor::number ("resonance", "Resonance", 0.0f, 95.0f, 80.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("ring", "Ring mod", 0.0f, 100.0f, 40.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
}

void RobotEffect::prepareEffect (double sr, int)
{
    for (auto& l : lines)
        l.prepare ((int) std::ceil (sr / 40.0) + 4);
}

void RobotEffect::clearState() noexcept
{
    for (auto& l : lines) l.clear();
    phase = 0.0;
    periodNow = -1.0f;
}

void RobotEffect::processEffect (float* const* ch, int nc, int n) noexcept
{
    const float f = param (pitch);
    const float period = (float) (sampleRate / f);
    if (periodNow < 0.0f)
        periodNow = period;
    const float glide = (float) (1.0 - std::exp (-1.0 / (0.02 * sampleRate)));
    const float fb = std::min (0.95f, pct (param (resonance)));
    const float ring = pct (param (RobotEffect::ring));
    const float mix = pct (param (RobotEffect::mix));
    const float norm = 1.0f - fb;
    const double inc = twoPi * f / sampleRate;
    for (int i = 0; i < n; ++i)
    {
        const float carrier = (float) std::sin (phase);
        periodNow += glide * (period - periodNow);
        phase += inc;
        if (phase > twoPi)
            phase -= twoPi;
        for (int c = 0; c < nc; ++c)
        {
            const float x = ch[c][i];
            const float y = flushDenormal (x + fb * lines[(size_t) c].readFrac (periodNow));
            lines[(size_t) c].push (y);
            const float comb = y * norm;
            const float wet = comb * (1.0f - ring) + comb * carrier * 1.4f * ring;
            ch[c][i] = x * (1.0f - mix) + wet * mix;
        }
    }
}

} // namespace vc
