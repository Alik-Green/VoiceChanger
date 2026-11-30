#pragma once

#include <cstdint>

namespace vc {

/**
    Decides whether the microphone is actually delivering audio, so the UI can
    explain silent-mic problems instead of showing a flat meter.

    Message thread only. Feed it ~2-10 times a second with the peak since the
    previous call (from LevelMeter::readHealthAndReset), the number of input
    channels the device callback received, and the callback counter.

    "Digital silence" (every sample exactly 0) almost always means the input is
    blocked (Windows microphone privacy setting), a virtual/disconnected device,
    or a muted hardware switch - a real microphone always has some noise.
*/
class InputHealth
{
public:
    enum class State
    {
        unknown,          // not enough time since (re)open
        ok,
        noInputDevice,    // no input device selected / opened
        noCallbacks,      // device open but the audio callback isn't running
        digitalSilence,   // input open, callbacks running, every sample is 0
    };

    static constexpr double graceSeconds = 3.0;
    static constexpr float silenceThreshold = 1.0e-7f;   // ~ -140 dBFS

    /** Call when the device is (re)opened or the input changes. */
    void reset (double now) noexcept
    {
        openedAt = now;
        lastSignalAt = now;
        lastCallbackCount = 0;
        lastCallbackAt = now;
        state = State::unknown;
        everHadSignal = false;
    }

    State update (double now, bool deviceOpen, int inputChannels, float peak, std::uint32_t callbackCount) noexcept
    {
        if (callbackCount != lastCallbackCount)
        {
            lastCallbackCount = callbackCount;
            lastCallbackAt = now;
        }
        if (peak > silenceThreshold)
        {
            lastSignalAt = now;
            everHadSignal = true;
        }

        if (! deviceOpen || inputChannels <= 0)
            state = (now - openedAt >= 0.5) ? State::noInputDevice : State::unknown;
        else if (now - openedAt < graceSeconds)
            state = State::unknown;
        else if (now - lastCallbackAt >= graceSeconds)
            state = State::noCallbacks;
        else if (now - lastSignalAt >= graceSeconds)
            state = State::digitalSilence;
        else
            state = State::ok;
        return state;
    }

    State getState() const noexcept { return state; }

    /** User-facing explanation of a state (Windows wording). `isProblem` = show a banner. */
    struct Advice
    {
        const char* title;
        const char* detail;
        bool isProblem;
    };

    static Advice advise (State s, bool inputLooksLikeLoopback) noexcept
    {
        switch (s)
        {
            case State::ok:
                return { "Microphone signal OK", "", false };
            case State::noInputDevice:
                return { "No microphone selected",
                         "Choose your microphone in the Microphone row (or Settings > Audio). If the list is empty, check that "
                         "the mic is plugged in and enabled in Windows Sound settings.", true };
            case State::noCallbacks:
                return { "The audio device stopped responding",
                         "Another app may have exclusive control of it, or it was unplugged. Try another Device mode in "
                         "Settings > Audio (Windows Audio is the most compatible).", true };
            case State::digitalSilence:
                if (inputLooksLikeLoopback)
                    return { "The selected input is not a microphone",
                             "It looks like a virtual cable or Stereo Mix, which is silent unless something plays into it. "
                             "Choose your real microphone in the Microphone row.", true };
                return { "The microphone is sending pure silence",
                         "Windows is usually blocking it: open Settings > Privacy & security > Microphone and turn on "
                         "\"Let desktop apps access your microphone\". Also check any mute switch on the mic or headset, "
                         "and that the right microphone is selected.", true };
            case State::unknown:
                break;
        }
        return { "Checking microphone...", "", false };
    }
    bool hasEverHadSignal() const noexcept { return everHadSignal; }

private:
    double openedAt = 0.0, lastSignalAt = 0.0, lastCallbackAt = 0.0;
    std::uint32_t lastCallbackCount = 0;
    State state = State::unknown;
    bool everHadSignal = false;
};

} // namespace vc
