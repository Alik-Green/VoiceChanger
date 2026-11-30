#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include "core/SettingsStore.h"
#include "monitor/MonitorBridge.h"
#include "monitor/MonitorPolicy.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>

namespace vc {

/**
    Optional second output ("monitor") for hearing yourself on headphones
    while the main output goes to a virtual cable for Discord/OBS.

    Owns its own AudioDeviceManager, opened OUTPUT-ONLY in a shared Windows
    mode on its own clock. The main callback feeds the MonitorBridge
    (wait-free); this device's callback pulls from it with drift
    compensation. Failure-safe by construction: the voice path never waits on,
    or is changed by, the monitor; if the monitor can't open, disappears or
    stalls, it is closed and retried with back-off (and reopened when the
    device is plugged back in). The preference (MonitorSettings) is never
    changed by what happened.

    Message thread only, except the device callback.
*/
class MonitorOutput final : private juce::AudioIODeviceCallback
{
public:
    enum class State { off, waiting, running, failed, missing, sameAsMain, notChosen };

    struct Status
    {
        State state = State::off;
        juce::String device, deviceType;
        double sampleRate = 0.0;
        int bufferSize = 0;
        double outputLatencyMs = 0.0;   // reported by the driver
        double bridgeMs = 0.0;          // ring fill target (estimate)
        double totalMs = 0.0;           // mic-to-ears estimate (see MonitorPolicy::total)
        bool warnLatency = false;       // > MonitorPolicy::warnLatencyMs
        MonitorBridgeStats bridge;
        juce::String message;           // plain-language state / error
        int reopens = 0;
    };

    using DeviceTypeFactory = std::function<void (juce::OwnedArray<juce::AudioIODeviceType>&)>;
    explicit MonitorOutput (MonitorBridge& bridge, DeviceTypeFactory types = {});
    ~MonitorOutput() override;

    void setPreference (const MonitorSettings& s);
    const MonitorSettings& getPreference() const noexcept { return pref; }

    /** UI timer (any rate >= 2 Hz): opens / watches / retries. `mainOutput`
        and `mainRate` describe what the voice path opened; mainInputMs + appMs
        feed the latency estimate. */
    void tick (double nowSeconds, const juce::String& mainOutput, double mainRate, double mainInputMs, double appMs);

    Status getStatus() const;
    /** Output devices the monitor can use (shared mode list). */
    juce::StringArray getAvailableDevices();
    /** Screenshots only: show this status instead of the live one (never opens a device). */
    void setPreviewStatus (std::optional<Status> s) { previewStatus = std::move (s); }
    /** Closes the device (shutdown / tests). */
    void close();

private:
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    juce::String open (const juce::String& type, const juce::String& device, double mainRate);
    juce::String chooseTypeName();

    class Manager final : public juce::AudioDeviceManager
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

    MonitorBridge& bridge;
    Manager manager;
    MonitorSettings pref;
    State state = State::off;
    juce::String openDevice, openType, message;
    double openedForRate = 0.0;
    double nextAttemptAt = 0.0;
    int failures = 0;
    int reopens = 0;
    std::atomic<std::uint32_t> callbacks { 0 };
    std::uint32_t lastCallbacks = 0;
    double lastCallbackAt = 0.0;
    double lastMainInputMs = 0.0, lastAppMs = 0.0;
    bool attachedCallback = false;
    // JUCE reopens the DEFAULT device when the open one disappears
    // (AudioDeviceManager::audioDeviceListChanged). That could be the speakers or
    // the main output (doubling the voice), so audio is only delivered to the
    // device we asked for; anything else gets silence and is closed by tick().
    std::mutex expectedMutex;
    juce::String expectedDevice;
    std::atomic<bool> acceptAudio { false };
    std::optional<Status> previewStatus;
};

} // namespace vc
