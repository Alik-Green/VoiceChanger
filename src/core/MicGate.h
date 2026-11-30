#pragma once

#include <algorithm>
#include <atomic>
#include <vector>

namespace vc {

/**
    Push-to-talk gate on the microphone input, before the graph.

    - setOpen() from any thread (atomic); the audio thread ramps the gain
      (5 ms up, 10 ms down: no clicks, the first syllable isn't swallowed).
    - While fully open, process() returns the device's own input pointers:
      bit-exact, zero cost, so the passthrough tests and Tier A are unchanged.
    - Otherwise it writes gated copies into buffers allocated by prepare()
      (never on the audio thread). Channels beyond the prepared count are
      passed as nullptr (= silence to the graph).
    - The input meter is fed before the gate, so the mic still shows its level
      while push-to-talk is released. Soundboard sounds are not gated (they
      enter the graph after it).
*/
class MicGate
{
public:
    /** Message thread, audio NOT running (audioDeviceAboutToStart). */
    void prepare (double sampleRate, int maxBlockSize, int maxChannels)
    {
        capacity = std::max (1, maxBlockSize);
        scratch.assign ((size_t) std::max (1, maxChannels), std::vector<float> ((size_t) capacity, 0.0f));
        pointers.assign (scratch.size(), nullptr);
        const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        upStep = (float) (1.0 / (0.005 * sr));
        downStep = (float) (1.0 / (0.010 * sr));
        gain = target.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
        gainOut.store (gain, std::memory_order_relaxed);
    }

    void setOpen (bool shouldBeOpen) noexcept { target.store (shouldBeOpen, std::memory_order_relaxed); }
    bool isOpen() const noexcept { return target.load (std::memory_order_relaxed); }
    /** Audio-thread gain, published for the UI and tests (0..1). */
    float getGain() const noexcept { return gainOut.load (std::memory_order_relaxed); }
    int getCapacity() const noexcept { return capacity; }

    /** REAL-TIME CRITICAL. True while process() would return the input untouched. */
    bool isTransparent() const noexcept { return gain >= 1.0f && target.load (std::memory_order_relaxed); }

    /** REAL-TIME CRITICAL. Gated view of samples [offset, offset + n) of `in`;
        n <= getCapacity(). Returns `in` offset pointers only via the caller
        (check isTransparent() first). `outChannels` = how many of the returned
        pointers are valid. */
    const float* const* process (const float* const* in, int numIn, int offset, int n, int& outChannels) noexcept
    {
        const bool open = target.load (std::memory_order_relaxed);
        const int channels = std::min (numIn, (int) scratch.size());
        outChannels = channels;
        n = std::min (n, capacity);
        float g = gain;
        for (int c = 0; c < channels; ++c)
        {
            const float* src = in != nullptr ? in[c] : nullptr;
            float* dst = scratch[(size_t) c].data();
            g = gain;
            if (src == nullptr)
            {
                std::fill (dst, dst + n, 0.0f);
                for (int i = 0; i < n; ++i)
                    g = step (g, open);
            }
            else
                for (int i = 0; i < n; ++i)
                {
                    g = step (g, open);
                    dst[i] = src[offset + i] * g;
                }
            pointers[(size_t) c] = dst;
        }
        if (channels == 0)
            for (int i = 0; i < n; ++i)
                g = step (g, open);
        gain = g;
        gainOut.store (gain, std::memory_order_relaxed);
        return pointers.data();
    }

private:
    float step (float g, bool open) const noexcept
    {
        return open ? std::min (1.0f, g + upStep) : std::max (0.0f, g - downStep);
    }

    std::atomic<bool> target { true };
    std::atomic<float> gainOut { 1.0f };
    float gain = 1.0f;                  // audio thread
    float upStep = 1.0f / 240.0f, downStep = 1.0f / 480.0f;
    int capacity = 0;
    std::vector<std::vector<float>> scratch;
    std::vector<const float*> pointers;
};

} // namespace vc
