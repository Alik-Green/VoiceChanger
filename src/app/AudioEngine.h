#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include "core/InputHealth.h"
#include "core/BufferSizeTuner.h"
#include "core/LatencyBreakdown.h"
#include "core/LevelMeter.h"
#include "graph/GraphRuntime.h"
#include "core/SettingsStore.h"

#include <atomic>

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
        bool deviceOpen = false;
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
    ~AudioEngine() override;

    /** Loads settings and opens the lowest-latency device mode that works. */
    void start();

    /** Call ~30x per second from the UI timer: buffer auto-tuning, xrun tracking. */
    void tick();   // also frees retired graph plans

    Status getStatus() const;

    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }

    void setDeviceType (const juce::String& typeName);
    void setInputDevice (const juce::String& name);
    void setOutputDevice (const juce::String& name);
    void setSampleRate (double rate);
    void setBufferSize (int samples);   // disables auto-tuning
    void setAutoBufferSize (bool shouldAutoTune);
    bool isAutoBufferSize() const noexcept { return settings.autoBufferSize; }

    void setMuted (bool shouldMute);
    bool isMuted() const noexcept { return muted; }

    /** Bypass = the voice effect is skipped (Tier A: zero latency). Until the
        effect node arrives (Phase 4) the path is always the bypass path. */
    void setBypassed (bool shouldBypass) noexcept { bypassed.store (shouldBypass); }
    bool isBypassed() const noexcept { return bypassed.load(); }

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
    juce::AudioDeviceManager::AudioDeviceSetup makeSetupFor (juce::AudioIODeviceType& type) const;
    juce::String openType (const juce::String& typeName);
    void applySmallestBufferAndStartTuner();
    void restartTuner();
    void captureAndSaveSettings();

    juce::AudioDeviceManager deviceManager;
    SettingsStore store;
    DeviceSettings settings, savedSettings;
    BufferSizeTuner tuner;
    bool tunerPending = false;
    double tunerStartAt = 0.0;

    void applyMute (bool shouldMute);
    void saveGraphIfChanged (double now);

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
    std::atomic<bool> bypassed { true };

    juce::String lastMessage, powerStatus;
    bool started = false;
    bool autoMutedForFeedback = false;
    int lastXruns = 0;
    double lastXrunTime = -100.0;
};

} // namespace vc
