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
        for (const char* key : { "CABLE Input", "CABLE Output", "VB-Audio", "Voicemeeter", "VoiceMeeter" })
            if (name.find (key) != std::string::npos)
                return true;
        return false;
    }

    /** Loopback-style inputs that carry no microphone signal. */
    static bool looksLikeLoopbackInput (const std::string& name)
    {
        for (const char* key : { "Stereo Mix", "Stereomix", "What U Hear", "Wave Out Mix", "Loopback" })
            if (name.find (key) != std::string::npos)
                return true;
        return looksLikeVirtualCable (name);
    }

    /** First-launch microphone choice: the system default unless it is a
        virtual cable / loopback device (those are silent or echo the output),
        then the first real-looking input, then the default anyway. -1 if none. */
    static int chooseDefaultInput (const std::vector<std::string>& names, int systemDefault)
    {
        if (names.empty())
            return -1;
        const int def = (systemDefault >= 0 && systemDefault < (int) names.size()) ? systemDefault : 0;
        if (! looksLikeLoopbackInput (names[(size_t) def]))
            return def;
        for (size_t i = 0; i < names.size(); ++i)
            if (! looksLikeLoopbackInput (names[i]))
                return (int) i;
        return def;
    }
};

} // namespace vc
