#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace vc {

/**
    Worst-case statistics of per-block processing time, as % of the block
    period (100 % = the block took as long as the audio it produced; above
    that the device runs dry = dropout). For a real-time callback the tail
    matters more than the mean.
*/
struct BlockTimeStats
{
    int blockSize = 0;
    double meanPct = 0.0, p50Pct = 0.0, p99Pct = 0.0, p999Pct = 0.0, maxPct = 0.0;
    int blocks = 0;
};

/** Nearest-rank percentile, q in [0, 1]. */
inline double percentileOf (std::vector<double> v, double q)
{
    if (v.empty())
        return 0.0;
    const double rank = std::ceil (std::clamp (q, 0.0, 1.0) * (double) v.size());
    const auto k = (size_t) std::clamp (rank - 1.0, 0.0, (double) v.size() - 1.0);
    std::nth_element (v.begin(), v.begin() + (std::ptrdiff_t) k, v.end());
    return v[k];
}

/** `seconds`: wall-clock time per block; `periodSeconds`: blockSize / sampleRate. */
inline BlockTimeStats computeBlockStats (const std::vector<double>& seconds, int blockSize, double periodSeconds)
{
    BlockTimeStats s;
    s.blockSize = blockSize;
    s.blocks = (int) seconds.size();
    if (seconds.empty() || periodSeconds <= 0.0)
        return s;
    double total = 0.0, worst = 0.0;
    for (double t : seconds)
    {
        total += t;
        worst = std::max (worst, t);
    }
    const double k = 100.0 / periodSeconds;
    s.meanPct = k * total / (double) seconds.size();
    s.p50Pct = k * percentileOf (seconds, 0.50);
    s.p99Pct = k * percentileOf (seconds, 0.99);
    s.p999Pct = k * percentileOf (seconds, 0.999);
    s.maxPct = k * worst;
    return s;
}

/**
    Smallest measured block size whose p99 block time stays within
    `p99BudgetPct` of the period (headroom for the rest of the chain, other
    apps and OS jitter) and whose p99.9 block time stays under 100 % (an
    algorithmic burst that recurs even once in a thousand blocks would drop
    out several times a minute). The single maximum is reported but not used:
    the measurement runs on a normal-priority thread, so one OS preemption
    can produce a lone outlier that the MMCSS audio thread wouldn't see.
    Returns 0 if no measured size qualifies. Only measured sizes are ever
    recommended: no extrapolation.
*/
inline int recommendMinBlockSize (std::vector<BlockTimeStats> stats, double p99BudgetPct = 50.0)
{
    std::sort (stats.begin(), stats.end(), [] (const auto& a, const auto& b) { return a.blockSize < b.blockSize; });
    for (const auto& s : stats)
        if (s.blocks > 0 && s.p99Pct <= p99BudgetPct && s.p999Pct < 100.0)
            return s.blockSize;
    return 0;
}

} // namespace vc
