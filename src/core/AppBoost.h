#pragma once

#include <algorithm>
#include <cmath>

namespace vc {

/**
    Apps played through VoiceChanger (D39). Windows' process loopback records
    an app AFTER its volume in the Windows volume mixer, so a muted app records
    silence. Instead the app is turned DOWN to kTurnDown (-60 dB: inaudible on
    its own device) and the recording is boosted back by 1 / kTurnDown. Windows
    mixes in 32-bit float, so the boosted recording matches the original.

    Safety: a stream that isn't turned down yet (an app that just opened a new
    one, the first moments of a capture) would come out 60 dB too loud. A
    turned-down app can't record louder than kTurnDown x its full scale, so any
    packet above kLoudThreshold means an untouched stream is in the mix: that
    packet and the next `kHoldSeconds` are passed at unity gain and `sawLoud()`
    asks the caller to turn the app down again right away.

    One instance per capture thread; process() is real-time safe.
*/
class AppBoost
{
public:
    static constexpr float kTurnDown = 0.001f;              // the app's Windows volume while captured
    static constexpr float kBoost = 1.0f / kTurnDown;       // gain on its recording
    static constexpr float kLoudThreshold = kTurnDown * 1.5f;
    static constexpr double kHoldSeconds = 0.3;

    void setEnabled (bool on) noexcept { enabled = on; }
    bool isEnabled() const noexcept { return enabled; }

    /** Applies the gain in place to one packet (2 channels) and returns it. */
    float process (float* l, float* r, int n, double sampleRate) noexcept
    {
        if (! enabled || n <= 0)
        {
            hold = 0.0;
            return 1.0f;
        }
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
            peak = std::max (peak, std::max (std::abs (l[i]), std::abs (r[i])));
        const double seconds = sampleRate > 0.0 ? n / sampleRate : 0.0;
        float gain = kBoost;
        if (peak > kLoudThreshold)
        {
            loud = true;
            hold = kHoldSeconds;
            gain = 1.0f;
        }
        else if (hold > 0.0)
        {
            hold -= seconds;
            gain = 1.0f;
        }
        if (gain != 1.0f)
            for (int i = 0; i < n; ++i)
            {
                l[i] *= gain;
                r[i] *= gain;
            }
        return gain;
    }

    /** True once after a packet showed a stream that isn't turned down. */
    bool sawLoud() noexcept
    {
        const bool was = loud;
        loud = false;
        return was;
    }

    /** The volume to give back when the app is released: what it had before
        we turned it down, unless that looks like our own leftover (a crash
        while it was turned down), then full volume. */
    static float volumeToRestore (float savedBefore) noexcept
    {
        return savedBefore > kTurnDown * 2.0f && savedBefore <= 1.0f ? savedBefore : 1.0f;
    }

private:
    bool enabled = false;
    bool loud = false;
    double hold = 0.0;
};

} // namespace vc
