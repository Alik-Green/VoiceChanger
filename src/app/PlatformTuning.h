#pragma once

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

} // namespace vc::platform
