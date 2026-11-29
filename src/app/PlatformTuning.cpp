#include "PlatformTuning.h"

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <dwmapi.h>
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

std::string applyWindowFrameTheme (void* nativeHandle, bool dark, std::uint32_t captionArgb,
                                   std::uint32_t captionTextArgb, std::uint32_t borderArgb)
{
    auto hwnd = static_cast<HWND> (nativeHandle);
    if (hwnd == nullptr)
        return "no window";

    // DWMWINDOWATTRIBUTE values (dwmapi.h, Windows SDK 10.0.22000+). Literal
    // values so this builds with any SDK; older Windows ignores unknown ones.
    constexpr DWORD kUseImmersiveDarkMode = 20;          // DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 20H1+, Win11)
    constexpr DWORD kUseImmersiveDarkModeBefore20H1 = 19; // undocumented value used by Win10 1809-1909
    constexpr DWORD kBorderColor = 34;                    // DWMWA_BORDER_COLOR (Win11)
    constexpr DWORD kCaptionColor = 35;                   // DWMWA_CAPTION_COLOR (Win11)
    constexpr DWORD kTextColor = 36;                      // DWMWA_TEXT_COLOR (Win11)

    auto toColorRef = [] (std::uint32_t argb) -> COLORREF
    {
        return RGB ((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
    };

    std::string accepted;
    const BOOL useDark = dark ? TRUE : FALSE;
    if (SUCCEEDED (DwmSetWindowAttribute (hwnd, kUseImmersiveDarkMode, &useDark, sizeof (useDark))))
        accepted += "dark-mode ";
    else if (SUCCEEDED (DwmSetWindowAttribute (hwnd, kUseImmersiveDarkModeBefore20H1, &useDark, sizeof (useDark))))
        accepted += "dark-mode(19) ";

    const COLORREF caption = toColorRef (captionArgb), text = toColorRef (captionTextArgb), border = toColorRef (borderArgb);
    if (SUCCEEDED (DwmSetWindowAttribute (hwnd, kCaptionColor, &caption, sizeof (caption))))
        accepted += "caption ";
    if (SUCCEEDED (DwmSetWindowAttribute (hwnd, kTextColor, &text, sizeof (text))))
        accepted += "text ";
    if (SUCCEEDED (DwmSetWindowAttribute (hwnd, kBorderColor, &border, sizeof (border))))
        accepted += "border ";
    return accepted.empty() ? "none" : accepted;
}

#else

std::string disablePowerThrottling()
{
    return "Power throttling opt-out: Windows only (no-op on this platform)";
}

std::string applyWindowFrameTheme (void*, bool, std::uint32_t, std::uint32_t, std::uint32_t)
{
    return "Windows only";
}

#endif

} // namespace vc::platform
