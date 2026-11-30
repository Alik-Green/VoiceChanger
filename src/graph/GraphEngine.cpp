#include "GraphEngine.h"

#include <cstring>

namespace vc {

GraphEngine::~GraphEngine()
{
    // The device must be stopped before the engine is destroyed.
    collectGarbage();
    delete pending.exchange (nullptr);
    delete active;
}

void GraphEngine::submit (std::unique_ptr<CompiledPlan> plan)
{
    collectGarbage();
    latest = plan.get();
    // If a previous pending plan was never picked up, the audio thread never
    // saw it, so it is safe to delete here.
    delete pending.exchange (plan.release(), std::memory_order_acq_rel);
}

void GraphEngine::installWhileStopped (std::unique_ptr<CompiledPlan> plan)
{
    collectGarbage();
    delete pending.exchange (nullptr);
    delete active;
    active = plan.release();
    latest = active;
}

void GraphEngine::collectGarbage()
{
    CompiledPlan* p = nullptr;
    while (retired.pop (p))
        delete p;
}

void GraphEngine::process (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    if (! retired.isFull())
    {
        if (auto* next = pending.exchange (nullptr, std::memory_order_acq_rel))
        {
            if (active != nullptr)
                retired.push (active);
            active = next;
        }
    }

    if (active != nullptr)
    {
        const int maxBlock = active->getMaxBlockSize();
        if (numSamples <= maxBlock)
        {
            active->process (in, numIn, out, numOut, numSamples);
            return;
        }

        // Oversized callback: run in chunks with offset channel pointers.
        constexpr int maxCh = 64;
        const float* inChunk[maxCh];
        float* outChunk[maxCh];
        const int ni = numIn < maxCh ? numIn : maxCh;
        const int no = numOut < maxCh ? numOut : maxCh;
        for (int pos = 0; pos < numSamples; pos += maxBlock)
        {
            const int n = numSamples - pos < maxBlock ? numSamples - pos : maxBlock;
            for (int c = 0; c < ni; ++c)
                inChunk[c] = in != nullptr && in[c] != nullptr ? in[c] + pos : nullptr;
            for (int c = 0; c < no; ++c)
                outChunk[c] = out != nullptr && out[c] != nullptr ? out[c] + pos : nullptr;
            active->process (in != nullptr ? inChunk : nullptr, ni, out != nullptr ? outChunk : nullptr, no, n);
        }
        return;
    }

    for (int c = 0; c < numOut; ++c)
        if (out != nullptr && out[c] != nullptr)
            std::memset (out[c], 0, sizeof (float) * (size_t) numSamples);
}

} // namespace vc
