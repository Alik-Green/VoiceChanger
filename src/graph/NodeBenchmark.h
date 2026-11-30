#pragma once

#include "core/BlockTimeStats.h"
#include "graph/IAudioNode.h"

#include <atomic>

namespace vc {

/**
    Times `node.process()` block by block on a voice-like stereo signal
    (180 Hz tone + noise), after a 0.25 s warm-up. Prepares the node. NOT
    real-time safe (allocates); run it on a background thread or in vc_bench.
    `cancel` (optional) stops early; the stats then cover the blocks so far.
*/
BlockTimeStats benchmarkNode (IAudioNode& node, double sampleRate, int blockSize, double seconds,
                              const std::atomic<bool>* cancel = nullptr);

} // namespace vc
