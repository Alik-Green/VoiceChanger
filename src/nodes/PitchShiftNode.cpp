#include "PitchShiftNode.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vc {

PitchShiftNode::PitchShiftNode()
{
    addParameter (ParamDescriptor::number ("semitones", "Semitones", -24.0f, 24.0f, 0.0f, 1.0f, "st"));
    addParameter (ParamDescriptor::number ("cents", "Fine", -100.0f, 100.0f, 0.0f, 1.0f, "ct"));
    addParameter (ParamDescriptor::number ("formant_st", "Formant", -12.0f, 12.0f, 0.0f, 0.5f, "st"));
    addParameter (ParamDescriptor::toggle ("preserve_formants", "Preserve formants", false));
    addParameter (ParamDescriptor::choice ("mode", "Mode", { "Lowest latency", "Balanced", "Best quality", "Fast (granular)" }, 0));
    addParameter (ParamDescriptor::number ("mix", "Mix", 0.0f, 100.0f, 100.0f, 1.0f, "%"));
    // Latencies are known before the first prepare (UI shows them while no
    // device is open); prepare() recomputes them for the real rate.
    shifters[lowest] = std::make_unique<SignalsmithShifter> ("Lowest latency", 0.016, 0.004, 1);
    shifters[balanced] = std::make_unique<SignalsmithShifter> ("Balanced", 0.040, 0.010, 2);
    shifters[best] = std::make_unique<SignalsmithShifter> ("Best quality", 0.096, 0.024, 3);
    shifters[granular] = std::make_unique<GranularPitchShifter>();
    configureModes (48000.0, 512);
}

void PitchShiftNode::configureModes (double sr, int maxBlockSize)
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
    // (The block / interval values are set in the constructor.)
    for (int m = 0; m < numModes; ++m)
    {
        shifters[(size_t) m]->prepare (sr, maxBlockSize);
        latencies[(size_t) m] = shifters[(size_t) m]->getLatencySamples();
    }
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
    configureModes (sr, maxBlockSize);
    for (auto& v : inCopy)
        v.assign ((size_t) maxBlockSize, 0.0f);
    const int maxLatency = *std::max_element (latencies.begin(), latencies.end());
    for (auto& d : dryDelay)
        d.prepare (maxLatency + 2);
    activeMode = -1;
}

void PitchShiftNode::clearState() noexcept
{
    for (auto& s : shifters)
        s->reset();
    for (auto& d : dryDelay)
        d.clear();
}

void PitchShiftNode::processEffect (float* const* ch, int nc, int n) noexcept
{
    // REAL-TIME CRITICAL
    const int m = std::clamp ((int) std::lround (param (mode)), 0, numModes - 1);
    auto& shifter = *shifters[(size_t) m];
    if (m != activeMode)
    {
        shifter.reset();
        activeMode = m;
    }

    float* in[2] = { inCopy[0].data(), inCopy[1].data() };
    for (int c = 0; c < nc; ++c)
        std::memcpy (in[c], ch[c], sizeof (float) * (size_t) n);
    if (nc == 1)
        in[1] = in[0];

    shifter.setShift (param (semitones) + param (cents) * 0.01f, param (formant), param (preserveFormants) >= 0.5f);
    shifter.process (in, ch, nc, n);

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
