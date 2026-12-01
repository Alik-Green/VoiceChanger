#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "GainSmoother.h"   // dbToGain

namespace vc::dsp {

/**
    Circular delay line with integer and linearly interpolated reads.
    prepare() allocates (message thread); everything else is REAL-TIME SAFE.
*/
class DelayLine
{
public:
    void prepare (int maxDelaySamples)
    {
        size = 1;
        while (size < maxDelaySamples + 4)
            size <<= 1;
        mask = size - 1;
        buffer.assign ((size_t) size, 0.0f);
        pos = 0;
        filled = 0;
    }
    void clear() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); pos = 0; filled = 0; }
    /** O(1) clear for long lines: samples pushed before it read as silence. */
    void clearFast() noexcept { pos = 0; filled = 0; }
    int maxDelay() const noexcept { return size - 4; }

    void push (float x) noexcept
    {
        buffer[(size_t) pos] = x;
        pos = (pos + 1) & mask;
        if (filled < size)
            ++filled;
    }
    /** Sample written `d` pushes ago (d >= 1 = before the latest push). */
    float read (int d) const noexcept { return d <= filled ? buffer[(size_t) ((pos - d) & mask)] : 0.0f; }
    float readFrac (float d) const noexcept
    {
        d = std::clamp (d, 1.0f, (float) maxDelay());
        const int i = (int) d;
        const float f = d - (float) i;
        const float a = read (i), b = read (i + 1);
        return a + f * (b - a);
    }

private:
    std::vector<float> buffer;
    int size = 0, mask = 0, pos = 0;
    int filled = 0;   // pushes since the last clear (<= size)
};

/** One-pole low-pass (tone controls, damping). REAL-TIME SAFE. */
struct OnePoleLP
{
    float a = 1.0f, z = 0.0f;
    void setCutoff (double hz, double sr) noexcept { a = (float) (1.0 - std::exp (-2.0 * 3.14159265358979 * std::min (hz, sr * 0.49) / sr)); }
    float process (float x) noexcept { z += a * (x - z); return z; }
    void clear() noexcept { z = 0.0f; }
};

/** DC blocker (after asymmetric shaping). REAL-TIME SAFE. */
struct DcBlocker
{
    float x1 = 0.0f, y1 = 0.0f, r = 0.995f;
    float process (float x) noexcept { const float y = x - x1 + r * y1; x1 = x; y1 = y; return y; }
    void clear() noexcept { x1 = y1 = 0.0f; }
};


inline float gainToDb (float g) noexcept { return 20.0f * std::log10 (std::max (g, 1.0e-9f)); }
/** Coefficient for a one-pole envelope with time constant `ms`. */
inline float envCoeff (float ms, double sr) noexcept
{
    return ms <= 0.0f ? 0.0f : (float) std::exp (-1.0 / (std::max (1.0e-3, (double) ms) * 0.001 * sr));
}

} // namespace vc::dsp
