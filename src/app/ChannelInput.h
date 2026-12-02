#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include "monitor/MonitorBridge.h"
#include "app/AppAudio.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>

namespace vc {

/**
    The device of an extra INPUT channel (D30): a second microphone, a line
    input or a virtual cable's recording side, on its OWN clock.

    The mirror image of MonitorOutput: it owns an AudioDeviceManager opened
    INPUT-ONLY in a shared Windows mode; its callback push()es into a
    MonitorBridge and the main callback pull()s from it with drift
    compensation (and resampling when the rates differ). Failure-safe: the
    main path never waits on it; when the device can't open, disappears or
    stalls, the channel reads silence and the device is retried with back-off.

    Message thread only, except the device callback.
*/
class ChannelInput final : private juce::AudioIODeviceCallback
{
public:
    enum class State { off, running, failed, missing, sameAsMain, notChosen };
    struct Status
    {
        State state = State::off;
        juce::String device, deviceType;
        double sampleRate = 0.0;
        int bufferSize = 0;
        double inputLatencyMs = 0.0;   // reported by the driver
        double bridgeMs = 0.0;         // ring fill target (estimate)
        MonitorBridgeStats bridge;
        juce::String message;          // plain-language state / error
        int reopens = 0;
    };

    using DeviceTypeFactory = std::function<void (juce::OwnedArray<juce::AudioIODeviceType>&)>;
    explicit ChannelInput (MonitorBridge& bridge, DeviceTypeFactory types = {});
    ~ChannelInput() override;

    /** "" = no device chosen (the channel is silent). "app:<exe>" records
        that app instead of a device (D32, Windows process loopback). */
    void setDevice (const juce::String& name);
    /** App sources: keep the app turned down in the Windows volume mixer and
        boost its recording back (D39: process loopback records after the
        app's Windows volume, so muting it would record silence). Re-applied
        every few seconds, undone when turned off, when the source changes and
        on close. */
    void setTurnDownApp (bool down);
    bool isAppSource() const noexcept { return device.startsWith ("app:"); }
    const juce::String& getDevice() const noexcept { return device; }
    /** Message thread, regularly: opens / watches / retries. `mainInput` is the
        main input device (opening it twice is refused), `mainRate` its rate. */
    void tick (double nowSeconds, const juce::String& mainInput, double mainRate);
    Status getStatus() const;
    juce::StringArray getAvailableDevices();
    void close();

private:
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const*, int, int n,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    juce::String open (const juce::String& type, const juce::String& device, double mainRate);
    void tickApp (double now, double mainRate);
    juce::String appExe() const { return device.fromFirstOccurrenceOf ("app:", false, false); }
    apps::ProcessCapture appCapture;
    juce::String appOpen;          // exe being captured
    bool turnDownApp = false;
    juce::String turnedDownApp;    // exe we turned down in Windows
    double nextTurnDownCheck = 0.0;
    std::uint32_t lastPackets = 0;
    double lastPacketAt = 0.0;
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
    juce::String device;
    State state = State::off;
    juce::String openDevice, openType, message;
    double openedForRate = 0.0;
    double nextAttemptAt = 0.0;
    int failures = 0, reopens = 0;
    std::atomic<std::uint32_t> callbacks { 0 };
    std::uint32_t lastCallbacks = 0;
    double lastCallbackAt = 0.0;
    bool attachedCallback = false;
    std::mutex expectedMutex;
    juce::String expectedDevice;
    std::atomic<bool> acceptAudio { false };
};

} // namespace vc
