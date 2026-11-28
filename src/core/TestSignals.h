#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vc::testsignals {

/** Deterministic test signal: log sweep 40 Hz..18 kHz + low-level noise
    + unit impulses every `impulseSpacing` samples (starting at `firstImpulse`). */
inline std::vector<float> makeProgramSignal (int numSamples, double sampleRate,
                                             int firstImpulse = 1000, int impulseSpacing = 0)
{
    std::vector<float> out ((size_t) numSamples);
    const double f0 = 40.0, f1 = std::min (18000.0, sampleRate * 0.45);
    const double duration = numSamples / sampleRate;
    const double k = std::log (f1 / f0) / duration;
    std::uint32_t lcg = 0x12345678u;
    constexpr double twoPi = 6.283185307179586;

    for (int i = 0; i < numSamples; ++i)
    {
        const double t = i / sampleRate;
        const double phase = twoPi * f0 * (std::exp (k * t) - 1.0) / k;
        lcg = lcg * 1664525u + 1013904223u;
        const double noise = ((double) (lcg >> 8) / 16777216.0 - 0.5) * 0.02;
        out[(size_t) i] = (float) (0.5 * std::sin (phase) + noise);
    }

    if (impulseSpacing > 0)
        for (int i = firstImpulse; i < numSamples; i += impulseSpacing)
            out[(size_t) i] = 1.0f;

    return out;
}

/** Index of the largest |x|. */
inline int argMaxAbs (const std::vector<float>& x)
{
    int best = 0;
    float bestVal = -1.0f;
    for (size_t i = 0; i < x.size(); ++i)
        if (std::abs (x[i]) > bestVal)
        {
            bestVal = std::abs (x[i]);
            best = (int) i;
        }
    return best;
}

/** Lag (0..maxLag) maximising the cross-correlation of y against x.
    y[n] ~= x[n - lag]. Direct O(N * maxLag); fine for short test signals. */
inline int bestLagByCrossCorrelation (const std::vector<float>& x, const std::vector<float>& y, int maxLag)
{
    int bestLag = 0;
    double bestScore = -1e300;
    const int n = (int) std::min (x.size(), y.size());

    for (int lag = 0; lag <= maxLag; ++lag)
    {
        double acc = 0.0;
        for (int i = lag; i < n; ++i)
            acc += (double) x[(size_t) (i - lag)] * (double) y[(size_t) i];
        if (acc > bestScore)
        {
            bestScore = acc;
            bestLag = lag;
        }
    }
    return bestLag;
}

} // namespace vc::testsignals
