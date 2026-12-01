#pragma once

#include "SpscQueue.h"

#include <cstdint>

namespace vc {

/**
    Trigger events: the control signals that flow along trigger wires
    ("if this happens, then do that", D23).

    A trigger output carries, per audio block, a short list of events. Each
    event has a sample offset inside the block and a value:
      value >= 0.5  -> "on"  (the condition started: a word was heard, the
                              pitch went above the limit, a sound matched)
      value <  0.5  -> "off" (the condition ended)
    Momentary detectors (keyword, sound match) send "on" then "off" a few
    milliseconds later; state detectors (level, pitch, voice activity) send
    "on" when the condition starts and "off" when it ends.

    Everything is fixed-capacity and REAL-TIME SAFE.
*/
struct TriggerEvent
{
    int offset = 0;       // sample inside the block
    float value = 1.0f;   // >= 0.5 on, < 0.5 off
    bool isOn() const noexcept { return value >= 0.5f; }
};

struct EventBuffer
{
    static constexpr int capacity = 32;
    int count = 0;
    TriggerEvent events[capacity];

    void clear() noexcept { count = 0; }
    /** Drops the event when full (32 per block is far more than any detector sends). */
    void push (int offset, float value) noexcept
    {
        if (count < capacity)
            events[count++] = { offset, value };
    }
    /** Inserts keeping the events sorted by offset (after equal offsets). */
    void insert (int offset, float value) noexcept
    {
        if (count >= capacity)
            return;
        int at = count;
        while (at > 0 && events[at - 1].offset > offset)
        {
            events[at] = events[at - 1];
            --at;
        }
        events[at] = { offset, value };
        ++count;
    }
    void pushOn (int offset) noexcept { push (offset, 1.0f); }
    void pushOff (int offset) noexcept { push (offset, 0.0f); }
    /** Appends `other`, keeping the events sorted by offset (stable). */
    void merge (const EventBuffer& other) noexcept
    {
        for (int i = 0; i < other.count && count < capacity; ++i)
        {
            int at = count;
            while (at > 0 && events[at - 1].offset > other.events[i].offset)
            {
                events[at] = events[at - 1];
                --at;
            }
            events[at] = other.events[i];
            ++count;
        }
    }
};

/** Per-step event wiring the executor hands to a node before process().
    Arrays are indexed by PORT (the node's normal port index); entries for
    audio ports are null. A null input pointer = nothing connected. */
struct EventIo
{
    const EventBuffer* const* inputs = nullptr;
    int numInputs = 0;
    EventBuffer* const* outputs = nullptr;
    int numOutputs = 0;
};

/** Something a trigger action asks the APP to do (message thread work:
    soundboard, voices, mute). Pushed by action nodes on the audio thread,
    drained by AudioEngine::tick() (~30 Hz). */
struct AppAction
{
    enum class Type : std::uint8_t { playPad, stopPad, togglePad, stopAllSounds, toggleMute, muteOn, muteOff,
                                     toggleBypass, nextVoice, previousVoice, notify };
    Type type = Type::playPad;
    int arg = 0;              // pad number (1-based) for pad actions
    std::uint32_t source = 0; // hash of the sending node's address (diagnostics)
    char text[64] = {};       // notify: the message (NUL-terminated)
    std::uint32_t bus = 0;    // playPad: soundboard bus (0 = the soundboard mix; else the Play Sound node's own)
};

/** Audio thread -> message thread. Single producer (the audio thread runs
    every action node), single consumer (the UI timer). */
class AppActionQueue
{
public:
    /** REAL-TIME SAFE. False when full (the action is dropped and counted). */
    bool push (const AppAction& a) noexcept
    {
        if (queue.push (a))
            return true;
        dropped.fetch_add (1, std::memory_order_relaxed);
        return false;
    }
    bool pop (AppAction& a) noexcept { return queue.pop (a); }
    int getDropped() const noexcept { return dropped.load (std::memory_order_relaxed); }

private:
    SpscQueue<AppAction, 256> queue;
    std::atomic<int> dropped { 0 };
};

} // namespace vc
