#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vc::dsp {

/**
    4x oversampling for nonlinear effects ("Anti-alias" on Distortion and
    Bitcrusher, D27). Clipping creates harmonics far above the audible range;
    at the device rate they fold back down as inharmonic "aliasing" grit.
    Running the nonlinearity at 4x the rate and filtering before coming back
    down removes most of it.

    Linear-phase windowed-sinc filters (129 taps at the 4x rate, Blackman
    window, cut-off 0.4535 x the device rate): flat to ~17 kHz at 48 kHz,
    more than 70 dB down in the stop band. Fixed latency: kLatency device
    samples (32 = 0.67 ms at 48 kHz), reported by the effect.

    One instance per channel. prepare() allocates; up()/down() are REAL-TIME SAFE.
*/
class Oversampler4x
{
public:
    static constexpr int kFactor = 4;
    static constexpr int kTaps = 129;
    static constexpr int kLatency = (kTaps - 1) / kFactor;   // 16 up + 16 down (device samples)

    void prepare (int maxBlock)
    {
        static const std::array<float, kTaps> coeffs = design();
        h = &coeffs;
        hi.assign ((size_t) maxBlock * kFactor, 0.0f);
        reset();
    }

    void reset() noexcept
    {
        std::fill (std::begin (upHist), std::end (upHist), 0.0f);
        std::fill (std::begin (downHist), std::end (downHist), 0.0f);
        upPos = downPos = 0;
    }

    /** n device samples in -> 4n samples at the high rate (returned buffer, valid until the next call). */
    float* up (const float* in, int n) noexcept
    {
        constexpr int L = kUpLen;
        const auto& c = *h;
        for (int k = 0; k < n; ++k)
        {
            upPos = (upPos == 0 ? L : upPos) - 1;
            upHist[upPos] = upHist[upPos + L] = in[k];
            const float* x = upHist + upPos;   // x[m] = input k - m
            for (int p = 0; p < kFactor; ++p)
            {
                float acc = 0.0f;
                for (int m = 0, tap = p; tap < kTaps; ++m, tap += kFactor)
                    acc += c[(size_t) tap] * x[m];
                hi[(size_t) (k * kFactor + p)] = acc * (float) kFactor;
            }
        }
        return hi.data();
    }

    /** 4n high-rate samples -> n device samples. */
    void down (const float* high, float* out, int n) noexcept
    {
        constexpr int L = kTaps;
        const auto& c = *h;
        for (int k = 0; k < n; ++k)
        {
            for (int p = 0; p < kFactor; ++p)
            {
                downPos = (downPos == 0 ? L : downPos) - 1;
                downHist[downPos] = downHist[downPos + L] = high[k * kFactor + p];
            }
            const float* x = downHist + downPos;   // newest first
            float acc = 0.0f;
            for (int i = 0; i < kTaps; ++i)
                acc += c[(size_t) i] * x[i];
            out[k] = acc;
        }
    }

private:
    static constexpr int kUpLen = (kTaps + kFactor - 1) / kFactor;   // 33 input samples span the filter

    static std::array<float, kTaps> design()
    {
        std::array<float, kTaps> c {};
        const double fc = 0.4535 / kFactor;   // cycles per high-rate sample
        const double mid = (kTaps - 1) * 0.5;
        double sum = 0.0;
        for (int i = 0; i < kTaps; ++i)
        {
            const double t = i - mid;
            const double sinc = t == 0.0 ? 2.0 * fc : std::sin (2.0 * 3.14159265358979323846 * fc * t) / (3.14159265358979323846 * t);
            const double w = 0.42 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * i / (kTaps - 1))
                             + 0.08 * std::cos (4.0 * 3.14159265358979323846 * i / (kTaps - 1));
            c[(size_t) i] = (float) (sinc * w);
            sum += sinc * w;
        }
        for (auto& v : c)
            v = (float) (v / sum);   // unity DC gain
        return c;
    }

    const std::array<float, kTaps>* h = nullptr;
    std::vector<float> hi;
    float upHist[2 * kUpLen] {};
    float downHist[2 * kTaps] {};
    int upPos = 0, downPos = 0;
};

} // namespace vc::dsp
