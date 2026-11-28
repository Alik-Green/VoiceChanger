#pragma once

#include <string>
#include <vector>

namespace vc {

/**
    Order in which audio device types ("Device mode") are tried on first launch.

    The JUCE 8 WASAPI backend exposes each mode as a separate device type:
      "Windows Audio (Exclusive Mode)"    - exclusive, bypasses the Windows mixer
      "Windows Audio (Low Latency Mode)"  - shared, IAudioClient3 small periods
      "Windows Audio"                     - shared, ~10 ms engine period

    Latency first: exclusive usually gives the lowest latency but locks the
    device away from other apps; low-latency shared is next; plain shared is the
    always-available fallback. Real-device behaviour is UNTESTED in CI.
*/
struct DeviceModePolicy
{
    static constexpr const char* exclusive  = "Windows Audio (Exclusive Mode)";
    static constexpr const char* lowLatency = "Windows Audio (Low Latency Mode)";
    static constexpr const char* shared     = "Windows Audio";

    static std::vector<std::string> preferenceOrder()
    {
        return { exclusive, lowLatency, shared };
    }

    /** Preference order filtered to what is available, followed by any other
        available types (e.g. DirectSound, ALSA) as last resorts. */
    static std::vector<std::string> candidates (const std::vector<std::string>& available)
    {
        std::vector<std::string> out;
        auto contains = [] (const std::vector<std::string>& v, const std::string& s)
        {
            for (const auto& x : v)
                if (x == s)
                    return true;
            return false;
        };

        for (const auto& t : preferenceOrder())
            if (contains (available, t))
                out.push_back (t);

        for (const auto& t : available)
            if (! contains (out, t))
                out.push_back (t);

        return out;
    }

    /** Heuristic: is this output device name a known virtual cable? */
    static bool looksLikeVirtualCable (const std::string& name)
    {
        for (const char* key : { "CABLE Input", "VB-Audio", "Voicemeeter", "VoiceMeeter" })
            if (name.find (key) != std::string::npos)
                return true;
        return false;
    }
};

} // namespace vc
