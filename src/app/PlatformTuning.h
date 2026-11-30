#pragma once

#include <cstdint>
#include <string>

namespace vc::platform {

/**
    Opts the whole process out of Windows power throttling (EcoQoS /
    ProcessPowerThrottling) so the audio thread keeps full scheduling priority
    when the window is minimised or in the background. Also asks Windows not to
    ignore our timer-resolution requests (Windows 11+).

    MMCSS "Pro Audio" for the audio thread is NOT done here: JUCE 8's WASAPI
    backend already calls AvSetMmThreadCharacteristicsW(L"Pro Audio") +
    AvSetMmThreadPriority on its audio thread (verified in juce_WASAPI_windows.cpp).

    Returns a short human-readable status line. No-op on non-Windows.
    Message thread, called once at startup.
*/
std::string disablePowerThrottling();

/**
    Matches the native window frame to the app theme (Windows 10 1809+ / 11):
    immersive dark mode for the title bar, and on Windows 11 (build 22000+) the
    caption, caption-text and border colours, so there are no white frames or
    corners. Uses DwmSetWindowAttribute; attributes the OS doesn't know are
    ignored (returns which ones were accepted). No-op on non-Windows.
    Message thread; `nativeHandle` is the HWND (ComponentPeer::getNativeHandle()).
*/
std::string applyWindowFrameTheme (void* nativeHandle, bool dark, std::uint32_t captionArgb,
                                   std::uint32_t captionTextArgb, std::uint32_t borderArgb);

} // namespace vc::platform
