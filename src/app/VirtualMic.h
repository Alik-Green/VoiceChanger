#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <optional>

namespace vc::vmic {

/**
    The virtual microphone (D33). The app plays its main output into the
    PLAYBACK side of a virtual cable (VB-Audio "CABLE Input"); other apps
    record the cable's RECORDING side ("CABLE Output") as their microphone.

    A driver of our own (a device called "VoiceChanger Mic" out of the box)
    would need a signed kernel driver. Instead the cable's recording side can
    be RENAMED: Windows stores an endpoint's name in its property store
    (PKEY_Device_DeviceDesc, what Sound settings > Rename changes), so Discord
    then lists "VoiceChanger Mic (VB-Audio Virtual Cable)". Writing it needs
    administrator rights: the app starts itself elevated with
    --rename-endpoint (one UAC prompt), which writes the name and exits.

    Windows only; elsewhere find() reports nothing and rename fails.
*/
struct Cable
{
    bool found = false;
    juce::String playbackName;     // what the app plays into ("CABLE Input (VB-Audio Virtual Cable)")
    juce::String recordingName;    // what other apps choose as the mic ("CABLE Output (VB-Audio Virtual Cable)")
    juce::String recordingId;      // its endpoint id
    juce::String recordingDesc;    // the renameable part ("CABLE Output")
    juce::String interfaceName;    // "VB-Audio Virtual Cable"
    juce::String originalDesc;     // before we renamed it ("" = not renamed by us)
};

/** The recording side of the virtual cable `playbackDevice` is part of (the
    endpoint with the same interface name), if any. */
Cable find (const juce::String& playbackDevice);

/** Starts the elevated helper that renames the recording endpoint. Calls
    `done` on the message thread with "" or an error (cancelled UAC prompt,
    no rights). `newName` "" restores the original name. */
void rename (const Cable& cable, const juce::String& newName, std::function<void (juce::String)> done);

/** The elevated helper itself (--rename-endpoint <id> <name>): returns the
    process exit code (0 = renamed). */
int runRenameCommand (const juce::String& endpointId, const juce::String& newName);

/** Screenshots / tests: report this cable instead of asking Windows. */
void setPreview (std::optional<Cable> cable);

} // namespace vc::vmic
