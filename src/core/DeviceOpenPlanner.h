#pragma once

#include "DeviceModePolicy.h"
#include "DeviceProbe.h"

#include <string>
#include <vector>

namespace vc {

/** The user's device preference in plain types (see DeviceSettings). */
struct DevicePreference
{
    std::string mode = "auto";       // "auto" or a device type name
    std::string input, output;       // resolved names (missing devices already substituted)
    double sampleRate = 0.0;         // 0 = Auto (device rate)
    double maxAutoRate = 96000.0;
    int bufferSize = 0;              // 0 = device default / tuner

    bool isAutoMode() const { return mode.empty() || mode == "auto"; }
    bool isAutoRate() const { return sampleRate <= 0.0; }
};

/**
    Which sample rate to run at, and whether the lowest-latency shared mode
    (WASAPI "Low Latency Mode", IAudioClient3) can work at it.

    JUCE's WASAPI device runs input and output at ONE rate, and Low Latency
    Mode only opens at each endpoint's own Windows mix-format rate (no
    conversion). So:
      - both endpoints at the same native rate (<= cap) -> that rate, Low Latency possible;
      - rates differ, or a native rate is above the cap -> a rate one side
        runs natively; Low Latency is skipped and plain "Windows Audio" opens,
        where WINDOWS converts the other side. This is reported, never silent.
*/
struct RateDecision
{
    double rate = 48000.0;           // rate to request
    bool automatic = true;           // Auto rate in effect (else the user's explicit rate)
    bool probeUsable = false;        // both selected endpoints were found and their mix format read
    bool nativeMatch = false;        // both endpoints run natively at `rate`
    bool tryLowLatency = true;       // worth trying Low Latency Mode (false = it can't open at `rate`)
    double inputNative = 0.0, outputNative = 0.0;   // 0 = unknown
    std::string oddDevice;           // the endpoint that doesn't match (empty if none / unknown)
    std::string explanation;         // plain language: what was chosen and why
    std::string fix;                 // the Windows setting that would allow Low Latency at `rate` ("" if none needed)
};

RateDecision decideRate (const DevicePreference& pref, const ProbeReport& probe);

/** One concrete open attempt, in order. */
struct PlannedAttempt
{
    std::string type, input, output;
    double rate = 0.0;
    int bufferSize = 0;
    std::string why;                 // "preferred", "fallback: ..."
};

struct OpenPlan
{
    RateDecision rate;
    std::string preferredType;       // the mode the preference asks for (first choice)
    std::vector<PlannedAttempt> attempts;
    std::vector<std::string> notes;  // e.g. "Low Latency Mode skipped: ..."
};

/**
    Ordered attempts for opening the preference. Pure function (unit-tested).
    `availableTypes`: the device types this build exposes, in any order.
    `defaultOutput`: the system default output (last-resort output substitute).
*/
OpenPlan planOpen (const DevicePreference& pref, const ProbeReport& probe,
                   const std::vector<std::string>& availableTypes, const std::string& defaultOutput);

/** Outcome of executing a plan: what opened, and why it differs from the preference. */
struct OpenOutcome
{
    bool opened = false;
    PlannedAttempt openedAttempt;
    bool fallback = false;           // mode, rate or output differs from the preference's first choice
    std::vector<std::string> failures;   // "<type> @ <rate>: <JUCE error>" for each failed attempt
    std::string summary;             // one plain-language line for the status bar / tooltip
};

/** Builds the outcome after attempts ran. `failures` are the errors of the
    attempts before `openedIndex` (or all of them if nothing opened, index -1). */
OpenOutcome describeOutcome (const OpenPlan& plan, int openedIndex, const std::vector<std::string>& failures);

std::string formatRate (double hz);

} // namespace vc
