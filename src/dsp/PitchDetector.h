#pragma once

#include "Biquad.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace vc::dsp {

/**
    Real-time voice pitch detector (YIN, de Cheveigne & Kawahara 2002).

    The input is low-passed and decimated to ~12 kHz (factor 4 at 48 kHz,
    8 at 96 kHz), then a 21 ms window is analysed every ~5 ms for lags of
    60-1000 Hz. Cost: about 45k multiply-adds per estimate, i.e. well under
    1 % of a core. prepare() allocates; push() is REAL-TIME SAFE.

    Result: frequency in Hz (0 = no clear pitch: silence, noise, whisper) and
    the YIN aperiodicity (0 = perfectly periodic).
*/
class PitchDetector
{
public:
    static constexpr double minHz = 60.0, maxHz = 1000.0;

    void prepare (double sampleRate)
    {
        decim = std::max (1, (int) std::lround (sampleRate / 12000.0));
        rate = sampleRate / decim;
        aa = BiquadDesign::lowPass (rate * 0.4, sampleRate);
        maxLag = (int) std::ceil (rate / minHz) + 2;
        minLag = std::max (2, (int) std::floor (rate / maxHz));
        window = (int) std::ceil (rate * 0.021);
        hop = std::max (1, (int) std::lround (rate * 0.005));
        ring.assign ((size_t) (window + maxLag) * 2, 0.0f);
        diff.assign ((size_t) maxLag + 2, 0.0f);
        reset();
    }

    void reset() noexcept
    {
        std::fill (ring.begin(), ring.end(), 0.0f);
        s1.reset();
        s2.reset();
        phase = 0;
        writes = 0;
        sinceHop = 0;
        hz = 0.0f;
        aperiodicity = 1.0f;
        level = 0.0f;
    }

    /** REAL-TIME SAFE. Returns true when a new estimate is available. */
    bool push (float x) noexcept
    {
        const float y = s2.process (aa, s1.process (aa, x));
        if (++phase < decim)
            return false;
        phase = 0;
        const int len = (int) ring.size() / 2;
        // Mirrored ring: every sample is stored twice so a window is contiguous.
        const int w = writes % len;
        ring[(size_t) w] = y;
        ring[(size_t) (w + len)] = y;
        ++writes;
        if (++sinceHop < hop || writes < len)
            return false;
        sinceHop = 0;
        analyse ((writes % len));
        return true;
    }

    float getHz() const noexcept { return hz; }
    float getAperiodicity() const noexcept { return aperiodicity; }
    /** RMS of the analysed window (decimated signal). */
    float getLevel() const noexcept { return level; }

    /** Threshold on the cumulative-mean-normalised difference (YIN's 0.1-0.2). */
    float threshold = 0.18f;

private:
    void analyse (int start) noexcept
    {
        const float* x = ring.data() + start;   // oldest of the last window + maxLag samples
        // Difference function d(tau) over the window.
        double energy = 0.0;
        for (int i = 0; i < window; ++i)
            energy += (double) x[i] * x[i];
        level = (float) std::sqrt (energy / window);
        if (level < 1.0e-4f)
        {
            hz = 0.0f;
            aperiodicity = 1.0f;
            return;
        }
        diff[0] = 1.0f;
        double running = 0.0;
        int best = -1;
        for (int tau = 1; tau < maxLag; ++tau)
        {
            double d = 0.0;
            for (int i = 0; i < window; ++i)
            {
                const float e = x[i] - x[i + tau];
                d += (double) e * e;
            }
            running += d;
            diff[(size_t) tau] = running > 0.0 ? (float) (d * tau / running) : 1.0f;
        }
        for (int tau = minLag; tau < maxLag - 1; ++tau)
            if (diff[(size_t) tau] < threshold)
            {
                while (tau + 1 < maxLag - 1 && diff[(size_t) tau + 1] < diff[(size_t) tau])
                    ++tau;
                best = tau;
                break;
            }
        if (best < 0)
        {
            hz = 0.0f;
            aperiodicity = 1.0f;
            return;
        }
        // Parabolic interpolation around the minimum.
        const float a = diff[(size_t) best - 1], b = diff[(size_t) best], c = diff[(size_t) best + 1];
        const float den = a - 2.0f * b + c;
        const float shift = std::abs (den) > 1.0e-9f ? 0.5f * (a - c) / den : 0.0f;
        const float lag = (float) best + std::clamp (shift, -1.0f, 1.0f);
        hz = (float) (rate / lag);
        aperiodicity = b;
    }

    int decim = 4, phase = 0, maxLag = 200, minLag = 12, window = 256, hop = 64, sinceHop = 0;
    long long writes = 0;
    double rate = 12000.0;
    BiquadCoeffs aa;
    BiquadState s1, s2;
    std::vector<float> ring, diff;
    float hz = 0.0f, aperiodicity = 1.0f, level = 0.0f;
};

} // namespace vc::dsp
