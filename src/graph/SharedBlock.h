#pragma once

#include <array>
#include <string>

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

/** The audio of every SOURCE for this block (D38): the input channels
    ("in_1" = the main microphone .. "in_8"), Master and the app channels
    ("app_2" .. "app_8"), each after its channel volume. A Microphone /
    Channel node reads the slot of the channel it is set to (sourceSlotOf).
    Slot 0 also reaches the graph as its device input. */
struct InputChannelTable
{
    static constexpr int kMaxInputs = 8;        // in_1 .. in_8
    static constexpr int kMaxAppChannels = 8;   // master, app_2 .. app_8
    static constexpr int kMaxChannels = kMaxInputs + kMaxAppChannels;
    static constexpr int kMasterSlot = kMaxInputs;
    struct Slot
    {
        const float* const* channels = nullptr;
        int numChannels = 0;
        int numSamples = 0;
        bool valid = false;
    };
    std::array<Slot, kMaxChannels> slots {};
};

/** Source id of the soundboard (D41): a fixed input of the main graph that
    carries every soundboard sound (the pads and unwired Play Sound nodes).
    It isn't a Mixer channel, so it has no slot (sourceSlotOf gives -1). */
inline constexpr const char* kSoundboardSourceId = "soundboard";

/** "in_3" -> 2, "master" -> 8, "app_2" -> 9; "" -> 0 (the graph's own input);
    -1 for anything else. */
int sourceSlotOf (const std::string& id) noexcept;
/** The inverse: 0 -> "in_1", 8 -> "master", 9 -> "app_2". */
std::string sourceIdOf (int slot);

/** Where Output nodes write (D38): one stereo buffer per output ("out_1" =
    the main device .. "out_8"). The engine points `channels` at its buffers
    before running the graph and resets `written`; the first Output node for
    an output copies, later ones add (several nodes / wires into one output
    are summed). Not written = silence. */
struct OutputTable
{
    static constexpr int kMaxOutputs = 8;
    struct Slot
    {
        float* channels[2] {};
        int numSamples = 0;
        bool valid = false;
        bool written = false;
    };
    std::array<Slot, kMaxOutputs> slots {};
};

/** "out_2" -> 1; "" -> 0 (the main output); -1 for anything else. */
int outputSlotOf (const std::string& id) noexcept;
std::string outputIdOf (int slot);

} // namespace vc
