#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include "core/InputHealth.h"
#include "core/BufferSizeTuner.h"
#include "core/LatencyBreakdown.h"
#include "core/LevelMeter.h"
#include "graph/GraphRuntime.h"
#include "core/SettingsStore.h"

#include <atomic>
#include <functional>
#include <vector>

namespace vc {

/**
    Owns the AudioDeviceManager and runs the live mic -> output path directly
    inside the device callback (no FIFO, no extra buffering, no resampling, no
    thread hop).

    All public methods are message-thread only, except the AudioIODeviceCallback
    overrides, which JUCE calls on its audio thread.
*/
class AudioEngine final : private juce::AudioIODeviceCallback,
                          private juce::ChangeListener
{
public:
    struct Status
    {
        bool deviceOpen = false;      // verified: opened AND running (not just created)
        juce::String deviceType;      // "Device mode"
        juce::String inputDevice, outputDevice;
        double sampleRate = 0.0;
        int bufferSize = 0;
        LatencyBreakdown latency;     // input/output REPORTED BY THE DRIVER, app = algorithmic
        int xruns = 0;                // since the device was (re)opened
        bool xrunsRecently = false;   // new xruns within the last few seconds
        bool xrunsSupported = true;   // false if the driver can't report them natively
        double cpuLoad = 0.0;         // proportion of the callback period
        juce::String message;         // last error / tuner state
        int inputChannels = 0;        // channels the callback actually receives
        InputHealth::State inputHealth = InputHealth::State::unknown;
    };

    /** Plain-text report of devices, setup and input health, for bug reports
        ("Copy diagnostics"). Message thread. */
    juce::String getDiagnostics() const;

    /** `graphFileToUse`: where the graph (EQ, mixer, limiter values) persists;
        default = app-data/graph.json. */
    explicit AudioEngine (juce::File graphFileToUse = {});

    /** Test hook: custom settings file and device types (instead of the
        platform's), used by --engine-selftest with simulated devices. */
    using DeviceTypeFactory = std::function<void (juce::OwnedArray<juce::AudioIODeviceType>&)>;
    AudioEngine (juce::File graphFileToUse, juce::File settingsFileToUse, DeviceTypeFactory deviceTypes);
    ~AudioEngine() override;

    /** Loads settings and opens the lowest-latency device mode that works. */
    void start();

    /** Call ~30x per second from the UI timer: buffer auto-tuning, xrun tracking. */
    void tick();   // also frees retired graph plans

    Status getStatus() const;

    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }

    /** Device changes: each one is a single explicit, verified open of the
        saved choice; if the chosen mode can't open the devices, "Windows Audio"
        (shared) is tried next and the reason is reported in Status::message.
        These block the message thread while Windows opens the device. */
    void setDeviceType (const juce::String& typeName);
    void setInputDevice (const juce::String& name);
    void setOutputDevice (const juce::String& name);
    /** The devices the user chose (what the app tries to open). */
    const DeviceSettings& getChosenDevices() const noexcept { return settings; }
    void setSampleRate (double rate);
    void setBufferSize (int samples);   // disables auto-tuning
    void setAutoBufferSize (bool shouldAutoTune);
    bool isAutoBufferSize() const noexcept { return settings.autoBufferSize; }

    void setMuted (bool shouldMute);
    bool isMuted() const noexcept { return muted; }

    /** Bypass = every voice effect is skipped (each effect's own on/off state
        is kept and comes back when bypass is turned off). Zero latency. */
    void setBypassed (bool shouldBypass);
    bool isBypassed() const noexcept { return bypassed.load(); }

    /** The voice's effects in order (with live parameter values). Message thread. */
    std::vector<NodeSpec> getVoiceEffects() const;
    /** Replaces the voice's effect list. Existing effects (same id) keep their
        instance and state; new ones are prepared before going live. Returns ""
        or an error (the running graph is then unchanged). Message thread. */
    juce::String setVoiceEffects (const std::vector<NodeSpec>& effects);

    StereoLevelMeter& getInputMeter() noexcept { return inputMeter; }
    StereoLevelMeter& getOutputMeter() noexcept { return outputMeter; }
    /** Soundboard bus meter (fed from Phase 5). */
    StereoLevelMeter& getSoundboardMeter() noexcept { return soundboardMeter; }

    /** UI preferences live in the same settings.json (schema v2). */
    UiSettings getUiSettings() const { return store.loadUiSettings(); }
    void setUiSettings (const UiSettings& ui) { store.saveUiSettings (ui); }

    /** The live node graph (message thread). Node parameters are atomics and
        may be changed directly from the UI. */
    GraphRuntime& getGraph() noexcept { return graph; }

    const juce::String& getPowerThrottlingStatus() const noexcept { return powerStatus; }
    void setPowerThrottlingStatus (juce::String s) { powerStatus = std::move (s); }

    /** True on first launch when no virtual cable was found and the mic was
        muted to avoid speaker feedback. */
    bool wasAutoMutedForFeedback() const noexcept { return autoMutedForFeedback; }

    /** UI timer duration (ms), for the diagnostics' "UI thread" line. */
    void noteUiFrame (double ms) noexcept;

private:
    // juce::AudioIODeviceCallback (audio thread)
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples,
                                           const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    // juce::ChangeListener (message thread)
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::AudioIODeviceType* findType (const juce::String& name);

    struct Choice
    {
        juce::String type, input, output;
        bool inputMissing = false, outputMissing = false;   // saved device not connected: substituted
    };
    /** The saved choice for `typeName`, with missing/unplugged devices replaced
        by sensible defaults (real mic, virtual cable or default output). */
    Choice resolveChoice (const juce::String& typeName);
    /** Tries the modes in order (each followed by the shared fallback) until a
        device really runs. Updates `settings` on success. Returns "" or the error. */
    juce::String openWithFallback (const juce::StringArray& typeOrder, const juce::String& reason);
    /** Closes whatever is open and opens exactly this pair with explicit channel
        masks (never JUCE's remembered state), then verifies it really runs. */
    juce::String openExactly (const juce::String& type, const juce::String& input, const juce::String& output,
                              double rate, int bufferSize, const juce::String& reason);
    juce::String verifyRunning (bool wantInput, bool wantOutput) const;
    bool isDeviceRunning() const;
    /** Rate/buffer change on the running device; restores the previous setup on failure. */
    juce::String changeLiveSetup (double rate, int bufferSize);
    void watchdog (double now);
    void logOpen (const juce::String& what, const juce::String& result, double ms);
    void applySmallestBufferAndStartTuner();
    void restartTuner();
    void captureAndSaveSettings();

    /** AudioDeviceManager whose device types can be replaced (tests). */
    class EngineDeviceManager final : public juce::AudioDeviceManager
    {
    public:
        DeviceTypeFactory factory;
        void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types) override
        {
            if (factory)
                factory (types);
            else
                juce::AudioDeviceManager::createAudioDeviceTypes (types);
        }
    };

    EngineDeviceManager deviceManager;
    SettingsStore store;
    DeviceSettings settings, savedSettings;
    BufferSizeTuner tuner;
    bool tunerPending = false;
    double tunerStartAt = 0.0;

    void applyMute (bool shouldMute);
    void saveGraphIfChanged (double now);
    void applyBypassToEffects();

    GraphRuntime graph;
    bool muted = false;
    StereoLevelMeter inputMeter, outputMeter, soundboardMeter;
    std::atomic<std::uint32_t> callbackCount { 0 };
    std::atomic<int> callbackInputChannels { 0 };
    InputHealth inputHealth;
    juce::String healthKey;
    double lastHealthCheck = 0.0;
    float lastInputPeak = 0.0f;
    void updateInputHealth (double now);
    juce::File graphFile;
    juce::String lastSavedGraph;
    double lastGraphCheck = 0.0;
    std::atomic<bool> bypassed { false };   // not persisted: effects are live on every launch

    juce::String lastMessage, powerStatus;

    // What is actually open (may differ from `settings` while a saved device is unplugged)
    juce::String activeType, activeInput, activeOutput;
    bool switchBackPending = false;      // a saved device was missing: reopen it when it returns

    // Device watchdog (hot-plug, wireless headset sleep, stalled callbacks)
    double nextRetryAt = 0.0, retryDelay = 2.0, lastWatchdog = 0.0, lastCallbackSeenAt = 0.0;
    std::uint32_t lastSeenCallbacks = 0;
    int automaticReopens = 0;

    struct OpenLogEntry
    {
        juce::String time, what, result;
        double ms = 0.0;
    };
    std::vector<OpenLogEntry> openLog;   // newest last, capped
    double slowestOpenMs = 0.0, slowestUiFrameMs = 0.0, slowestTickMs = 0.0;
    int slowUiFrames = 0;                // UI timer callbacks over 50 ms
    bool started = false;
    bool autoMutedForFeedback = false;
    int lastXruns = 0;
    double lastXrunTime = -100.0;
};

} // namespace vc
