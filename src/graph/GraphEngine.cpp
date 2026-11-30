#include "GraphEngine.h"

#include <algorithm>
#include <cmath>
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
    fadeInDone = -1;
    fadeOutDone = 0;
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
    const int fadeLen = fadeSamples.load (std::memory_order_relaxed);
    bool fadeOutThenSwap = false;
    if (pending.load (std::memory_order_acquire) != nullptr)
    {
        if (active == nullptr)
        {
            active = pending.exchange (nullptr, std::memory_order_acq_rel);
            swaps.fetch_add (1, std::memory_order_relaxed);   // first plan: nothing to fade from
        }
        else
        {
            fadeOutThenSwap = true;   // the old plan keeps playing, fading out
        }
    }

    runActive (in, numIn, out, numOut, numSamples);
    if (out == nullptr)
        numOut = 0;

    // Fail-safe: never hand NaN / Inf to the device.
    bool finite = true;
    for (int c = 0; c < numOut && finite; ++c)
        if (const float* ch = out[c])
            for (int i = 0; i < numSamples; ++i)
                if (! std::isfinite (ch[i]))
                {
                    finite = false;
                    break;
                }
    if (! finite)
    {
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                std::memset (out[c], 0, sizeof (float) * (size_t) numSamples);
        invalidBlocks.fetch_add (1, std::memory_order_relaxed);
    }

    if (fadeOutThenSwap)
    {
        // Gain goes 1 -> 0 over fadeLen samples counted across blocks; the
        // swap happens at the end of the block in which it reaches 0.
        const int remaining = std::max (0, fadeLen - fadeOutDone);
        for (int c = 0; c < numOut; ++c)
            if (float* ch = out[c])
                for (int i = 0; i < numSamples; ++i)
                    ch[i] *= i < remaining ? (float) (remaining - 1 - i) / (float) fadeLen : 0.0f;
        fadeOutDone += numSamples;
        if (fadeOutDone >= fadeLen && ! retired.isFull())   // else: hold silence until GC frees a slot
            if (auto* next = pending.exchange (nullptr, std::memory_order_acq_rel))
            {
                retired.push (active);
                active = next;
                swaps.fetch_add (1, std::memory_order_relaxed);
                fadeInDone = 0;
                fadeOutDone = 0;
            }
        return;
    }
    fadeOutDone = 0;

    if (fadeInDone >= 0)
    {
        const int len = std::min (numSamples, fadeLen - fadeInDone);
        for (int c = 0; c < numOut; ++c)
            if (float* ch = out[c])
                for (int i = 0; i < len; ++i)
                    ch[i] *= (float) (fadeInDone + i) / (float) fadeLen;
        fadeInDone += len;
        if (fadeInDone >= fadeLen)
            fadeInDone = -1;
    }
}

void GraphEngine::runActive (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    if (active != nullptr)
    {
        const int maxBlock = active->getMaxBlockSize();
        if (maxBlock <= 0)   // never prepared: silence (below)
        {
            for (int c = 0; c < numOut; ++c)
                if (out != nullptr && out[c] != nullptr)
                    std::memset (out[c], 0, sizeof (float) * (size_t) numSamples);
            return;
        }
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
