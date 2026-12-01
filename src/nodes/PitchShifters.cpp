#include "PitchShifters.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace vc {

//==============================================================================
void GranularShifter::prepare (double sr, double windowMs)
{
    // Even, so the latency (window / 2) is a whole number of samples: an odd
    // window (e.g. 2117 at 88.2 kHz) put the output half a sample off the
    // reported latency, which breaks sample-accurate dry/wet alignment.
    window = std::max (64, 2 * (int) std::lround (sr * windowMs / 2000.0));
    crossfade = std::max (16, window / 4);
    corrLen = std::max (16, (int) std::lround (sr * 0.004));        // 4 ms compared
    searchLen = std::max (32, (int) std::lround (sr * 0.020));      // one period of 50 Hz
    for (auto& l : lines)
        l.prepare (window + corrLen + 16);
    clear();
}

void GranularShifter::clear() noexcept
{
    for (auto& l : lines)
        l.clear();
    delay[0] = delay[1] = (double) (window / 2);
    active = 0;
    fadeLeft = 0;
}

double GranularShifter::findSplice (double from, double lo, double hi, bool preferHigh) const noexcept
{
    // Normalised cross-correlation of channel 0 around the active tap with
    // candidates in [lo, hi] (every 2nd sample, then refined by +-1).
    const auto& x = lines[0];
    const int a = (int) from;
    auto score = [&] (int d)
    {
        double cross = 0.0, energy = 0.0;
        for (int j = 0; j < corrLen; j += 2)
        {
            const float s = x.read (d + 1 + j);
            cross += (double) x.read (a + 1 + j) * s;
            energy += (double) s * s;
        }
        return cross / std::sqrt (energy + 1.0e-9);
    };
    double ref = 0.0;
    for (int j = 0; j < corrLen; j += 2)
        ref += (double) x.read (a + 1 + j) * x.read (a + 1 + j);
    const int ilo = (int) std::ceil (lo), ihi = (int) std::floor (hi);
    if (ihi <= ilo || ref < 1.0e-8)   // silence / no room: the far end, like a plain two-tap shifter
        return preferHigh ? hi : lo;
    const double norm = std::sqrt (ref);
    int best = preferHigh ? ihi : ilo;
    double bestScore = -1.0e9;
    for (int d = ilo; d <= ihi; d += 2)
    {
        // Slight preference for the far end (longer until the next splice).
        const double edge = preferHigh ? (double) (ihi - d) : (double) (d - ilo);
        const double sc = score (d) / norm - 0.05 * edge / (double) searchLen;
        if (sc > bestScore)
        {
            bestScore = sc;
            best = d;
        }
    }
    for (int d : { best - 1, best + 1 })
        if (d >= ilo && d <= ihi && score (d) / norm > score (best) / norm)
            best = d;
    return (double) best;
}

void GranularShifter::process (const float* const* in, float* const* out, int nc, int n) noexcept
{
    // Tap delays change by (1 - ratio) per sample. When the active tap would
    // leave [0, window] during a crossfade, a new tap starts at the other end
    // (in phase with the current one, see findSplice) and the output fades
    // over to it. Linear crossfades: the taps are aligned, so they add up.
    const double inc = 1.0 - (double) ratio;
    const double maxD = (double) window;
    for (int i = 0; i < n; ++i)
    {
        for (int c = 0; c < nc; ++c)
            lines[(size_t) c].push (in[c][i]);

        if (fadeLeft == 0)
        {
            const double d = delay[active];
            const int other = 1 - active;
            if (std::abs (inc) < 1.0e-9)
            {
                // Back at ratio 1: return to the centre so the latency is exact again.
                if (std::abs (d - maxD * 0.5) > 0.25)
                {
                    delay[other] = maxD * 0.5;
                    active = other;
                    fadeLen = fadeLeft = crossfade;
                }
            }
            else
            {
                const int len = std::max (16, std::min (crossfade, (int) (maxD * 0.4 / std::abs (inc))));
                const double travel = (double) len * std::abs (inc);
                if (inc < 0.0 ? d - travel <= 0.0 : d + travel >= maxD)
                {
                    delay[other] = inc < 0.0 ? findSplice (d, std::max (d + 1.0, maxD - (double) searchLen), maxD, true)
                                             : findSplice (d, 0.0, std::min (d - 1.0, (double) searchLen), false);
                    active = other;
                    fadeLen = fadeLeft = len;
                }
            }
        }

        const float gNew = fadeLeft > 0 ? 1.0f - (float) fadeLeft / (float) fadeLen : 1.0f;
        const float dA = (float) delay[active] + 1.0f, dB = (float) delay[1 - active] + 1.0f;
        for (int c = 0; c < nc; ++c)
        {
            const auto& l = lines[(size_t) c];
            float y = l.readFrac (dA) * gNew;
            if (fadeLeft > 0)
                y += l.readFrac (dB) * (1.0f - gNew);
            out[c][i] = y;
        }
        for (auto& d : delay)
            d = std::clamp (d + inc, 0.0, maxD);
        if (fadeLeft > 0)
            --fadeLeft;
    }
}

void GranularPitchShifter::setShift (float semitones, float, bool) noexcept
{
    if (semitones != lastSemitones)
    {
        shifter.setRatio (std::pow (2.0f, semitones / 12.0f));
        lastSemitones = semitones;
    }
}

//==============================================================================
struct SignalsmithShifter::Impl
{
    explicit Impl (int seed) : s (seed) {}
    signalsmith::stretch::SignalsmithStretch<float> s;   // fixed seed: deterministic output
    std::vector<float> spare;                            // 2nd output channel for mono
};

SignalsmithShifter::SignalsmithShifter (const char* n, double blockSeconds, double intervalSeconds, int seed)
    : impl (std::make_unique<Impl> (seed)), name (n), block (blockSeconds), interval (intervalSeconds)
{
}

SignalsmithShifter::~SignalsmithShifter() = default;

void SignalsmithShifter::prepare (double sr, int maxBlockSize)
{
    impl->s.configure (2, (int) (sr * block), (int) (sr * interval), true);
    latency = impl->s.inputLatency() + impl->s.outputLatency();
    impl->spare.assign ((size_t) std::max (1, maxBlockSize), 0.0f);
    reset();
}

void SignalsmithShifter::reset() noexcept
{
    impl->s.reset();
    lastShift = lastFormant = 1.0e9f;
}

void SignalsmithShifter::setShift (float semitones, float formantSemitones, bool preserve) noexcept
{
    if (semitones != lastShift || formantSemitones != lastFormant || preserve != lastPreserve)
    {
        impl->s.setTransposeSemitones (semitones);
        impl->s.setFormantSemitones (formantSemitones, preserve);
        lastShift = semitones;
        lastFormant = formantSemitones;
        lastPreserve = preserve;
    }
}

void SignalsmithShifter::process (const float* const* in, float* const* out, int nc, int n) noexcept
{
    // Configured for 2 channels: a mono caller gets channel 0, the duplicate is discarded.
    const float* i2[2] = { in[0], nc > 1 ? in[1] : in[0] };
    float* o2[2] = { out[0], nc > 1 ? out[1] : impl->spare.data() };
    impl->s.process (i2, n, o2, n);
}

} // namespace vc
