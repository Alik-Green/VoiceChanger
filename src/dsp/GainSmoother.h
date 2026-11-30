#pragma once

#include <algorithm>
#include <cmath>

namespace vc::dsp {

/**
    Linear gain ramp with zero latency. When steady at exactly 1.0 it does
    nothing at all (bit-exact). REAL-TIME SAFE.
*/
class GainSmoother
{
public:
    void prepare (double sampleRate, double rampMs = 10.0) noexcept
    {
        rampSamples = std::max (1, (int) std::lround (sampleRate * rampMs / 1000.0));
    }

    void reset (float value) noexcept { current = target = value; remaining = 0; }

    void setTarget (float t) noexcept
    {
        if (t != target)
        {
            target = t;
            remaining = rampSamples;
            step = (target - current) / (float) rampSamples;
        }
    }

    bool isSteady() const noexcept { return remaining == 0; }
    bool isUnity() const noexcept { return remaining == 0 && current == 1.0f; }
    bool isZero() const noexcept { return remaining == 0 && current == 0.0f; }
    float getCurrent() const noexcept { return current; }
    float getTarget() const noexcept { return target; }

    /** Multiplies `numChannels` channels in place. Channels share one ramp. */
    void apply (float* const* ch, int numChannels, int n) noexcept
    {
        if (isUnity())
            return;
        if (remaining == 0)
        {
            for (int c = 0; c < numChannels; ++c)
                for (int i = 0; i < n; ++i)
                    ch[c][i] *= current;
            return;
        }
        const int rampN = std::min (n, remaining);
        for (int c = 0; c < numChannels; ++c)
        {
            float g = current;
            for (int i = 0; i < rampN; ++i)
            {
                g += step;
                ch[c][i] *= g;
            }
            for (int i = rampN; i < n; ++i)
                ch[c][i] *= target;
        }
        advance (n);
    }

    /** dst += src * gain (shared ramp across channels). */
    void addScaled (float* const* dst, const float* const* src, int numChannels, int n) noexcept
    {
        const int rampN = std::min (n, remaining);
        for (int c = 0; c < numChannels; ++c)
        {
            float g = current;
            for (int i = 0; i < rampN; ++i)
            {
                g += step;
                dst[c][i] += src[c][i] * g;
            }
            const float t = remaining > 0 ? target : current;
            if (t == 1.0f)
                for (int i = rampN; i < n; ++i)
                    dst[c][i] += src[c][i];
            else
                for (int i = rampN; i < n; ++i)
                    dst[c][i] += src[c][i] * t;
        }
        advance (n);
    }

    /** Advances the ramp without touching audio. */
    void advance (int n) noexcept
    {
        if (remaining == 0)
            return;
        if (n >= remaining)
        {
            current = target;
            remaining = 0;
        }
        else
        {
            current += step * (float) n;
            remaining -= n;
        }
    }

private:
    float current = 1.0f, target = 1.0f, step = 0.0f;
    int remaining = 0;
    int rampSamples = 480;
};

inline float dbToGain (float db) noexcept { return db <= -100.0f ? 0.0f : std::pow (10.0f, db / 20.0f); }

} // namespace vc::dsp
