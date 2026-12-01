#pragma once

#include <algorithm>
#include <cmath>

namespace vc::dsp {

/**
    Topology-preserving-transform state variable filter (Zavalishin / Cytomic).
    Stable under fast cutoff modulation (auto-wah, envelope filters), so the
    coefficients may change every sample. Low-, band- and high-pass outputs
    from one update. REAL-TIME SAFE.
*/
struct Svf
{
    float ic1 = 0.0f, ic2 = 0.0f;
    float g = 0.0f, k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;

    /** q: 0.5 (soft) .. 20 (very resonant). */
    void set (double hz, double q, double sr) noexcept
    {
        hz = std::clamp (hz, 10.0, sr * 0.49);
        g = (float) std::tan (3.14159265358979323846 * hz / sr);
        k = (float) (1.0 / std::max (0.05, q));
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    struct Out { float low, band, high; };

    Out process (float x) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        if (std::abs (ic1) < 1.0e-20f) ic1 = 0.0f;
        if (std::abs (ic2) < 1.0e-20f) ic2 = 0.0f;
        return { v2, v1, x - k * v1 - v2 };
    }

    void clear() noexcept { ic1 = ic2 = 0.0f; }
};

/** First-order all-pass section (phasers, Hilbert pairs). REAL-TIME SAFE. */
struct Allpass1
{
    float a = 0.0f, x1 = 0.0f, y1 = 0.0f;
    float process (float x) noexcept
    {
        const float y = a * (x - y1) + x1;
        x1 = x;
        y1 = std::abs (y) < 1.0e-20f ? 0.0f : y;
        return y1;
    }
    void clear() noexcept { x1 = y1 = 0.0f; }
};

/**
    90-degree phase-difference network (two chains of 4 second-order
    all-passes in z^-2 form, Olli Niemitalo's coefficients): out.re and out.im
    are the analytic signal of the input over ~20 Hz .. 0.47 fs, used for
    frequency shifting and single-sideband tricks. Zero latency (a fixed
    phase response, no lookahead). REAL-TIME SAFE.
*/
struct Hilbert
{
    struct Stage
    {
        float c = 0.0f, x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
        float process (float x) noexcept
        {
            const float y = c * (x + y2) - x2;
            x2 = x1; x1 = x;
            y2 = y1; y1 = std::abs (y) < 1.0e-20f ? 0.0f : y;
            return y1;
        }
        void clear() noexcept { x1 = x2 = y1 = y2 = 0.0f; }
    };

    Stage a[4], b[4];
    float delayed = 0.0f;

    Hilbert()
    {
        const float ca[4] = { 0.6923878f, 0.9360654322959f, 0.9882295226860f, 0.9987488452737f };
        const float cb[4] = { 0.4021921162426f, 0.8561710882420f, 0.9722909545651f, 0.9952884791278f };
        for (int i = 0; i < 4; ++i)
        {
            a[i].c = ca[i] * ca[i];
            b[i].c = cb[i] * cb[i];
        }
    }

    struct Out { float re, im; };

    Out process (float x) noexcept
    {
        float re = x, im = x;
        for (auto& s : a) re = s.process (re);
        for (auto& s : b) im = s.process (im);
        // Chain b is one sample behind chain a in the reference design.
        const float out = delayed;
        delayed = re;
        return { out, im };
    }

    void clear() noexcept
    {
        for (auto& s : a) s.clear();
        for (auto& s : b) s.clear();
        delayed = 0.0f;
    }
};

/** Cheap, decent white noise (xorshift32), deterministic per seed. REAL-TIME SAFE. */
struct NoiseSource
{
    unsigned state = 0x12345678u;
    float next() noexcept
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (float) (int) state * (1.0f / 2147483648.0f);
    }
};

} // namespace vc::dsp
