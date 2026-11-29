#include "AudioEngine.h"

#include "core/DeviceModePolicy.h"
#include "graph/GraphPersistence.h"
#include "version.h"

namespace vc {

namespace {

double nowSeconds() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

constexpr double tunerGraceSeconds = 0.75;   // ignore start-up glitches after (re)opening
constexpr double xrunWarningSeconds = 3.0;   // "recent dropouts" window for the UI warning

} // namespace

AudioEngine::AudioEngine (juce::File graphFileToUse)
    : graphFile (graphFileToUse == juce::File() ? GraphPersistence::defaultFile() : graphFileToUse)
{
    auto initial = GraphPersistence::loadStageOne (graphFile);
    auto error = graph.setGraph (initial);
    if (! error.empty())
        error = graph.setGraph (buildStageOneGraph());   // corrupt values: fall back to defaults
    jassert (error.empty());
    lastSavedGraph = graph.snapshotGraph().toJson();
}

AudioEngine::~AudioEngine()
{
    deviceManager.removeChangeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();
    if (started)
    {
        lastGraphCheck = -1.0e9;
        saveGraphIfChanged (nowSeconds());
    }
}

//==============================================================================
// Audio thread

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                                    float* const* outputChannelData, int numOutputChannels,
                                                    int numSamples,
                                                    const juce::AudioIODeviceCallbackContext&)
{
    // REAL-TIME CRITICAL: no allocation, locks, I/O or logging below.
    // The live path is processed directly in the device callback: Tier A
    // runs in the callback; with the effect bypassed and EQ off the graph is a
    // bit-exact copy with zero algorithmic latency.
    juce::ScopedNoDenormals noDenormals;

    callbackCount.fetch_add (1, std::memory_order_relaxed);
    callbackInputChannels.store (numInputChannels, std::memory_order_relaxed);
    inputMeter.pushBlock (inputChannelData, numInputChannels, numSamples);
    graph.process (inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);
    outputMeter.pushBlock (outputChannelData, numOutputChannels, numSamples);
}

void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    // Called before callbacks start (device stopped), so preparing here is safe.
    // Head-room for drivers that deliver bigger callbacks than advertised; the
    // engine also splits oversized callbacks, so this only affects efficiency.
    graph.prepare (device->getCurrentSampleRate(), juce::jmax (1024, device->getCurrentBufferSizeSamples()));
}

void AudioEngine::audioDeviceStopped() {}

//==============================================================================
// Message thread

juce::AudioIODeviceType* AudioEngine::findType (const juce::String& name)
{
    for (auto* t : deviceManager.getAvailableDeviceTypes())
        if (t->getTypeName() == name)
            return t;
    return nullptr;
}

juce::AudioDeviceManager::AudioDeviceSetup AudioEngine::makeSetupFor (juce::AudioIODeviceType& type) const
{
    juce::AudioDeviceManager::AudioDeviceSetup s;

    const auto ins  = type.getDeviceNames (true);
    const auto outs = type.getDeviceNames (false);

    auto pickDefault = [&type] (const juce::StringArray& names, bool forInput) -> juce::String
    {
        if (names.isEmpty())
            return {};
        const int idx = type.getDefaultDeviceIndex (forInput);
        return names[juce::jlimit (0, names.size() - 1, idx)];
    };

    if (ins.contains (settings.inputDevice))
    {
        s.inputDeviceName = settings.inputDevice;
    }
    else
    {
        // Never auto-pick a virtual cable / Stereo Mix as the mic: they are
        // silent or carry the output back in (a common "no mic audio" cause).
        std::vector<std::string> names;
        for (const auto& n : ins)
            names.push_back (n.toStdString());
        const int idx = DeviceModePolicy::chooseDefaultInput (names, type.getDefaultDeviceIndex (true));
        s.inputDeviceName = idx >= 0 ? ins[idx] : juce::String();
    }

    if (outs.contains (settings.outputDevice))
    {
        s.outputDeviceName = settings.outputDevice;
    }
    else
    {
        s.outputDeviceName = pickDefault (outs, false);

        // First launch: prefer a virtual cable (e.g. VB-Cable) as the output,
        // since that's how the app is used as a mic for Discord/OBS.
        if (settings.outputDevice.isEmpty())
            for (const auto& name : outs)
                if (DeviceModePolicy::looksLikeVirtualCable (name.toStdString()))
                {
                    s.outputDeviceName = name;
                    break;
                }
    }

    s.sampleRate = settings.sampleRate > 0.0 ? settings.sampleRate : 48000.0;
    s.bufferSize = settings.bufferSize;  // 0 = device default; auto-tuning picks the smallest later
    s.useDefaultInputChannels = true;
    s.useDefaultOutputChannels = true;
    return s;
}

juce::String AudioEngine::openType (const juce::String& typeName)
{
    auto* type = findType (typeName);
    if (type == nullptr)
        return "Device mode not available: " + typeName;

    const auto setup = makeSetupFor (*type);
    if (setup.inputDeviceName.isEmpty() && setup.outputDeviceName.isEmpty())
        return "No devices found for " + typeName;

    juce::String error;

    if (! started && deviceManager.getCurrentAudioDevice() == nullptr
        && deviceManager.getCurrentAudioDeviceType().isEmpty())
    {
        // First open: initialise straight into the requested type, so no
        // other (default) device is opened and closed first.
        juce::XmlElement xml ("DEVICESETUP");
        xml.setAttribute ("deviceType", typeName);
        xml.setAttribute ("audioInputDeviceName", setup.inputDeviceName);
        xml.setAttribute ("audioOutputDeviceName", setup.outputDeviceName);
        xml.setAttribute ("audioDeviceRate", setup.sampleRate);
        xml.setAttribute ("audioDeviceBufferSize", setup.bufferSize);
        error = deviceManager.initialise (2, 2, &xml, false);
    }
    else
    {
        if (deviceManager.getCurrentAudioDeviceType() != typeName)
            deviceManager.setCurrentAudioDeviceType (typeName, true);

        error = deviceManager.setAudioDeviceSetup (setup, true);
    }

    if (error.isEmpty() && deviceManager.getCurrentAudioDevice() == nullptr)
        error = "Device did not open";

    return error;
}

void AudioEngine::start()
{
    settings = store.loadDeviceSettings();
    const bool firstLaunch = ! store.getFile().existsAsFile();

    applyMute (settings.muted);
    deviceManager.addAudioCallback (this);
    deviceManager.addChangeListener (this);

    std::vector<std::string> available;
    for (auto* t : deviceManager.getAvailableDeviceTypes())
        available.push_back (t->getTypeName().toStdString());

    auto candidates = DeviceModePolicy::candidates (available);
    if (settings.deviceType.isNotEmpty())
        candidates.insert (candidates.begin(), settings.deviceType.toStdString());

    juce::StringArray failures;
    for (const auto& c : candidates)
    {
        const auto error = openType (c);
        if (error.isEmpty())
            break;
        failures.add (juce::String (c) + ": " + error);
    }

    if (deviceManager.getCurrentAudioDevice() == nullptr)
        lastMessage = "No audio device could be opened. " + failures.joinIntoString ("; ");
    else if (! failures.isEmpty())
        lastMessage = "Fell back to " + deviceManager.getCurrentAudioDeviceType()
                      + " (" + failures.joinIntoString ("; ") + ")";

    if (firstLaunch)
    {
        const auto out = deviceManager.getAudioDeviceSetup().outputDeviceName;
        if (! DeviceModePolicy::looksLikeVirtualCable (out.toStdString()))
        {
            // Mic -> speakers on first launch would howl. Start muted.
            applyMute (true);
            settings.muted = true;
            autoMutedForFeedback = true;
        }
    }

    started = true;

    if (deviceManager.getCurrentAudioDevice() != nullptr && settings.autoBufferSize)
    {
        if (settings.bufferSize == 0)
            applySmallestBufferAndStartTuner();
        else
            restartTuner();
    }

    captureAndSaveSettings();
}

void AudioEngine::applySmallestBufferAndStartTuner()
{
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto available = device->getAvailableBufferSizes();
        const int smallest = BufferSizeTuner::smallestUsable ({ available.begin(), available.end() });

        if (smallest > 0 && smallest != device->getCurrentBufferSizeSamples())
        {
            auto setup = deviceManager.getAudioDeviceSetup();
            const int previous = setup.bufferSize;
            setup.bufferSize = smallest;

            if (deviceManager.setAudioDeviceSetup (setup, true).isNotEmpty())
            {
                setup.bufferSize = previous;
                deviceManager.setAudioDeviceSetup (setup, true);
            }
        }
    }
    restartTuner();
}

void AudioEngine::restartTuner()
{
    tuner.stop();
    tunerPending = settings.autoBufferSize && deviceManager.getCurrentAudioDevice() != nullptr;
    // The xrun baseline is taken after a grace period so start-up glitches of
    // a freshly (re)opened device don't count (see tick()).
    tunerStartAt = nowSeconds() + tunerGraceSeconds;
}

void AudioEngine::saveGraphIfChanged (double now)
{
    // Parameters change from the UI at any time; persist at most once a second.
    if (! started || now - lastGraphCheck < 1.0)
        return;
    lastGraphCheck = now;
    const auto snapshot = graph.snapshotGraph();
    const juce::String json (snapshot.toJson());
    if (json != lastSavedGraph && GraphPersistence::save (graphFile, snapshot))
        lastSavedGraph = json;
}

void AudioEngine::tick()
{
    graph.collectGarbage();
    const double now = nowSeconds();
    saveGraphIfChanged (now);
    updateInputHealth (now);
    const int xruns = deviceManager.getXRunCount();

    if (xruns > lastXruns)
        lastXrunTime = now;
    lastXruns = xruns;

    if (tunerPending && now >= tunerStartAt)
    {
        tunerPending = false;
        if (auto* device = deviceManager.getCurrentAudioDevice())
        {
            const auto available = device->getAvailableBufferSizes();
            tuner.start ({ available.begin(), available.end() }, device->getCurrentBufferSizeSamples(), now, xruns);
        }
        return;
    }

    if (! tuner.isActive())
        return;

    switch (tuner.update (now, xruns))
    {
        case BufferSizeTuner::Action::StepUp:
        {
            auto setup = deviceManager.getAudioDeviceSetup();
            lastMessage = "Dropouts at " + juce::String (tuner.getCurrentSize()) + " samples, trying "
                          + juce::String (tuner.getRecommendedSize());
            setup.bufferSize = tuner.getRecommendedSize();
            deviceManager.setAudioDeviceSetup (setup, true);
            restartTuner();
            break;
        }
        case BufferSizeTuner::Action::Settled:
            settings.bufferSize = tuner.getCurrentSize();
            lastMessage = "Buffer size settled at " + juce::String (settings.bufferSize)
                          + " samples (no dropouts detected)";
            captureAndSaveSettings();
            break;
        case BufferSizeTuner::Action::GaveUp:
            lastMessage = "Dropouts even at the largest buffer size. Try another device mode.";
            break;
        case BufferSizeTuner::Action::None:
            break;
    }
}

void AudioEngine::updateInputHealth (double now)
{
    if (now - lastHealthCheck < 0.25)
        return;
    lastHealthCheck = now;

    auto* device = deviceManager.getCurrentAudioDevice();
    const auto setup = deviceManager.getAudioDeviceSetup();
    const juce::String key = deviceManager.getCurrentAudioDeviceType() + "|" + setup.inputDeviceName + "|"
                           + juce::String (device != nullptr ? device->getCurrentSampleRate() : 0.0) + "|"
                           + juce::String (device != nullptr ? device->getCurrentBufferSizeSamples() : 0);
    if (key != healthKey)
    {
        healthKey = key;
        inputHealth.reset (now);
        inputMeter.left.readHealthAndReset();
        inputMeter.right.readHealthAndReset();
    }

    lastInputPeak = std::max (inputMeter.left.readHealthAndReset(), inputMeter.right.readHealthAndReset());
    const int channels = device != nullptr && setup.inputDeviceName.isNotEmpty()
                           ? callbackInputChannels.load (std::memory_order_relaxed) : 0;
    inputHealth.update (now, device != nullptr, channels, lastInputPeak, callbackCount.load (std::memory_order_relaxed));
}

AudioEngine::Status AudioEngine::getStatus() const
{
    Status s;
    s.inputHealth = inputHealth.getState();
    s.deviceType = deviceManager.getCurrentAudioDeviceType();
    s.message = lastMessage;
    s.xruns = deviceManager.getXRunCount();
    s.xrunsRecently = (nowSeconds() - lastXrunTime) < xrunWarningSeconds;
    s.cpuLoad = deviceManager.getCpuUsage();

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        s.deviceOpen = true;
        s.inputDevice = setup.inputDeviceName;
        s.outputDevice = setup.outputDeviceName;
        s.sampleRate = device->getCurrentSampleRate();
        s.bufferSize = device->getCurrentBufferSizeSamples();
        s.xrunsSupported = device->getXRunCount() >= 0;
        s.inputChannels = setup.inputDeviceName.isNotEmpty() ? callbackInputChannels.load (std::memory_order_relaxed) : 0;

        s.latency.sampleRate = s.sampleRate;
        s.latency.inputSamples = device->getInputLatencyInSamples();
        s.latency.outputSamples = device->getOutputLatencyInSamples();
        s.latency.appSamples = graph.getLatencySamples();
    }

    return s;
}

void AudioEngine::setDeviceType (const juce::String& typeName)
{
    if (typeName == deviceManager.getCurrentAudioDeviceType())
        return;

    const auto error = openType (typeName);
    lastMessage = error.isEmpty() ? juce::String() : "Could not open " + typeName + ": " + error;

    if (settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setInputDevice (const juce::String& name)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.inputDeviceName = name;
    lastMessage = deviceManager.setAudioDeviceSetup (setup, true);
    if (settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setOutputDevice (const juce::String& name)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.outputDeviceName = name;
    lastMessage = deviceManager.setAudioDeviceSetup (setup, true);
    if (settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setSampleRate (double rate)
{
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.sampleRate = rate;
    lastMessage = deviceManager.setAudioDeviceSetup (setup, true);
    restartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setBufferSize (int samples)
{
    settings.autoBufferSize = false;
    tuner.stop();
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.bufferSize = samples;
    lastMessage = deviceManager.setAudioDeviceSetup (setup, true);
    captureAndSaveSettings();
}

void AudioEngine::setAutoBufferSize (bool shouldAutoTune)
{
    settings.autoBufferSize = shouldAutoTune;
    if (shouldAutoTune)
    {
        settings.bufferSize = 0;
        applySmallestBufferAndStartTuner();
    }
    else
    {
        tuner.stop();
    }
    captureAndSaveSettings();
}

void AudioEngine::setMuted (bool shouldMute)
{
    applyMute (shouldMute);
    settings.muted = shouldMute;
    autoMutedForFeedback = false;
    captureAndSaveSettings();
}

void AudioEngine::applyMute (bool shouldMute)
{
    muted = shouldMute;
    if (auto mixer = graph.getNode (chain::mixer))
        mixer->setParameter ("mic_mute", shouldMute ? 1.0f : 0.0f);
}

void AudioEngine::changeListenerCallback (juce::ChangeBroadcaster*)
{
    captureAndSaveSettings();
}

void AudioEngine::captureAndSaveSettings()
{
    if (! started)
        return;

    const auto setup = deviceManager.getAudioDeviceSetup();
    settings.deviceType = deviceManager.getCurrentAudioDeviceType();
    settings.inputDevice = setup.inputDeviceName;
    settings.outputDevice = setup.outputDeviceName;

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        settings.sampleRate = device->getCurrentSampleRate();
        // In auto mode only a settled size is persisted.
        if (! settings.autoBufferSize)
            settings.bufferSize = device->getCurrentBufferSizeSamples();
    }

    settings.muted = muted;

    if (settings != savedSettings)
    {
        store.saveDeviceSettings (settings);
        savedSettings = settings;
    }
}

juce::String AudioEngine::getDiagnostics() const
{
    auto healthName = [] (InputHealth::State st) -> juce::String
    {
        switch (st)
        {
            case InputHealth::State::ok:             return "ok (signal present)";
            case InputHealth::State::noInputDevice:  return "NO INPUT DEVICE / NO INPUT CHANNELS";
            case InputHealth::State::noCallbacks:    return "AUDIO CALLBACK NOT RUNNING";
            case InputHealth::State::digitalSilence: return "DIGITAL SILENCE (every sample is 0)";
            case InputHealth::State::unknown:        break;
        }
        return "checking";
    };

    juce::String r;
    r << "VoiceChanger " << VC_VERSION_STRING << " diagnostics\n"
      << "OS: " << juce::SystemStats::getOperatingSystemName() << "\n"
      << "JUCE: " << juce::SystemStats::getJUCEVersion() << "\n\n";

    const auto s = getStatus();
    const auto setup = deviceManager.getAudioDeviceSetup();
    r << "Device mode: " << s.deviceType << "\n"
      << "Input device: " << (setup.inputDeviceName.isEmpty() ? juce::String ("<none>") : setup.inputDeviceName) << "\n"
      << "Output device: " << setup.outputDeviceName << "\n"
      << "Device open: " << (s.deviceOpen ? "yes" : "no") << "\n";
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto inNames = device->getInputChannelNames();
        const auto active = device->getActiveInputChannels();
        r << "Sample rate: " << device->getCurrentSampleRate() << " Hz, buffer " << device->getCurrentBufferSizeSamples()
          << " samples, bit depth " << device->getCurrentBitDepth() << "\n"
          << "Input channels on device: " << inNames.joinIntoString (", ") << "\n"
          << "Active input channels (mask): " << active.toString (2) << "\n"
          << "Active output channels (mask): " << device->getActiveOutputChannels().toString (2) << "\n"
          << "Latency reported by the driver: in " << s.latency.inputSamples << " / out " << s.latency.outputSamples
          << " samples; app " << s.latency.appSamples << " samples; total " << juce::String (s.latency.totalMs(), 2) << " ms\n";
    }
    r << "Input channels delivered to callback: " << s.inputChannels << "\n"
      << "Callbacks so far: " << (int) callbackCount.load (std::memory_order_relaxed) << "\n"
      << "Input health: " << healthName (s.inputHealth) << "\n"
      << "Last input peak: " << juce::String (LevelMeter::toDecibels (lastInputPeak, -200.0f), 1) << " dBFS\n"
      << "Mic muted: " << (muted ? "yes" : "no") << (autoMutedForFeedback ? " (auto-muted: no virtual cable found)" : "") << "\n"
      << "Effect bypassed: " << (isBypassed() ? "yes" : "no") << "\n"
      << "Dropouts: " << s.xruns << ", CPU " << juce::String (s.cpuLoad * 100.0, 1) << "%\n"
      << "Status message: " << s.message << "\n"
      << "Power throttling: " << powerStatus << "\n"
      << "Settings file: " << store.getFile().getFullPathName() << "\n\n";

    r << "Available devices:\n";
    for (auto* type : const_cast<juce::AudioDeviceManager&> (deviceManager).getAvailableDeviceTypes())
    {
        r << "  [" << type->getTypeName() << "]\n";
        const auto ins = type->getDeviceNames (true);
        const auto outs = type->getDeviceNames (false);
        r << "    inputs (default #" << type->getDefaultDeviceIndex (true) << "): " << ins.joinIntoString (" | ") << "\n"
          << "    outputs (default #" << type->getDefaultDeviceIndex (false) << "): " << outs.joinIntoString (" | ") << "\n";
    }
    return r;
}

} // namespace vc
