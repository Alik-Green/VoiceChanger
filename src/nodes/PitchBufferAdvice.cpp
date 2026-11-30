#include "PitchBufferAdvice.h"

#include "graph/NodeBenchmark.h"
#include "nodes/PitchShiftNode.h"

namespace vc {

const std::vector<int>& pitchAdviceBlockSizes()
{
    static const std::vector<int> sizes { 32, 64, 128, 256, 512, 1024 };
    return sizes;
}

std::vector<PitchModeAdvice> measurePitchAdvice (double sr, double secondsPerSize, const std::atomic<bool>* cancel)
{
    std::vector<PitchModeAdvice> out;
    for (int m = 0; m < PitchShiftNode::numModes; ++m)
    {
        PitchModeAdvice a;
        a.mode = m;
        for (int bs : pitchAdviceBlockSizes())
        {
            if (cancel != nullptr && cancel->load())
                return out;
            PitchShiftNode node;
            node.setParameter ("mode", (float) m);
            node.setParameter ("semitones", 4.0f);
            a.stats.push_back (benchmarkNode (node, sr, bs, secondsPerSize, cancel));
            a.latencySamples = node.latencyForMode (m);
        }
        a.minBlockSize = recommendMinBlockSize (a.stats, pitchAdviceP99BudgetPct);
        out.push_back (std::move (a));
    }
    return out;
}

} // namespace vc
