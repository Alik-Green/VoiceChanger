#include "ChannelInput.h"

#include "monitor/MonitorPolicy.h"

namespace vc {

ChannelInput::ChannelInput (MonitorBridge& b, DeviceTypeFactory types) : bridge (b)
{
    manager.factory = std::move (types);
    bridge.setGainDb (0.0f);
}

ChannelInput::~ChannelInput()
{
    close();
}

void ChannelInput::setDevice (const juce::String& name)
{
    if (name == device)
        return;
    device = name;
    failures = 0;
    nextAttemptAt = 0.0;   // try right away on the next tick
}

juce::String ChannelInput::chooseTypeName()
{
    std::vector<std::string> names;
    for (auto* t : manager.getAvailableDeviceTypes())
        names.push_back (t->getTypeName().toStdString());
    return juce::String (MonitorPolicy::chooseType (names));
}

juce::StringArray ChannelInput::getAvailableDevices()
{
    const auto typeName = chooseTypeName();
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() == typeName)
        {
            t->scanForDevices();
            return t->getDeviceNames (true);
        }
    return {};
}

void ChannelInput::close()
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
    openDevice = {};
    openType = {};
    openedForRate = 0.0;
}

juce::String ChannelInput::open (const juce::String& typeName, const juce::String& deviceName, double mainRate)
{
    close();
    juce::AudioIODeviceType* type = nullptr;
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() == typeName)
            type = t;
    if (type == nullptr)
        return "No shared input mode is available.";

    double rate = 0.0;
    int buffer = 0;
    if (std::unique_ptr<juce::AudioIODevice> probe (type->createDevice ({}, deviceName)); probe != nullptr)
    {
        const auto rates = probe->getAvailableSampleRates();
        rate = MonitorPolicy::chooseRate (mainRate, { rates.begin(), rates.end() }, 0.0);
        for (int s : probe->getAvailableBufferSizes())
            if (rate > 0.0 && s >= rate * 0.003)
            {
                buffer = s;
                break;
            }
    }

    juce::XmlElement xml ("DEVICESETUP");
    xml.setAttribute ("deviceType", typeName);
    xml.setAttribute ("audioOutputDeviceName", juce::String());
    xml.setAttribute ("audioInputDeviceName", deviceName);
    if (rate > 0.0)
        xml.setAttribute ("audioDeviceRate", rate);
    if (buffer > 0)
        xml.setAttribute ("audioDeviceBufferSize", buffer);
    xml.setAttribute ("audioDeviceInChans", "11");
    xml.setAttribute ("audioDeviceOutChans", "0");

    {
        const std::lock_guard<std::mutex> lock (expectedMutex);
        expectedDevice = deviceName;
    }
    manager.addAudioCallback (this);
    attachedCallback = true;
    auto error = manager.initialise (2, 0, &xml, false);
    auto* d = manager.getCurrentAudioDevice();
    if (error.isEmpty() && (d == nullptr || ! d->isOpen() || ! d->isPlaying()
                            || d->getActiveInputChannels().countNumberOfSetBits() == 0))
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

void ChannelInput::tick (double now, const juce::String& mainInput, double mainRate)
{
    if (openDevice.isNotEmpty())
    {
        auto* d = manager.getCurrentAudioDevice();
        const auto cb = callbacks.load (std::memory_order_relaxed);
        if (cb != lastCallbacks)
        {
            lastCallbacks = cb;
            lastCallbackAt = now;
        }
        const bool stalled = now - lastCallbackAt > 1.5;
        const bool replaced = d != nullptr && d->getName() != openDevice;   // JUCE's default-device fallback
        if (d == nullptr || ! d->isPlaying() || stalled || replaced || ! acceptAudio.load())
        {
            close();
            ++failures;
            ++reopens;
            state = State::missing;
            message = "The input stopped (unplugged, asleep or taken by another app). Reconnecting...";
            nextAttemptAt = now + MonitorPolicy::retryDelaySeconds (failures);
            return;
        }
        if (device != openDevice || mainInput == openDevice || (mainRate > 0.0 && mainRate != openedForRate))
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
    std::vector<std::string> names;
    for (const auto& n : getAvailableDevices())
        names.push_back (n.toStdString());

    switch (MonitorPolicy::check (device.toStdString(), mainInput.toStdString(), names))
    {
        case MonitorPolicy::Eligibility::notChosen:
            state = State::notChosen;
            message = "Choose the input device for this channel.";
            nextAttemptAt = now + 1.0;
            return;
        case MonitorPolicy::Eligibility::sameAsMain:
            state = State::sameAsMain;
            message = "This is already the main input. Pick a different device (or use the main input channel).";
            nextAttemptAt = now + 1.0;
            return;
        case MonitorPolicy::Eligibility::missing:
            state = State::missing;
            message = "\"" + device + "\" isn't connected. It reconnects automatically when plugged in.";
            nextAttemptAt = now + 2.0;
            return;
        case MonitorPolicy::Eligibility::ok:
            break;
    }

    const auto error = open (typeName, device, mainRate);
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
        message = "Couldn't open the input: " + error;
        nextAttemptAt = now + MonitorPolicy::retryDelaySeconds (failures);
    }
}

ChannelInput::Status ChannelInput::getStatus() const
{
    Status s;
    s.state = state;
    s.device = device;
    s.message = message;
    s.reopens = reopens;
    s.bridge = bridge.getStats();
    if (auto* d = const_cast<Manager&> (manager).getCurrentAudioDevice(); d != nullptr && openDevice.isNotEmpty())
    {
        s.deviceType = openType;
        s.sampleRate = d->getCurrentSampleRate();
        s.bufferSize = d->getCurrentBufferSizeSamples();
        if (s.sampleRate > 0.0)
        {
            s.inputLatencyMs = d->getInputLatencyInSamples() * 1000.0 / s.sampleRate;
            s.bridgeMs = bridge.getTargetLatencySeconds() * 1000.0;
        }
    }
    return s;
}

//==============================================================================
void ChannelInput::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                                     const juce::AudioIODeviceCallbackContext&)
{
    callbacks.fetch_add (1, std::memory_order_relaxed);
    if (acceptAudio.load (std::memory_order_acquire))
        bridge.push (in, numIn, n);
    for (int c = 0; c < numOut; ++c)
        if (out != nullptr && out[c] != nullptr)
            juce::FloatVectorOperations::clear (out[c], n);
}

void ChannelInput::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    bool expected;
    {
        const std::lock_guard<std::mutex> lock (expectedMutex);
        expected = d != nullptr && expectedDevice.isNotEmpty() && d->getName() == expectedDevice;
    }
    if (expected)
        bridge.setProducerFormat (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples());
    acceptAudio.store (expected, std::memory_order_release);
}

void ChannelInput::audioDeviceStopped()
{
    acceptAudio.store (false, std::memory_order_release);
}

} // namespace vc
