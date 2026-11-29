#pragma once

#include <juce_core/juce_core.h>

#include "VersionedJson.h"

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

/** Persisted UI preferences (settings.json schema v2+). Plain strings/numbers so
    vc_core stays GUI-free; the UI validates them. */
struct UiSettings
{
    juce::String themeMode = "dark";        // "dark" | "light" | "high_contrast"
    juce::String accent = "blue";           // preset id or "custom"
    juce::String customAccent = "#5B8CFF";  // used when accent == "custom"
    juce::String workspace = "mixer";       // "mixer" | "voice" | "soundboard" | "eq" | "graph"
    juce::StringArray toolbar;              // ordered toolbar item ids; empty = default set
    double uiScale = 1.0;                   // 0.75 .. 2.0
    juce::String windowState;               // juce::DocumentWindow state string (size, position, maximised)

    bool operator== (const UiSettings&) const = default;
};

struct AppSettings
{
    DeviceSettings device;
    UiSettings ui;
    bool operator== (const AppSettings&) const = default;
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

    /** Schema history: v1 (Phase 1, key "version") = device only; v2 adds "ui". */
    static constexpr int schemaVersion = 3;

    /** Returns defaults if the file is missing or invalid. Older files are migrated. Never throws. */
    AppSettings load() const;
    /** Writes atomically (temp file + replace). Returns false on I/O failure. */
    bool save (const AppSettings& settings) const;

    /** Convenience: load-modify-save of one section (keeps the other section). */
    DeviceSettings loadDeviceSettings() const { return load().device; }
    bool saveDeviceSettings (const DeviceSettings& settings) const;
    UiSettings loadUiSettings() const { return load().ui; }
    bool saveUiSettings (const UiSettings& settings) const;

    static juce::var toVar (const AppSettings& s);
    static AppSettings fromVar (const juce::var& v);

    /** The migration-aware file (tests). */
    VersionedJsonFile makeFile() const;

private:
    juce::File file;
};

} // namespace vc
