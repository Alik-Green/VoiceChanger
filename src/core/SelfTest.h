#pragma once

#include <string>

namespace vc {

/** Result of the offline headless self-test (VoiceChanger.exe --selftest). */
struct SelfTestResult
{
    bool passed = false;
    int checksRun = 0;
    int checksFailed = 0;
    std::string report; // human-readable, multi-line
};

/**
    Offline self-test. No window, no audio device, no file I/O.

    Feeds generated audio (sweep + noise + impulses) through the live
    processing path for several seconds of simulated blocks at several block
    sizes and sample rates, and checks:
      - no NaN / inf in the output
      - Bypass (Tier A passthrough) is bit-exact
      - reported latency == measured latency (impulse and cross-correlation)
      - mute ramps are click-free and settle to silence
    It also runs the Stage 1 node graph (bit-exact with EQ off, finite and
    zero-latency with every EQ band on, live plan swap). The soundboard check
    is reported as SKIP until Phase 5.
*/
SelfTestResult runOfflineSelfTest();

} // namespace vc
