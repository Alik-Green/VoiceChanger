#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace vc {

/**
    Order in which audio device types ("Device mode") are tried on first launch.

    The JUCE 8 WASAPI backend exposes each mode as a separate device type:
      "Windows Audio (Exclusive Mode)"    - exclusive, bypasses the Windows mixer
      "Windows Audio (Low Latency Mode)"  - shared, IAudioClient3 small periods
      "Windows Audio"                     - shared, ~10 ms engine period

    Default (user decision, Stage 2): "fast shared" first - Low Latency Mode
    keeps devices shared with Discord/Sonar/games while allowing small
    periods; plain shared is the fallback (it opens almost anything). Exclusive
    locks the device away from every other app, so it is only tried last and is
    otherwise opt-in. Real-device behaviour is UNTESTED in CI, except the
    user's report that plain shared works on their machine.
*/
struct DeviceModePolicy
{
    static constexpr const char* exclusive  = "Windows Audio (Exclusive Mode)";
    static constexpr const char* lowLatency = "Windows Audio (Low Latency Mode)";
    static constexpr const char* shared     = "Windows Audio";

    static std::vector<std::string> preferenceOrder()
    {
        return { lowLatency, shared, exclusive };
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

    /** One concrete attempt to open a device pair. */
    struct OpenAttempt
    {
        std::string type, input, output;
        bool operator== (const OpenAttempt&) const = default;
    };

    /**
        Ordered attempts for opening the user's choice, most faithful first:
          1. the requested mode with the requested devices;
          2. "Windows Audio" (shared) with the same devices - it converts sample
             rates and shares devices, so it opens almost anything;
          3. shared mode with the default output, if the requested output differs.
        The input is never swapped for another device: picking the user's mic is
        their decision (a silent wrong mic is worse than a clear error).
        `requestedType` that isn't available is skipped. Pure function (tested).
    */
    static std::vector<OpenAttempt> openAttempts (const std::string& requestedType,
                                                  const std::string& input, const std::string& output,
                                                  const std::string& defaultOutput,
                                                  const std::vector<std::string>& availableTypes)
    {
        std::vector<OpenAttempt> result;
        auto has = [&] (const std::string& t)
        {
            return std::find (availableTypes.begin(), availableTypes.end(), t) != availableTypes.end();
        };
        auto add = [&] (const std::string& t, const std::string& out)
        {
            const OpenAttempt a { t, input, out };
            if (has (t) && (! input.empty() || ! out.empty())
                && std::find (result.begin(), result.end(), a) == result.end())
                result.push_back (a);
        };
        add (requestedType, output);
        add (shared, output);
        if (! defaultOutput.empty() && defaultOutput != output)
            add (shared, defaultOutput);
        if (result.empty() && ! availableTypes.empty())
            add (availableTypes.front(), output.empty() ? defaultOutput : output);
        return result;
    }

    /**
        JUCE's AudioDeviceManager can report success while the device is created
        but never opened (e.g. a setup with zero channels). This checks what
        actually happened. Returns "" if the device really runs, else a reason.
    */
    static std::string checkReallyOpen (bool deviceExists, bool isOpen, bool isPlaying, double sampleRate,
                                        bool wantInput, int activeInputs, bool wantOutput, int activeOutputs)
    {
        if (! deviceExists)
            return "no device was created";
        if (! isOpen || sampleRate <= 0.0)
            return "the device was created but not opened";
        if (! isPlaying)
            return "the device opened but did not start";
        if (wantInput && activeInputs <= 0)
            return "the microphone opened with no channels";
        if (wantOutput && activeOutputs <= 0)
            return "the output opened with no channels";
        return {};
    }
};

} // namespace vc
