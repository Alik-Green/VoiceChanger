#pragma once

#include <algorithm>
#include <cmath>
#include <complex>

namespace vc::dsp {

/** Normalised biquad coefficients (a0 == 1). */
struct BiquadCoeffs
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    static BiquadCoeffs identity() noexcept { return {}; }

    /** |H(f)| in dB at frequency f. Message-thread helper (UI curves, tests). */
    double magnitudeDb (double f, double sampleRate) const noexcept
    {
        const double w = 2.0 * 3.14159265358979323846 * f / sampleRate;
        const std::complex<double> z1 = std::polar (1.0, -w), z2 = std::polar (1.0, -2.0 * w);
        const auto h = (b0 + b1 * z1 + b2 * z2) / (1.0 + a1 * z1 + a2 * z2);
        return 20.0 * std::log10 (std::max (1e-12, std::abs (h)));
    }
};

/**
    RBJ "Audio EQ Cookbook" designs. All are minimum-phase IIR filters with zero
    latency (no pure delay). REAL-TIME SAFE (math only, no allocation).
*/
struct BiquadDesign
{
    static constexpr double pi = 3.14159265358979323846;

    static BiquadCoeffs normalise (double b0, double b1, double b2, double a0, double a1, double a2) noexcept
    {
        const double inv = 1.0 / a0;
        return { b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv };
    }

    static double clampFreq (double f, double sr) noexcept { return std::min (std::max (f, 5.0), sr * 0.45); }

    static BiquadCoeffs peak (double f, double gainDb, double q, double sr) noexcept
    {
        const double w = 2.0 * pi * clampFreq (f, sr) / sr, A = std::pow (10.0, gainDb / 40.0);
        const double alpha = std::sin (w) / (2.0 * std::max (q, 0.05)), c = std::cos (w);
        return normalise (1 + alpha * A, -2 * c, 1 - alpha * A, 1 + alpha / A, -2 * c, 1 - alpha / A);
    }

    static BiquadCoeffs lowShelf (double f, double gainDb, double sr) noexcept
    {
        const double w = 2.0 * pi * clampFreq (f, sr) / sr, A = std::pow (10.0, gainDb / 40.0);
        const double c = std::cos (w), alpha = std::sin (w) / 2.0 * std::sqrt (2.0), s = 2.0 * std::sqrt (A) * alpha;
        return normalise (A * ((A + 1) - (A - 1) * c + s), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - s),
                          (A + 1) + (A - 1) * c + s, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - s);
    }

    static BiquadCoeffs highShelf (double f, double gainDb, double sr) noexcept
    {
        const double w = 2.0 * pi * clampFreq (f, sr) / sr, A = std::pow (10.0, gainDb / 40.0);
        const double c = std::cos (w), alpha = std::sin (w) / 2.0 * std::sqrt (2.0), s = 2.0 * std::sqrt (A) * alpha;
        return normalise (A * ((A + 1) + (A - 1) * c + s), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - s),
                          (A + 1) - (A - 1) * c + s, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - s);
    }

    /** 12 dB/oct Butterworth low-pass (Q = 1/sqrt 2). */
    static BiquadCoeffs lowPass (double f, double sr) noexcept
    {
        const double w = 2.0 * pi * clampFreq (f, sr) / sr, c = std::cos (w);
        const double alpha = std::sin (w) / (2.0 * 0.70710678118654752);
        return normalise ((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + alpha, -2 * c, 1 - alpha);
    }

    /** 12 dB/oct Butterworth high-pass (Q = 1/sqrt 2). */
    static BiquadCoeffs highPass (double f, double sr) noexcept
    {
        const double w = 2.0 * pi * clampFreq (f, sr) / sr, c = std::cos (w);
        const double alpha = std::sin (w) / (2.0 * 0.70710678118654752);
        return normalise ((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + alpha, -2 * c, 1 - alpha);
    }
};

/** Transposed direct form II biquad, double state. REAL-TIME SAFE. */
struct BiquadState
{
    double z1 = 0, z2 = 0;

    void reset() noexcept { z1 = z2 = 0; }

    float process (const BiquadCoeffs& k, float xf) noexcept
    {
        const double x = xf;
        const double y = k.b0 * x + z1;
        z1 = k.b1 * x - k.a1 * y + z2;
        z2 = k.b2 * x - k.a2 * y;
        return (float) y;
    }
};

} // namespace vc::dsp
