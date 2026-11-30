#pragma once

#include <cmath>
#include <cstddef>
#include <vector>

namespace vc::dsp {

/**
    High-quality OFFLINE sample-rate conversion (Kaiser-windowed sinc).

    Used for soundboard clips: the file is decoded and converted to the device
    rate on a background thread, once, before the clip can be played. NEVER
    call this on the audio thread (it allocates and costs O(N * taps)). The
    live microphone path is never resampled (see README "Latency").

    - The low-pass cutoff follows the lower of the two rates (0.94 x its
      Nyquist), so downsampling (e.g. a 96 kHz file on a 48 kHz device)
      doesn't alias, and upsampling doesn't image.
    - 32 zero crossings per side at the cutoff, Kaiser beta 9 (about
      -90 dB stopband). Measured in tests/test_soundboard.cpp.
    - Equal rates return the input unchanged (bit-exact).
*/
class OfflineResampler
{
public:
    static std::vector<float> process (const float* in, std::size_t numIn, double inRate, double outRate)
    {
        if (numIn == 0 || inRate <= 0.0 || outRate <= 0.0)
            return {};
        if (inRate == outRate)
            return std::vector<float> (in, in + numIn);

        const double ratio = outRate / inRate;                    // output samples per input sample
        const double cutoff = 0.94 * std::fmin (1.0, ratio);      // relative to the INPUT Nyquist
        const int zeroCrossings = 32;
        const double halfWidth = zeroCrossings / cutoff;          // in input samples
        const auto numOut = (std::size_t) std::floor ((double) numIn * ratio);

        // The kernel depends only on u = t * cutoff (t in input samples), so it is
        // tabulated once (kTableRes points per zero crossing, linear interpolation).
        constexpr int kTableRes = 512;
        const auto table = makeKernelTable (zeroCrossings, kTableRes);

        std::vector<float> out (numOut, 0.0f);
        for (std::size_t o = 0; o < numOut; ++o)
        {
            const double centre = (double) o / ratio;             // position in input samples
            const auto first = (long long) std::ceil (centre - halfWidth);
            const auto last = (long long) std::floor (centre + halfWidth);
            double acc = 0.0, norm = 0.0;
            for (long long i = first; i <= last; ++i)
            {
                const double pos = std::fabs (((double) i - centre) * cutoff) * kTableRes;
                const auto idx = (std::size_t) pos;
                if (idx + 1 >= table.size())
                    continue;
                const double frac = pos - (double) idx;
                const double k = table[idx] + (table[idx + 1] - table[idx]) * frac;
                norm += k;
                if (i >= 0 && i < (long long) numIn)
                    acc += k * (double) in[(std::size_t) i];
            }
            // Normalising by the full kernel sum keeps DC gain at exactly 1 in the
            // body; at the edges the missing samples count as silence.
            out[o] = (float) (norm != 0.0 ? acc / norm : 0.0);
        }
        return out;
    }

private:
    static std::vector<double> makeKernelTable (int zeroCrossings, int res)
    {
        constexpr double pi = 3.14159265358979323846;
        const double beta = 9.0, i0beta = besselI0 (beta);
        std::vector<double> t ((std::size_t) (zeroCrossings * res + 2), 0.0);
        for (std::size_t j = 0; j < t.size(); ++j)
        {
            const double u = (double) j / res;
            const double r = u / zeroCrossings;
            if (r > 1.0)
                break;
            const double sinc = u == 0.0 ? 1.0 : std::sin (pi * u) / (pi * u);
            t[j] = sinc * besselI0 (beta * std::sqrt (std::fmax (0.0, 1.0 - r * r))) / i0beta;
        }
        return t;
    }

    static double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;
        const double y = x * x / 4.0;
        for (int k = 1; k < 60; ++k)
        {
            term *= y / ((double) k * (double) k);
            sum += term;
            if (term < sum * 1e-12)
                break;
        }
        return sum;
    }
};

} // namespace vc::dsp
