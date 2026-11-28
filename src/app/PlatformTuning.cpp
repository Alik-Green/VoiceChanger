#include "PlatformTuning.h"

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace vc::platform {

#if defined(_WIN32)

namespace {

// Local mirrors of the SDK definitions so this compiles regardless of the
// _WIN32_WINNT level JUCE selects. Values are from processthreadsapi.h.
constexpr int kProcessPowerThrottling = 4;                     // PROCESS_INFORMATION_CLASS::ProcessPowerThrottling
constexpr ULONG kPowerThrottlingCurrentVersion = 1;            // PROCESS_POWER_THROTTLING_CURRENT_VERSION
constexpr ULONG kThrottleExecutionSpeed = 0x1;                 // PROCESS_POWER_THROTTLING_EXECUTION_SPEED
constexpr ULONG kThrottleIgnoreTimerResolution = 0x4;          // PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION

struct PowerThrottlingState
{
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};

using SetProcessInformationFn = BOOL (WINAPI*) (HANDLE, int, LPVOID, DWORD);

} // namespace

std::string disablePowerThrottling()
{
    auto* kernel = GetModuleHandleW (L"kernel32.dll");
    auto fn = kernel != nullptr
                ? reinterpret_cast<SetProcessInformationFn> (
                      reinterpret_cast<void*> (GetProcAddress (kernel, "SetProcessInformation")))
                : nullptr;

    if (fn == nullptr)
        return "Power throttling opt-out: not available on this Windows version";

    // ControlMask bit set + StateMask bit clear = "never throttle this".
    PowerThrottlingState state { kPowerThrottlingCurrentVersion,
                                 kThrottleExecutionSpeed | kThrottleIgnoreTimerResolution,
                                 0 };

    if (fn (GetCurrentProcess(), kProcessPowerThrottling, &state, sizeof (state)))
        return "Power throttling (EcoQoS) disabled for this process";

    // Older Windows 10 builds reject the timer-resolution flag; retry without it.
    state.ControlMask = kThrottleExecutionSpeed;
    if (fn (GetCurrentProcess(), kProcessPowerThrottling, &state, sizeof (state)))
        return "Power throttling (EcoQoS) disabled for this process (execution speed only)";

    return "Power throttling opt-out FAILED (error " + std::to_string (GetLastError()) + ")";
}

#else

std::string disablePowerThrottling()
{
    return "Power throttling opt-out: Windows only (no-op on this platform)";
}

#endif

} // namespace vc::platform
