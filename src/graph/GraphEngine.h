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

private:
    CompiledPlan* active = nullptr;                    // audio thread owns while running
    std::atomic<CompiledPlan*> pending { nullptr };
    SpscQueue<CompiledPlan*, 16> retired;
    CompiledPlan* latest = nullptr;                    // message thread view
};

} // namespace vc
