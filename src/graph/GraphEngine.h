#pragma once

#include "CompiledPlan.h"
#include "SpscQueue.h"

#include <atomic>
#include <memory>

namespace vc {

/**
    Runs the current CompiledPlan on the audio thread and swaps plans safely.

    - Message thread builds a plan and calls submit(). The plan pointer is
      handed over with an atomic exchange; the audio thread picks it up at the
      start of its next block. No locks, no allocation on the audio thread.
    - The plan it replaced is pushed to a lock-free "retired" queue and freed
      by collectGarbage() on the message thread (never on the audio thread).
    - installWhileStopped() replaces the plan directly; only call it when the
      device is not running (e.g. from audioDeviceAboutToStart / tests).
    - Swaps are click-free: the old plan keeps running with its output faded
      out over `fadeSamples` (across blocks if needed), then the new plan fades in over
      the first `fadeSamples` (a ~2 x 3 ms dip). A true crossfade would have to
      run nodes shared by both plans twice per block and corrupt their state;
      this way every node is processed exactly once per block and keeps its
      state (filters, delay tails) across the swap.
    - Fail-safe: a block containing NaN or Inf is replaced by silence and
      counted (never passed to the device).
*/
class GraphEngine
{
public:
    GraphEngine() = default;
    ~GraphEngine();

    GraphEngine (const GraphEngine&) = delete;
    GraphEngine& operator= (const GraphEngine&) = delete;

    /** Message thread. */
    void submit (std::unique_ptr<CompiledPlan> plan);

    /** Message thread, audio NOT running. */
    void installWhileStopped (std::unique_ptr<CompiledPlan> plan);

    /** Message thread: frees retired plans. Call regularly (UI timer). */
    void collectGarbage();

    /** REAL-TIME CRITICAL. Outputs silence if there is no plan. */
    void process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept;

    /** Message thread: the most recently submitted plan (for latency queries). */
    const CompiledPlan* getLatestPlan() const noexcept { return latest; }

    /** Fade length for plan swaps (message thread, any time; ~3 ms at the device rate). */
    void setSwapFadeSamples (int n) noexcept { fadeSamples.store (n < 1 ? 1 : n, std::memory_order_relaxed); }
    int getSwapFadeSamples() const noexcept { return fadeSamples.load (std::memory_order_relaxed); }
    /** Plans the audio thread has switched to (tests / diagnostics). */
    int getSwapCount() const noexcept { return swaps.load (std::memory_order_relaxed); }
    /** Blocks muted because they contained NaN / Inf. */
    int getInvalidBlockCount() const noexcept { return invalidBlocks.load (std::memory_order_relaxed); }

private:
    CompiledPlan* active = nullptr;                    // audio thread owns while running
    std::atomic<CompiledPlan*> pending { nullptr };
    SpscQueue<CompiledPlan*, 16> retired;
    CompiledPlan* latest = nullptr;                    // message thread view
    void runActive (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept;
    int fadeInDone = -1;                               // audio thread; -1 = no fade-in running
    int fadeOutDone = 0;                               // audio thread; samples of the old plan faded so far
    std::atomic<int> fadeSamples { 144 };
    std::atomic<int> swaps { 0 }, invalidBlocks { 0 };
};

} // namespace vc
