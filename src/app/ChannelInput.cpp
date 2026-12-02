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
    if (turnedDownApp.isNotEmpty())
        apps::setAppTurnedDown (turnedDownApp, false);
}

void ChannelInput::setTurnDownApp (bool down)
{
    turnDownApp = down;
    nextTurnDownCheck = 0.0;
    if (! down)
    {
        appCapture.setBoost (false);
        if (turnedDownApp.isNotEmpty())
            apps::setAppTurnedDown (turnedDownApp, false);
        turnedDownApp = {};
    }
}

void ChannelInput::setDevice (const juce::String& name)
{
    if (name == device)
        return;
    if (turnedDownApp.isNotEmpty() && name != device)
    {
        appCapture.setBoost (false);
        apps::setAppTurnedDown (turnedDownApp, false);   // the previous app plays normally again
        turnedDownApp = {};
    }
    device = name;
    nextTurnDownCheck = 0.0;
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
    appCapture.stop();
    appOpen = {};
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

void ChannelInput::tickApp (double now, double mainRate)
{
    const auto exe = appExe();
    // New sessions (the app restarted, a new stream) may start at full
    // volume: re-checked every 2 s, and at once when the capture heard one.
    if (turnDownApp && (now >= nextTurnDownCheck || appCapture.takeLoud()))
    {
        nextTurnDownCheck = now + 2.0;
        apps::setAppTurnedDown (exe, true);
        turnedDownApp = exe;
        appCapture.setBoost (true);   // its recording is 60 dB down now: bring it back up (D39)
    }
    if (appOpen.isNotEmpty())
    {
        const auto packets = appCapture.getPackets();
        if (packets != lastPackets)
        {
            lastPackets = packets;
            lastPacketAt = now;
        }
        if (appOpen != exe || ! appCapture.isRunning() || (mainRate > 0.0 && mainRate != openedForRate))
        {
            const auto why = appCapture.getError();
            close();
            if (why.isNotEmpty())
            {
                ++failures;
                state = State::missing;
                message = why + " Retrying...";
                nextAttemptAt = now + MonitorPolicy::retryDelaySeconds (failures);
            }
            return;
        }
        state = State::running;
        failures = 0;
        // A silent app sends no packets at all: that is normal, not a stall.
        message = now - lastPacketAt > 2.0 ? apps::displayName (exe) + " is quiet right now." : juce::String();
        return;
    }
    if (now < nextAttemptAt)
        return;
    const double rate = mainRate > 0.0 ? mainRate : 48000.0;
    bridge.setProducerFormat (rate, (int) (rate / 100.0));
    const auto error = appCapture.start (exe, rate, [this] (const float* const* ch, int numCh, int n)
    {
        callbacks.fetch_add (1, std::memory_order_relaxed);
        bridge.push (ch, numCh, n);
    });
    if (error.isEmpty())
    {
        appOpen = exe;
        openedForRate = mainRate;
        state = State::running;
        message = {};
        lastPacketAt = now;
        lastPackets = appCapture.getPackets();
    }
    else
    {
        ++failures;
        state = State::missing;
        message = error;
        nextAttemptAt = now + std::min (5.0, MonitorPolicy::retryDelaySeconds (failures));
    }
}

void ChannelInput::tick (double now, const juce::String& mainInput, double mainRate)
{
    if (isAppSource())
    {
        if (openDevice.isNotEmpty())
            close();
        tickApp (now, mainRate);
        return;
    }
    if (appOpen.isNotEmpty())
        close();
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
    if (appOpen.isNotEmpty())
    {
        s.deviceType = "App capture";
        s.sampleRate = openedForRate > 0.0 ? openedForRate : 48000.0;
        s.bridgeMs = bridge.getTargetLatencySeconds() * 1000.0;
        return s;
    }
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
