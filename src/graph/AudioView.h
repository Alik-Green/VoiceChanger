#pragma once

#include <cstring>

namespace vc {

/** Number of channels every graph buffer carries (Stage 1: stereo). */
inline constexpr int kGraphChannels = 2;

/**
    Non-owning view of a multi-channel audio block inside the graph.

    Views never own memory. The compiled plan points them at its own
    pre-allocated buffers (or, for the final buffer, at the device output), so
    passing views around never allocates. In-place nodes receive an input and
    an output view that point at the same channel data.

    `silent` is a hint: when true, every sample in the view is zero. Sources
    (soundboard) set it so consumers (mixer) can skip work and keep Tier A
    bit-exact.
*/
struct AudioView
{
    float* const* channels = nullptr;
    int numChannels = 0;
    int numSamples = 0;
    bool silent = false;
    /** False for an input port with no wire (the plan clears it). Control
        inputs use it to fall back to the node's own setting. */
    bool connected = true;

    float* channel (int c) const noexcept { return channels[c]; }

    /** REAL-TIME SAFE */
    void clear (int n) noexcept
    {
        for (int c = 0; c < numChannels; ++c)
            std::memset (channels[c], 0, sizeof (float) * (size_t) n);
        silent = true;
    }

    /** REAL-TIME SAFE. Copies `n` samples of `src` into this view (skips aliasing channels). */
    void copyFrom (const AudioView& src, int n) noexcept
    {
        for (int c = 0; c < numChannels; ++c)
        {
            const float* s = src.channels[c < src.numChannels ? c : src.numChannels - 1];
            if (s != channels[c])
                std::memcpy (channels[c], s, sizeof (float) * (size_t) n);
        }
        silent = src.silent;
    }
};

} // namespace vc
