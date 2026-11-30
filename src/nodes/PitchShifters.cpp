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
    for (auto& l : lines)
        l.prepare (window + 8);
    clear();
}

void GranularShifter::clear() noexcept
{
    for (auto& l : lines)
        l.clear();
    phase = 0.0;
}

void GranularShifter::process (const float* const* in, float* const* out, int nc, int n) noexcept
{
    // Two taps half a window apart; tap delay = phase * window, sweeping at
    // (1 - ratio) per sample. Triangular gains sum to 1. At ratio 1 the taps
    // sit at delay 0 (gain 0) and window/2 (gain 1): a pure window/2 delay.
    const double inc = (1.0 - (double) ratio) / (double) window;
    for (int i = 0; i < n; ++i)
    {
        double p1 = phase, p2 = phase + 0.5;
        if (p2 >= 1.0)
            p2 -= 1.0;
        const float g1 = (float) (1.0 - std::abs (2.0 * p1 - 1.0));
        const float g2 = (float) (1.0 - std::abs (2.0 * p2 - 1.0));
        const float d1 = (float) (p1 * window) + 1.0f, d2 = (float) (p2 * window) + 1.0f;
        for (int c = 0; c < nc; ++c)
        {
            lines[(size_t) c].push (in[c][i]);
            out[c][i] = lines[(size_t) c].readFrac (d1) * g1 + lines[(size_t) c].readFrac (d2) * g2;
        }
        phase += inc;
        if (phase >= 1.0) phase -= 1.0;
        if (phase < 0.0) phase += 1.0;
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
