#pragma once

#include "Fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vc::dsp {

/**
    MFCC features at 16 kHz: 25 ms frames every 10 ms, 512-point FFT,
    26 mel bands (100-7600 Hz), 12 cepstral coefficients (c1..c12, so the
    result doesn't depend on loudness) plus the frame's log energy.

    Used by Sound Match (template matching of a recorded reference against
    the live input). prepare() allocates; push() is REAL-TIME SAFE.
*/
class MfccExtractor
{
public:
    static constexpr int kRate = 16000, kFrame = 400, kHop = 160, kFft = 512, kMel = 26, kCoeffs = 12;
    static constexpr float kRangeLn = 6.91f;   // 30 dB per-frame dynamic range
    using Frame = std::array<float, kCoeffs>;

    void prepare()
    {
        fft.prepare (kFft);
        window.resize (kFrame);
        for (int i = 0; i < kFrame; ++i)
            window[(size_t) i] = (float) (0.54 - 0.46 * std::cos (2.0 * 3.14159265358979323846 * i / (kFrame - 1)));
        ring.assign ((size_t) kFrame, 0.0f);
        spectrum.assign ((size_t) kFft, {});
        // Triangular mel filters on the FFT bins.
        auto mel = [] (double f) { return 2595.0 * std::log10 (1.0 + f / 700.0); };
        auto inv = [] (double m) { return 700.0 * (std::pow (10.0, m / 2595.0) - 1.0); };
        const double m0 = mel (100.0), m1 = mel (5000.0);   // where speech has its energy
        std::array<double, kMel + 2> edges {};
        for (int i = 0; i < kMel + 2; ++i)
            edges[(size_t) i] = inv (m0 + (m1 - m0) * i / (kMel + 1)) * kFft / kRate;
        filters.assign ((size_t) kMel * (kFft / 2 + 1), 0.0f);
        for (int b = 0; b < kMel; ++b)
            for (int k = 0; k <= kFft / 2; ++k)
            {
                const double lo = edges[(size_t) b], mid = edges[(size_t) b + 1], hi = edges[(size_t) b + 2];
                double w = 0.0;
                if (k > lo && k <= mid) w = (k - lo) / (mid - lo);
                else if (k > mid && k < hi) w = (hi - k) / (hi - mid);
                filters[(size_t) b * (kFft / 2 + 1) + (size_t) k] = (float) w;
            }
        for (int c = 0; c < kCoeffs; ++c)
            for (int b = 0; b < kMel; ++b)
                dct[(size_t) c][(size_t) b] = (float) std::cos (3.14159265358979323846 * (c + 1) * (b + 0.5) / kMel);
        reset();
    }

    void reset() noexcept
    {
        std::fill (ring.begin(), ring.end(), 0.0f);
        pos = 0;
        sinceHop = 0;
        total = 0;
        prev = 0.0f;
    }

    /** REAL-TIME SAFE. Feed one 16 kHz sample; true when `out` / `logEnergy` hold a new frame. */
    bool push (float x, Frame& out, float& logEnergy) noexcept
    {
        const float y = x - 0.97f * prev;   // pre-emphasis
        prev = x;
        ring[(size_t) pos] = y;
        pos = (pos + 1) % kFrame;
        ++total;
        if (++sinceHop < kHop || total < kFrame)
            return false;
        sinceHop = 0;
        double energy = 0.0;
        for (int i = 0; i < kFft; ++i)
        {
            float v = 0.0f;
            if (i < kFrame)
            {
                v = ring[(size_t) ((pos + i) % kFrame)] * window[(size_t) i];
                energy += (double) v * v;
            }
            spectrum[(size_t) i] = { v, 0.0f };
        }
        fft.forward (spectrum.data());
        std::array<float, kMel> logMel {};
        for (int b = 0; b < kMel; ++b)
        {
            const float* f = filters.data() + (size_t) b * (kFft / 2 + 1);
            double e = 0.0;
            for (int k = 0; k <= kFft / 2; ++k)
                if (f[k] > 0.0f)
                    e += f[k] * std::norm (spectrum[(size_t) k]);
            logMel[(size_t) b] = (float) std::log (e + 1.0e-8);
        }
        // Bands far below the frame's loudest band are mostly noise: clamp
        // them, so background hiss or a quiet room barely moves the result.
        const float top = *std::max_element (logMel.begin(), logMel.end());
        for (auto& v : logMel)
            v = std::max (v, top - kRangeLn);
        for (int c = 0; c < kCoeffs; ++c)
        {
            float acc = 0.0f;
            for (int b = 0; b < kMel; ++b)
                acc += dct[(size_t) c][(size_t) b] * logMel[(size_t) b];
            out[(size_t) c] = acc;
        }
        logEnergy = (float) std::log (energy + 1.0e-10);
        return true;
    }

private:
    Fft fft;
    std::vector<float> window, ring, filters;
    std::vector<Fft::Complex> spectrum;
    std::array<std::array<float, kMel>, kCoeffs> dct {};
    int pos = 0, sinceHop = 0;
    long long total = 0;
    float prev = 0.0f;
};

} // namespace vc::dsp
