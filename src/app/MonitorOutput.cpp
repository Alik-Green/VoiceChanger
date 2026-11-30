#include "MonitorOutput.h"

namespace vc {

MonitorOutput::MonitorOutput (MonitorBridge& b, DeviceTypeFactory types) : bridge (b)
{
    manager.factory = std::move (types);
}

MonitorOutput::~MonitorOutput()
{
    close();
}

void MonitorOutput::setPreference (const MonitorSettings& s)
{
    const bool deviceChanged = s.device != pref.device || s.enabled != pref.enabled;
    pref = s;
    bridge.setGainDb (s.levelDb);
    if (deviceChanged)
    {
        failures = 0;
        nextAttemptAt = 0.0;   // try right away on the next tick
    }
}

juce::String MonitorOutput::chooseTypeName()
{
    std::vector<std::string> names;
    for (auto* t : manager.getAvailableDeviceTypes())
        names.push_back (t->getTypeName().toStdString());
    return juce::String (MonitorPolicy::chooseType (names));
}

juce::StringArray MonitorOutput::getAvailableDevices()
{
    const auto typeName = chooseTypeName();
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() == typeName)
        {
            t->scanForDevices();
            return t->getDeviceNames (false);
        }
    return {};
}

void MonitorOutput::close()
{
    if (attachedCallback)
    {
        manager.removeAudioCallback (this);
        attachedCallback = false;
    }
    manager.closeAudioDevice();
    acceptAudio.store (false);
    {
        const std::lock_guard<std::mutex> lock (expectedMutex);
        expectedDevice = {};
    }
    bridge.stopConsumer();
    openDevice = {};
    openType = {};
    openedForRate = 0.0;
}

juce::String MonitorOutput::open (const juce::String& typeName, const juce::String& deviceName, double mainRate)
{
    close();
    juce::AudioIODeviceType* type = nullptr;
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() == typeName)
            type = t;
    if (type == nullptr)
        return "No shared output mode is available for the monitor.";

    // Pick the rate (the main rate if supported: no resampling) and a small
    // buffer (>= 3 ms) from an unopened device object.
    double rate = 0.0;
    int buffer = 0;
    if (std::unique_ptr<juce::AudioIODevice> probe (type->createDevice (deviceName, {})); probe != nullptr)
    {
        const auto rates = probe->getAvailableSampleRates();
        rate = MonitorPolicy::chooseRate (mainRate, { rates.begin(), rates.end() }, 0.0);
        const auto sizes = probe->getAvailableBufferSizes();
        for (int s : sizes)
            if (rate > 0.0 && s >= rate * 0.003)
            {
                buffer = s;
                break;
            }
    }

    juce::XmlElement xml ("DEVICESETUP");
    xml.setAttribute ("deviceType", typeName);
    xml.setAttribute ("audioOutputDeviceName", deviceName);
    xml.setAttribute ("audioInputDeviceName", juce::String());
    if (rate > 0.0)
        xml.setAttribute ("audioDeviceRate", rate);
    if (buffer > 0)
        xml.setAttribute ("audioDeviceBufferSize", buffer);
    xml.setAttribute ("audioDeviceInChans", "0");
    xml.setAttribute ("audioDeviceOutChans", "11");

    {
        const std::lock_guard<std::mutex> lock (expectedMutex);
        expectedDevice = deviceName;
    }
    manager.addAudioCallback (this);   // before opening: aboutToStart prepares the bridge
    attachedCallback = true;
    auto error = manager.initialise (0, 2, &xml, false);
    auto* device = manager.getCurrentAudioDevice();
    if (error.isEmpty() && (device == nullptr || ! device->isOpen() || ! device->isPlaying()
                            || device->getActiveOutputChannels().countNumberOfSetBits() == 0))
        error = "The device was created but didn't start (it may be in use in exclusive mode by another app).";
    if (error.isNotEmpty())
    {
        close();
        return error;
    }
    openDevice = deviceName;
    openType = typeName;
    openedForRate = mainRate;
    return {};
}

void MonitorOutput::tick (double now, const juce::String& mainOutput, double mainRate, double mainInputMs, double appMs)
{
    lastMainInputMs = mainInputMs;
    lastAppMs = appMs;

    if (! pref.enabled)
    {
        if (openDevice.isNotEmpty())
            close();
        state = State::off;
        message = {};
        return;
    }

    if (openDevice.isNotEmpty())
    {
        auto* device = manager.getCurrentAudioDevice();
        const auto cb = callbacks.load (std::memory_order_relaxed);
        if (cb != lastCallbacks)
        {
            lastCallbacks = cb;
            lastCallbackAt = now;
        }
        const bool stalled = now - lastCallbackAt > 1.5;
        const bool replaced = device != nullptr && device->getName() != openDevice;   // JUCE's default-device fallback
        if (device == nullptr || ! device->isPlaying() || stalled || replaced || ! acceptAudio.load())
        {
            close();
            ++failures;
            ++reopens;
            state = State::missing;
            message = "The monitor device stopped (unplugged, asleep or taken by another app). Reconnecting...";
            nextAttemptAt = now + MonitorPolicy::retryDelaySeconds (failures);
            return;
        }
        // Reopen when the preference or the main side changed (same device as
        // the main output, or a new main rate the monitor could match).
        if (pref.device != openDevice || mainOutput == openDevice || (mainRate > 0.0 && mainRate != openedForRate))
            close();
        else
        {
            state = State::running;
            failures = 0;
            message = {};
            return;
        }
    }

    if (now < nextAttemptAt)
        return;

    const auto typeName = chooseTypeName();
    const auto outputs = getAvailableDevices();
    std::vector<std::string> names;
    for (const auto& n : outputs)
        names.push_back (n.toStdString());

    switch (MonitorPolicy::check (pref.device.toStdString(), mainOutput.toStdString(), names))
    {
        case MonitorPolicy::Eligibility::notChosen:
            state = State::notChosen;
            message = "Choose the headphones or speakers to monitor on.";
            nextAttemptAt = now + 1.0;
            return;
        case MonitorPolicy::Eligibility::sameAsMain:
            state = State::sameAsMain;
            message = "This is already the main output. Pick a different device to monitor on.";
            nextAttemptAt = now + 1.0;
            return;
        case MonitorPolicy::Eligibility::missing:
            state = State::missing;
            message = "\"" + pref.device + "\" isn't connected. It reconnects automatically when plugged in.";
            nextAttemptAt = now + 2.0;
            return;
        case MonitorPolicy::Eligibility::ok:
            break;
    }

    const auto error = open (typeName, pref.device, mainRate);
    if (error.isEmpty())
    {
        state = State::running;
        message = {};
        lastCallbackAt = now;
        lastCallbacks = callbacks.load (std::memory_order_relaxed);
    }
    else
    {
        ++failures;
        state = State::failed;
        message = "Couldn't open the monitor: " + error;
        nextAttemptAt = now + MonitorPolicy::retryDelaySeconds (failures);
    }
}

MonitorOutput::Status MonitorOutput::getStatus() const
{
    if (previewStatus)
        return *previewStatus;
    Status s;
    s.state = state;
    s.device = pref.device;
    s.message = message;
    s.reopens = reopens;
    s.bridge = bridge.getStats();
    if (auto* device = const_cast<Manager&> (manager).getCurrentAudioDevice(); device != nullptr && openDevice.isNotEmpty())
    {
        s.deviceType = openType;
        s.sampleRate = device->getCurrentSampleRate();
        s.bufferSize = device->getCurrentBufferSizeSamples();
        if (s.sampleRate > 0.0)
        {
            s.outputLatencyMs = device->getOutputLatencyInSamples() * 1000.0 / s.sampleRate;
            s.bridgeMs = bridge.getTargetLatencySeconds() * 1000.0;
            // JUCE's reported output latency already includes one device buffer
            // (as on the main path), so the buffer isn't added again.
            const auto total = MonitorPolicy::total (lastMainInputMs, lastAppMs, s.bridgeMs, 0.0, s.outputLatencyMs);
            s.totalMs = total.totalMs;
            s.warnLatency = total.warn;
        }
    }
    return s;
}

//==============================================================================
void MonitorOutput::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                                      const juce::AudioIODeviceCallbackContext&)
{
    callbacks.fetch_add (1, std::memory_order_relaxed);
    if (acceptAudio.load (std::memory_order_acquire))
        bridge.pull (out, numOut, n);
    else
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], n);
}

void MonitorOutput::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    bool expected;
    {
        const std::lock_guard<std::mutex> lock (expectedMutex);
        expected = device != nullptr && expectedDevice.isNotEmpty() && device->getName() == expectedDevice;
    }
    if (expected)
        bridge.prepareConsumer (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
    acceptAudio.store (expected, std::memory_order_release);
}

void MonitorOutput::audioDeviceStopped()
{
    acceptAudio.store (false, std::memory_order_release);
    bridge.stopConsumer();
}

} // namespace vc
