#pragma once

#include <array>

namespace vc {

/**
    Audio that several channel graphs share within ONE device block (D30).
    The engine fills these at the start of each block on the audio thread and
    the nodes read them in the same callback, so no synchronisation is needed.
    Without an engine (tests, probes) the pointers in NodeContext are null and
    nodes fall back to their single-graph behaviour.
*/

/** The soundboard mix (bus 0), rendered once per block and read by every
    Soundboard node of every output graph (each render() would otherwise
    advance the soundboard's voices again). */
struct SoundboardMix
{
    const float* left = nullptr;
    const float* right = nullptr;
    int numSamples = 0;
    bool silent = true;
    bool valid = false;   // false: no engine block (nodes render the soundboard themselves)
};

/** The processed audio of each input channel for this block; a Microphone
    node set to input channel k (> 1) reads slot k - 1. Slot 0 (the main input
    channel) also reaches every graph as its device input. */
struct InputChannelTable
{
    static constexpr int kMaxChannels = 8;
    struct Slot
    {
        const float* const* channels = nullptr;
        int numChannels = 0;
        int numSamples = 0;
        bool valid = false;
    };
    std::array<Slot, kMaxChannels> slots {};
};

} // namespace vc
