#pragma once

#include "core/BlockTimeStats.h"

#include <atomic>
#include <vector>

namespace vc {

/**
    "Minimum recommended buffer size" per pitch mode, MEASURED on the machine
    that runs it: each mode is timed at each buffer size (release code, one
    effect, background thread) and the smallest size whose p99 block time is
    within the headroom budget is recommended (recommendMinBlockSize). Nothing
    is extrapolated: a size that wasn't measured is never recommended.
*/
struct PitchModeAdvice
{
    int mode = 0;
    int latencySamples = 0;
    std::vector<BlockTimeStats> stats;   // one per measured block size
    int minBlockSize = 0;                // 0 = none of the measured sizes qualified
};

/** Buffer sizes measured for the advice (the sizes the app offers). */
const std::vector<int>& pitchAdviceBlockSizes();

/** Headroom budget: p99 block time <= this % of the period. */
constexpr double pitchAdviceP99BudgetPct = 50.0;

/** Takes ~0.3-1 s of CPU for all four modes. NOT real-time safe. */
std::vector<PitchModeAdvice> measurePitchAdvice (double sampleRate, double secondsPerSize = 0.5,
                                                 const std::atomic<bool>* cancel = nullptr);

} // namespace vc
