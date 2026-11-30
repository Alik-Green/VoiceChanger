#include "NodeBenchmark.h"

#include <chrono>
#include <cmath>
#include <random>
#include <vector>

namespace vc {

BlockTimeStats benchmarkNode (IAudioNode& node, double sr, int bs, double seconds, const std::atomic<bool>* cancel)
{
    node.prepare (sr, bs);
    std::vector<float> l ((size_t) bs), r ((size_t) bs);
    float* ch[2] = { l.data(), r.data() };
    std::vector<AudioView> in { { ch, 2, bs, false } }, out { { ch, 2, bs, false } };
    std::mt19937 rng (1);
    std::normal_distribution<float> nd (0.0f, 0.1f);

    const int warmBlocks = (int) (0.25 * sr / bs), blocks = std::max (1, (int) (seconds * sr / bs));
    std::vector<double> times;
    times.reserve ((size_t) blocks);
    double phase = 0.0;
    const double step = 2.0 * 3.14159265358979 * 180.0 / sr;
    for (int b = 0; b < warmBlocks + blocks; ++b)
    {
        if (cancel != nullptr && cancel->load (std::memory_order_relaxed))
            break;
        for (int i = 0; i < bs; ++i, phase += step)
            l[(size_t) i] = r[(size_t) i] = 0.3f * (float) std::sin (phase) + nd (rng);
        const auto t0 = std::chrono::steady_clock::now();
        node.process (in, out, bs);
        const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        if (b >= warmBlocks)
            times.push_back (s);
    }
    return computeBlockStats (times, bs, bs / sr);
}

} // namespace vc
