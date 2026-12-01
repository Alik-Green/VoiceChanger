#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace vc::dsp {

/**
    Streaming fixed-ratio resampler (windowed sinc, 32 taps, 256 phases with
    linear interpolation between them). Used to run 48 kHz / 16 kHz models
    (RNNoise, speech recognition, sound matching) at any device rate.

    - prepare() allocates (message thread); process() is REAL-TIME SAFE.
    - Anti-aliasing: when downsampling, the kernel's cutoff follows the output
      rate (0.45 x output rate), so nothing above the new Nyquist folds back.
    - Delay: kHalf input samples (16) plus the fractional start; exactly
      getDelayInputSamples() for latency bookkeeping.
    - Equal rates: a plain copy (zero delay).
*/
class StreamResampler
{
public:
    static constexpr int kHalf = 16;          // taps each side
    static constexpr int kPhases = 256;

    void prepare (double inRate, double outRate, int maxInputBlock)
    {
        inHz = inRate;
        outHz = outRate;
        passthrough = std::abs (inRate - outRate) < 1.0e-6;
        step = inRate / outRate;
        const double fc = std::min (1.0, outRate / inRate) * 0.9;   // fraction of the input Nyquist
        table.assign ((size_t) (kPhases + 1) * (size_t) (2 * kHalf), 0.0f);
        for (int p = 0; p <= kPhases; ++p)
        {
            const double frac = (double) p / kPhases;
            double sum = 0.0;
            for (int t = 0; t < 2 * kHalf; ++t)
            {
                // Tap t multiplies input sample (base - kHalf + 1 + t); distance from the output time:
                const double x = (double) (t - kHalf + 1) - frac;
                const double arg = 3.14159265358979323846 * x * fc;
                const double sinc = std::abs (x) < 1.0e-9 ? 1.0 : std::sin (arg) / arg;
                const double w = x / (double) kHalf;
                const double win = std::abs (w) >= 1.0 ? 0.0 : 0.42 + 0.5 * std::cos (3.14159265358979323846 * w) + 0.08 * std::cos (2.0 * 3.14159265358979323846 * w);
                const double v = fc * sinc * win;
                table[(size_t) p * (2 * kHalf) + (size_t) t] = (float) v;
                sum += v;
            }
            for (int t = 0; t < 2 * kHalf; ++t)   // unity DC gain at every phase
                table[(size_t) p * (2 * kHalf) + (size_t) t] = (float) (table[(size_t) p * (2 * kHalf) + (size_t) t] / sum);
        }
        history.assign ((size_t) (maxInputBlock + 4 * kHalf + 8), 0.0f);
        reset();
    }

    void reset() noexcept
    {
        std::fill (history.begin(), history.end(), 0.0f);
        filled = 2 * kHalf;   // start with kHalf..2*kHalf zeros of history (defined delay)
        pos = (double) kHalf;
    }

    /** Max output samples for `numIn` input samples. */
    int maxOutputFor (int numIn) const noexcept { return passthrough ? numIn : (int) std::ceil (numIn / step) + 2; }

    /** REAL-TIME SAFE. Consumes all `numIn` samples, writes up to `maxOut`, returns the count. */
    int process (const float* in, int numIn, float* out, int maxOut) noexcept
    {
        if (passthrough)
        {
            const int n = std::min (numIn, maxOut);
            std::copy (in, in + n, out);
            return n;
        }
        int produced = 0;
        int consumed = 0;
        while (consumed < numIn)
        {
            const int room = (int) history.size() - filled;
            const int take = std::min (numIn - consumed, room);
            if (take <= 0 && produced >= maxOut)
                break;   // caller's output is full (maxOutputFor() avoids this)
            std::copy (in + consumed, in + consumed + take, history.begin() + filled);
            filled += take;
            consumed += take;
            // Produce while the kernel's right edge is available.
            while (produced < maxOut)
            {
                const int base = (int) pos;
                if (base + kHalf >= filled)
                    break;
                const double frac = pos - base;
                const double fp = frac * kPhases;
                const int p = std::min (kPhases - 1, (int) fp);
                const float mu = (float) (fp - p);
                const float* k0 = table.data() + (size_t) p * (2 * kHalf);
                const float* k1 = k0 + 2 * kHalf;
                const float* x = history.data() + (base - kHalf + 1);
                float acc = 0.0f;
                for (int t = 0; t < 2 * kHalf; ++t)
                    acc += x[t] * (k0[t] + mu * (k1[t] - k0[t]));
                out[produced++] = acc;
                pos += step;
            }
            // Drop history that no kernel needs any more.
            const int keepFrom = std::max (0, (int) pos - kHalf);
            if (keepFrom > 0)
            {
                std::copy (history.begin() + keepFrom, history.begin() + filled, history.begin());
                filled -= keepFrom;
                pos -= keepFrom;
            }
        }
        return produced;
    }

    /** Delay through this resampler, in INPUT samples. */
    double getDelayInputSamples() const noexcept { return passthrough ? 0.0 : (double) kHalf; }
    bool isPassthrough() const noexcept { return passthrough; }

private:
    double inHz = 48000.0, outHz = 48000.0, step = 1.0, pos = 0.0;
    bool passthrough = true;
    std::vector<float> table, history;
    int filled = 0;
};

} // namespace vc::dsp
