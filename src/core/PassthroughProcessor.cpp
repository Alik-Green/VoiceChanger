#include "PassthroughProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vc {

void PassthroughProcessor::prepare (double newSampleRate, int newMaxBlockSize) noexcept
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
    maxBlockSize = std::max (1, newMaxBlockSize);
    rampLengthSamples = std::max (1, (int) std::lround (sampleRate * defaultRampMs / 1000.0));
    reset();
}

void PassthroughProcessor::reset() noexcept
{
    currentGain = muteRequested.load (std::memory_order_relaxed) ? 0.0f : 1.0f;
}

void PassthroughProcessor::copyChannels (const float* const* input, int numIn,
                                         float* const* output, int numOut, int numSamples) noexcept
{
    const auto bytes = sizeof (float) * (size_t) numSamples;

    for (int ch = 0; ch < numOut; ++ch)
    {
        float* dst = output[ch];
        if (dst == nullptr)
            continue;

        const float* src = nullptr;
        if (numIn == 1)
            src = input[0];
        else if (ch < numIn)
            src = input[ch];

        if (src == nullptr)
            std::memset (dst, 0, bytes);
        else if (src != dst)
            std::memcpy (dst, src, bytes);   // bit-exact
    }
}

void PassthroughProcessor::process (const float* const* input, int numInputChannels,
                                    float* const* output, int numOutputChannels,
                                    int numSamples) noexcept
{
    // REAL-TIME CRITICAL
    if (numSamples <= 0 || output == nullptr || numOutputChannels <= 0)
        return;

    if (input == nullptr)
        numInputChannels = 0;

    const float target = muteRequested.load (std::memory_order_relaxed) ? 0.0f : 1.0f;

    if (currentGain == target)
    {
        if (target == 0.0f || numInputChannels == 0)
        {
            for (int ch = 0; ch < numOutputChannels; ++ch)
                if (output[ch] != nullptr)
                    std::memset (output[ch], 0, sizeof (float) * (size_t) numSamples);
            return;
        }

        copyChannels (input, numInputChannels, output, numOutputChannels, numSamples);
        return;
    }

    // Ramping: copy then apply a linear gain ramp in place.
    if (numInputChannels > 0)
        copyChannels (input, numInputChannels, output, numOutputChannels, numSamples);
    else
        for (int ch = 0; ch < numOutputChannels; ++ch)
            if (output[ch] != nullptr)
                std::memset (output[ch], 0, sizeof (float) * (size_t) numSamples);

    const float step = 1.0f / (float) rampLengthSamples;
    const float startGain = currentGain;
    float g = startGain;

    for (int ch = 0; ch < numOutputChannels; ++ch)
    {
        float* dst = output[ch];
        if (dst == nullptr)
            continue;

        g = startGain;
        for (int i = 0; i < numSamples; ++i)
        {
            if (g < target)      g = std::min (target, g + step);
            else if (g > target) g = std::max (target, g - step);
            dst[i] *= g;
        }
    }

    currentGain = g;
}

} // namespace vc
