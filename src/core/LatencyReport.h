#pragma once

#include "DeviceOpenPlanner.h"
#include "DeviceProbe.h"

#include <juce_core/juce_core.h>

#include <string>
#include <vector>

namespace vc {

/**
    Everything behind "Why this latency?" (Devices page, "Copy report",
    `VoiceChanger.exe --diagnostics`). Plain data so it can be built from the
    live engine or, in --diagnostics, from the probe alone (no stream).
*/
struct LatencyReportData
{
    std::string context;                 // "live" or "diagnostics (no stream opened)"
    std::string appVersion;

    // Preference (what the user asked for)
    std::string preferredMode;           // "auto" or a type name
    double preferredRate = 0.0;          // 0 = Auto
    double maxAutoRate = 96000.0;
    int preferredBuffer = 0;             // 0 = auto
    std::string input, output;           // chosen devices

    // Plan + outcome
    OpenPlan plan;
    bool streamOpen = false;
    std::string actualMode, actualInput, actualOutput;
    double requestedRate = 0.0, actualRate = 0.0;
    int requestedBuffer = 0, actualBuffer = 0;
    int driverInputLatency = -1, driverOutputLatency = -1;   // samples, REPORTED BY THE DRIVER; -1 = n/a
    int appLatency = 0;                  // samples, the graph's algorithmic latency
    bool fallback = false;
    std::string outcomeSummary;
    std::vector<std::string> failures;   // JUCE error strings per failed attempt

    ProbeReport probe;
};

/** Human-readable report (English, plain text, ~80 columns). */
std::string latencyReportText (const LatencyReportData& data);

/** The same content as JSON ("schemaVersion": 1). */
juce::var latencyReportJson (const LatencyReportData& data);

} // namespace vc
