#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>

namespace vc {

/**
    Lock-free peak meter shared between the audio thread (writer) and the UI
    (reader, ~30 fps).

    The audio thread folds each block's absolute peak into an atomic with a
    bounded compare-exchange "fetch max". The UI calls readAndReset() once per
    frame, so no peak between frames is lost. The audio thread never waits on
    the UI.
*/
class LevelMeter
{
public:
    /** REAL-TIME CRITICAL. Measures the peak of up to numChannels channels. */
    void pushBlock (const float* const* channels, int numChannels, int numSamples) noexcept
    {
        float peak = 0.0f;
        if (channels != nullptr)
            for (int ch = 0; ch < numChannels; ++ch)
                if (const float* d = channels[ch])
                    for (int i = 0; i < numSamples; ++i)
                        peak = std::max (peak, std::abs (d[i]));
        pushPeak (peak);
    }

    /** REAL-TIME CRITICAL. */
    void pushPeak (float peak) noexcept
    {
        float prev = peakValue.load (std::memory_order_relaxed);
        // Only one other party (the UI) ever writes, so this loop terminates quickly.
        while (peak > prev
               && ! peakValue.compare_exchange_weak (prev, peak, std::memory_order_relaxed))
        {
        }
        // Second, independent reader (input health check) - one more CAS per block.
        float prev2 = healthPeak.load (std::memory_order_relaxed);
        while (peak > prev2
               && ! healthPeak.compare_exchange_weak (prev2, peak, std::memory_order_relaxed))
        {
        }
    }

    /** Message thread, independent of readAndReset(): peak since the last call. */
    float readHealthAndReset() noexcept { return healthPeak.exchange (0.0f, std::memory_order_relaxed); }

    /** Message thread. Returns the peak since the last call, then resets it. */
    float readAndReset() noexcept { return peakValue.exchange (0.0f, std::memory_order_relaxed); }

    static float toDecibels (float gain, float floorDb = -100.0f) noexcept
    {
        return gain > 0.0f ? std::max (floorDb, 20.0f * std::log10 (gain)) : floorDb;
    }

private:
    std::atomic<float> peakValue { 0.0f };
    std::atomic<float> healthPeak { 0.0f };
};

/** Two LevelMeters (left/right). Mono sources feed both. REAL-TIME SAFE push. */
class StereoLevelMeter
{
public:
    /** REAL-TIME CRITICAL. */
    void pushBlock (const float* const* channels, int numChannels, int numSamples) noexcept
    {
        if (channels == nullptr || numChannels <= 0)
        {
            left.pushPeak (0.0f);
            right.pushPeak (0.0f);
            return;
        }
        left.pushBlock (channels, 1, numSamples);
        right.pushBlock (channels + (numChannels > 1 ? 1 : 0), 1, numSamples);
    }

    LevelMeter left, right;
};

} // namespace vc
