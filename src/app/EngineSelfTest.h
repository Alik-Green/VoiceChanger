#pragma once

#include <string>

namespace vc {

/**
    --engine-selftest: runs the real AudioEngine + JUCE AudioDeviceManager
    against simulated Windows device types (no audio hardware, no real settings
    touched). Replays field reports such as v0.1.0-alpha.3's silent mic
    (Low Latency Mode can't open the headset mic, saved output empty), mic
    re-selection, device-mode switch timing, unplug/replug of a wireless
    headset, and an output that won't open.

    Message thread (needs a running JUCE message loop). Takes ~25 s.
*/
struct EngineSelfTestResult
{
    bool passed = false;
    std::string report;
};

EngineSelfTestResult runEngineSelfTest();

} // namespace vc
