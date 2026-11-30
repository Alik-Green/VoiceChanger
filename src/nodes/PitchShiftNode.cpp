#include "PitchShiftNode.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>
#include <cstring>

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

//==============================================================================
struct PitchShiftNode::Stretchers
{
    // Fixed seed: deterministic output (tests, reproducible bug reports).
    std::array<signalsmith::stretch::SignalsmithStretch<float>, 3> s { signalsmith::stretch::SignalsmithStretch<float> (1),
                                                                       signalsmith::stretch::SignalsmithStretch<float> (2),
                                                                       signalsmith::stretch::SignalsmithStretch<float> (3) };
};

PitchShiftNode::PitchShiftNode() : stretch (std::make_unique<Stretchers>())
{
    addParameter (ParamDescriptor::number ("semitones", "Semitones", -24.0f, 24.0f, 0.0f, 1.0f, "st"));
    addParameter (ParamDescriptor::number ("cents", "Fine", -100.0f, 100.0f, 0.0f, 1.0f, "ct"));
    addParameter (ParamDescriptor::number ("formant_st", "Formant", -12.0f, 12.0f, 0.0f, 0.5f, "st"));
    addParameter (ParamDescriptor::toggle ("preserve_formants", "Preserve formants", false));
    addParameter (ParamDescriptor::choice ("mode", "Mode", { "Lowest latency", "Balanced", "Best quality", "Fast (granular)" }, 0));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    // Latencies are known before the first prepare (UI shows them while no
    // device is open); prepare() recomputes them for the real rate.
    configureModes (48000.0);
}

void PitchShiftNode::configureModes (double sr)
{
    // Signalsmith Stretch normally does a whole STFT frame (FFT + spectral
    // processing for every channel) inside the one callback where a frame is
    // due, and nothing in between. With small device buffers that one block
    // can take longer than the block period (measured: Best quality p99 185 %
    // at 96 kHz / 64). `splitComputation` spreads each frame's work over the
    // following interval; it adds one interval of output latency, so the block
    // and interval are shrunk by 20 % to keep the total latency exactly where
    // it was (block + interval = 1.25 x 0.8 x the old block):
    //   Lowest   20 ms -> block 16 ms, interval 4 ms, split  (latency 20 ms)
    //   Balanced 50 ms -> block 40 ms, interval 10 ms, split (latency 50 ms)
    //   Best    120 ms -> block 96 ms, interval 24 ms, split (latency 120 ms)
    // p99 block time fell 5-10x in the release benchmark (vc_bench).
    auto& s = stretch->s;
    s[0].configure (2, (int) (sr * 0.016), (int) (sr * 0.004), true);
    s[1].configure (2, (int) (sr * 0.040), (int) (sr * 0.010), true);
    s[2].configure (2, (int) (sr * 0.096), (int) (sr * 0.024), true);
    for (int m = 0; m < 3; ++m)
        latencies[(size_t) m] = s[(size_t) m].inputLatency() + s[(size_t) m].outputLatency();
    granularShifter.prepare (sr);
    latencies[granular] = granularShifter.getLatencySamples();
}

PitchShiftNode::~PitchShiftNode() = default;

const char* PitchShiftNode::modeName (int m) noexcept
{
    switch (m)
    {
        case lowest: return "Lowest latency";
        case balanced: return "Balanced";
        case best: return "Best quality";
        case granular: return "Fast (granular)";
        default: return "?";
    }
}

int PitchShiftNode::latencyForMode (int m) const noexcept
{
    return latencies[(size_t) std::clamp (m, 0, numModes - 1)];
}

int PitchShiftNode::getLatencySamples() const noexcept
{
    return latencyForMode ((int) std::lround (param (mode)));
}

void PitchShiftNode::prepareEffect (double sr, int maxBlockSize)
{
    configureModes (sr);
    for (auto& v : inCopy)
        v.assign ((size_t) maxBlockSize, 0.0f);
    const int maxLatency = *std::max_element (latencies.begin(), latencies.end());
    for (auto& d : dryDelay)
        d.prepare (maxLatency + 2);
    activeMode = -1;
}

void PitchShiftNode::clearState() noexcept
{
    for (auto& s : stretch->s)
        s.reset();
    granularShifter.clear();
    for (auto& d : dryDelay)
        d.clear();
    lastShift = lastFormant = 1.0e9f;
}

void PitchShiftNode::processEffect (float* const* ch, int nc, int n) noexcept
{
    // REAL-TIME CRITICAL
    const int m = std::clamp ((int) std::lround (param (mode)), 0, numModes - 1);
    if (m != activeMode)
    {
        if (m < 3)
            stretch->s[(size_t) m].reset();
        else
            granularShifter.clear();
        activeMode = m;
        lastShift = lastFormant = 1.0e9f;
    }

    const float shift = param (semitones) + param (cents) * 0.01f;
    const float formantSt = param (formant);
    const bool preserve = param (preserveFormants) >= 0.5f;
    float* in[2] = { inCopy[0].data(), inCopy[1].data() };
    for (int c = 0; c < nc; ++c)
        std::memcpy (in[c], ch[c], sizeof (float) * (size_t) n);
    if (nc == 1)
        in[1] = in[0];

    if (m < 3)
    {
        auto& s = stretch->s[(size_t) m];
        if (shift != lastShift || formantSt != lastFormant || preserve != lastPreserve)
        {
            s.setTransposeSemitones (shift);
            s.setFormantSemitones (formantSt, preserve);
            lastShift = shift;
            lastFormant = formantSt;
            lastPreserve = preserve;
        }
        float* out[2] = { ch[0], nc > 1 ? ch[1] : inCopy[1].data() };
        s.process (in, n, out, n);
    }
    else
    {
        granularShifter.setRatio (std::pow (2.0f, shift / 12.0f));
        granularShifter.process (in, ch, nc, n);
    }

    // Dry/wet with the dry path delayed by the pitch latency (aligned).
    const float mixAmt = param (mix) * 0.01f;
    const int lat = latencies[(size_t) m];
    for (int c = 0; c < nc; ++c)
    {
        auto& d = dryDelay[(size_t) c];
        for (int i = 0; i < n; ++i)
        {
            d.push (in[c][i]);
            if (mixAmt < 1.0f)
                ch[c][i] = ch[c][i] * mixAmt + (lat > 0 ? d.read (lat + 1) : in[c][i]) * (1.0f - mixAmt);
        }
    }
}

} // namespace vc
