#pragma once

#include <juce_core/juce_core.h>

namespace vc {

/** Persisted audio device choice. Empty strings / 0 mean "not chosen yet". */
struct DeviceSettings
{
    juce::String deviceType;       // JUCE device type name, i.e. the "Device mode"
    juce::String inputDevice;
    juce::String outputDevice;
    double sampleRate = 48000.0;   // live path runs at the device rate, no resampling
    int bufferSize = 0;            // 0 = auto (smallest xrun-free size)
    bool autoBufferSize = true;    // false once the user picks a size manually
    bool muted = false;

    bool operator== (const DeviceSettings&) const = default;
};

/**
    JSON persistence for app settings in the user app-data directory
    (%APPDATA%\VoiceChanger\settings.json on Windows).

    Message thread only. Never call from the audio thread (file I/O).
*/
class SettingsStore
{
public:
    /** Uses the default app-data location. */
    SettingsStore();

    /** Uses an explicit file (tests). */
    explicit SettingsStore (juce::File settingsFile);

    static juce::File getAppDataDirectory();

    const juce::File& getFile() const noexcept { return file; }

    /** Returns defaults if the file is missing or invalid. Never throws. */
    DeviceSettings loadDeviceSettings() const;

    /** Writes atomically (temp file + replace). Returns false on I/O failure. */
    bool saveDeviceSettings (const DeviceSettings& settings) const;

    static juce::var toVar (const DeviceSettings& s);
    static DeviceSettings fromVar (const juce::var& v);

private:
    juce::File file;
};

} // namespace vc
