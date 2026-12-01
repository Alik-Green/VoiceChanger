#pragma once

#include <juce_core/juce_core.h>

#include "Hotkeys.h"
#include "VersionedJson.h"

namespace vc {

/**
    The user's audio PREFERENCE. What actually opened (a fallback mode, a
    substitute device, the rate Auto picked) is never written here: it lives in
    the engine's runtime state and, for information only, in LastOpened.
    Every launch and every device change retries this preference.
*/
struct DeviceSettings
{
    static constexpr const char* autoMode = "auto";

    juce::String mode = autoMode;  // "auto" = lowest-latency mode that opens, else a JUCE device type name
    juce::String inputDevice;      // "" = not chosen yet (a default is picked, not saved)
    juce::String outputDevice;
    double sampleRate = 0.0;       // 0 = Auto (device rate); else an explicit rate
    double maxAutoRate = 96000.0;  // Auto never picks a rate above this (48000 / 96000 / 192000)
    int bufferSize = 0;            // 0 = auto (smallest xrun-free size); else explicit / settled size
    bool autoBufferSize = true;    // false once the user picks a size manually
    bool muted = false;

    bool isAutoMode() const { return mode.isEmpty() || mode == autoMode; }
    bool isAutoRate() const { return sampleRate <= 0.0; }

    bool operator== (const DeviceSettings&) const = default;
};

/** What opened last time. Informational (diagnostics); NEVER read back as a preference. */
struct LastOpened
{
    juce::String mode, inputDevice, outputDevice, time;
    double sampleRate = 0.0;
    int bufferSize = 0;
    bool fallback = false;
    juce::String reason;

    bool operator== (const LastOpened&) const = default;
};

/** Persisted UI preferences (settings.json schema v2+). Plain strings/numbers so
    vc_core stays GUI-free; the UI validates them. */
struct UiSettings
{
    juce::String themeMode = "dark";        // "dark" | "light" | "high_contrast"
    juce::String accent = "red";            // preset id or "custom"
    juce::String customAccent = "#5B8CFF";  // used when accent == "custom"
    juce::String workspace = "mixer";       // "mixer" | "voice" | "soundboard" | "graph"
    juce::StringArray toolbar;              // ordered toolbar item ids; empty = default set
    double uiScale = 1.0;                   // 0.75 .. 2.0
    juce::String windowState;               // juce::DocumentWindow state string (size, position, maximised)
    bool closeToTray = true;                // closing the window keeps the app running in the system tray
    bool trayHintShown = false;             // the "still running in the tray" notice was shown once
    int style = 1;                          // 1 = v0.6 "studio" look (older files: the old default accent becomes red once)

    bool operator== (const UiSettings&) const = default;
};

/** Optional second output for hearing yourself (settings.json schema v6+).
    The PREFERENCE: an unplugged monitor device keeps its name here and is
    reopened when it comes back. */
struct MonitorSettings
{
    bool enabled = false;
    juce::String device;       // output device name ("" = not chosen)
    float levelDb = -6.0f;     // -60 (silent) .. +6

    bool operator== (const MonitorSettings&) const = default;
};

struct AppSettings
{
    DeviceSettings device;
    MonitorSettings monitor;
    hotkeys::Settings hotkeys;   // schema v7+
    LastOpened lastOpened;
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

    /** Schema history: v1 device only; v2 "ui"; v3 windowState; v4 fast shared;
        v5 preference vs actual ("mode" auto, sampleRate 0 = Auto, maxAutoRate, lastOpened);
        v6 "monitor" (second output); v7 "hotkeys" (global hotkeys). */
    static constexpr int schemaVersion = 7;

    /** Returns defaults if the file is missing or invalid. Older files are migrated. Never throws. */
    AppSettings load() const;
    /** Writes atomically (temp file + replace). Returns false on I/O failure. */
    bool save (const AppSettings& settings) const;

    /** Convenience: load-modify-save of one section (keeps the other section). */
    DeviceSettings loadDeviceSettings() const { return load().device; }
    bool saveDeviceSettings (const DeviceSettings& settings) const;
    bool saveLastOpened (const LastOpened& lastOpened) const;
    UiSettings loadUiSettings() const { return load().ui; }
    MonitorSettings loadMonitorSettings() const { return load().monitor; }
    bool saveMonitorSettings (const MonitorSettings& settings) const;
    hotkeys::Settings loadHotkeySettings() const { return load().hotkeys; }
    bool saveHotkeySettings (const hotkeys::Settings& settings) const;
    bool saveUiSettings (const UiSettings& settings) const;

    static juce::var toVar (const AppSettings& s);
    static AppSettings fromVar (const juce::var& v);

    /** The migration-aware file (tests). */
    VersionedJsonFile makeFile() const;

private:
    juce::File file;
};

} // namespace vc
