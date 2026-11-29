#include "AudioEngine.h"

#include "core/DeviceModePolicy.h"
#include "graph/GraphPersistence.h"
#include "graph/VoiceChain.h"

#include <algorithm>
#include "version.h"

namespace vc {

namespace {

double nowSeconds() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

constexpr double tunerGraceSeconds = 0.75;   // ignore start-up glitches after (re)opening
constexpr double xrunWarningSeconds = 3.0;   // "recent dropouts" window for the UI warning

} // namespace

AudioEngine::AudioEngine (juce::File graphFileToUse) : AudioEngine (std::move (graphFileToUse), {}, {}) {}

AudioEngine::AudioEngine (juce::File graphFileToUse, juce::File settingsFileToUse, DeviceTypeFactory deviceTypes)
    : store (settingsFileToUse == juce::File() ? SettingsStore().getFile() : settingsFileToUse),
      graphFile (graphFileToUse == juce::File() ? GraphPersistence::defaultFile() : graphFileToUse)
{
    deviceManager.factory = std::move (deviceTypes);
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

AudioEngine::Choice AudioEngine::resolveChoice (const juce::String& typeName)
{
    Choice c { typeName, settings.inputDevice, settings.outputDevice };
    auto* type = findType (typeName);
    if (type == nullptr)
        return c;

    const auto ins  = type->getDeviceNames (true);
    const auto outs = type->getDeviceNames (false);

    if (! ins.contains (c.input))
    {
        c.inputMissing = c.input.isNotEmpty();
        // Never auto-pick a virtual cable / Stereo Mix as the mic: they are
        // silent or carry the output back in (a common "no mic audio" cause).
        std::vector<std::string> names;
        for (const auto& n : ins)
            names.push_back (n.toStdString());
        const int idx = DeviceModePolicy::chooseDefaultInput (names, type->getDefaultDeviceIndex (true));
        c.input = idx >= 0 ? ins[idx] : juce::String();
    }

    if (! outs.contains (c.output))
    {
        c.outputMissing = c.output.isNotEmpty();
        c.output = outs.isEmpty() ? juce::String()
                                  : outs[juce::jlimit (0, outs.size() - 1, type->getDefaultDeviceIndex (false))];
        // First launch: prefer a virtual cable (e.g. VB-Cable) as the output,
        // since that's how the app is used as a mic for Discord/OBS.
        if (settings.outputDevice.isEmpty())
            for (const auto& name : outs)
                if (DeviceModePolicy::looksLikeVirtualCable (name.toStdString()))
                {
                    c.output = name;
                    break;
                }
    }
    return c;
}

bool AudioEngine::isDeviceRunning() const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    return device != nullptr && device->isOpen() && device->isPlaying() && device->getCurrentSampleRate() > 0.0;
}

juce::String AudioEngine::verifyRunning (bool wantInput, bool wantOutput) const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    const auto problem = DeviceModePolicy::checkReallyOpen (
        device != nullptr, device != nullptr && device->isOpen(), device != nullptr && device->isPlaying(),
        device != nullptr ? device->getCurrentSampleRate() : 0.0,
        wantInput, device != nullptr ? device->getActiveInputChannels().countNumberOfSetBits() : 0,
        wantOutput, device != nullptr ? device->getActiveOutputChannels().countNumberOfSetBits() : 0);
    return juce::String (problem);
}

void AudioEngine::logOpen (const juce::String& what, const juce::String& result, double ms)
{
    openLog.push_back ({ juce::Time::getCurrentTime().toString (false, true, true, true), what,
                         result.isEmpty() ? juce::String ("OK") : result, ms });
    if (openLog.size() > 12)
        openLog.erase (openLog.begin());
    slowestOpenMs = juce::jmax (slowestOpenMs, ms);
}

juce::String AudioEngine::openExactly (const juce::String& type, const juce::String& input, const juce::String& output,
                                       double rate, int bufferSize, const juce::String& reason)
{
    const double t0 = nowSeconds();

    // Explicit masks: JUCE otherwise derives the channels from its remembered
    // state, and a setup with zero channels is "created but never opened"
    // while reporting success (the v0.1.0-alpha.3 silent-mic bug).
    juce::XmlElement xml ("DEVICESETUP");
    xml.setAttribute ("deviceType", type);
    xml.setAttribute ("audioInputDeviceName", input);
    xml.setAttribute ("audioOutputDeviceName", output);
    if (rate > 0.0)
        xml.setAttribute ("audioDeviceRate", rate);
    if (bufferSize > 0)
        xml.setAttribute ("audioDeviceBufferSize", bufferSize);
    xml.setAttribute ("audioDeviceInChans", input.isNotEmpty() ? "11" : "0");    // first two channels (a mono mic opens 1)
    xml.setAttribute ("audioDeviceOutChans", output.isNotEmpty() ? "11" : "0");

    // closeAudioDevice() first: setAudioDeviceSetup() returns early for an
    // unchanged setup even when the device never opened. initialise() from XML
    // also avoids setCurrentAudioDeviceType()'s 1.5 s message-thread sleep and
    // its probing of every endpoint.
    deviceManager.closeAudioDevice();
    auto error = deviceManager.initialise (input.isNotEmpty() ? 2 : 0, output.isNotEmpty() ? 2 : 0, &xml, false);
    if (error.isEmpty())
        error = verifyRunning (input.isNotEmpty(), output.isNotEmpty());
    if (error.isNotEmpty())
        deviceManager.closeAudioDevice();

    healthKey = {};                          // input health restarts its grace period
    lastCallbackSeenAt = nowSeconds();
    logOpen (type + " | in: " + (input.isEmpty() ? juce::String ("-") : input) + " | out: "
                 + (output.isEmpty() ? juce::String ("-") : output) + (reason.isNotEmpty() ? " (" + reason + ")" : juce::String()),
             error, (nowSeconds() - t0) * 1000.0);
    return error;
}

juce::String AudioEngine::openWithFallback (const juce::StringArray& typeOrder, const juce::String& reason)
{
    std::vector<std::string> available;
    for (auto* t : deviceManager.getAvailableDeviceTypes())
        available.push_back (t->getTypeName().toStdString());

    juce::String defaultOutput;
    if (auto* sharedType = findType (DeviceModePolicy::shared))
    {
        const auto outs = sharedType->getDeviceNames (false);
        if (! outs.isEmpty())
            defaultOutput = outs[juce::jlimit (0, outs.size() - 1, sharedType->getDefaultDeviceIndex (false))];
    }

    std::vector<DeviceModePolicy::OpenAttempt> attempts;
    juce::String wantedOutput;
    bool substituted = false;
    for (const auto& type : typeOrder)
    {
        const auto c = resolveChoice (type);
        substituted = substituted || c.inputMissing || c.outputMissing;
        if (wantedOutput.isEmpty())
            wantedOutput = c.output;
        for (auto& a : DeviceModePolicy::openAttempts (type.toStdString(), c.input.toStdString(), c.output.toStdString(),
                                                       defaultOutput.toStdString(), available))
            if (std::find (attempts.begin(), attempts.end(), a) == attempts.end())
                attempts.push_back (std::move (a));
    }

    if (attempts.empty())
    {
        deviceManager.closeAudioDevice();
        activeType = activeInput = activeOutput = {};
        return lastMessage = "No audio devices found. Check that your headset or mic is connected.";
    }

    juce::StringArray failures;
    for (const auto& a : attempts)
    {
        const juce::String type (a.type), in (a.input), out (a.output);
        const auto error = openExactly (type, in, out, settings.sampleRate, settings.autoBufferSize ? 0 : settings.bufferSize, reason);
        if (error.isNotEmpty())
        {
            failures.add (type + (out != wantedOutput ? " (output " + out + ")" : juce::String()) + ": "
                          + error.replace ("\n", " "));
            continue;
        }

        // The mode fallback is remembered (so the next launch doesn't retry a mode
        // that can't open these devices). Device names are only adopted when the
        // user had none saved: a substitute for an unplugged headset is temporary.
        settings.deviceType = type;
        if (settings.inputDevice.isEmpty())
            settings.inputDevice = in;
        if (settings.outputDevice.isEmpty())
            settings.outputDevice = out;
        activeType = type;
        activeInput = in;
        activeOutput = out;
        switchBackPending = substituted;
        retryDelay = 2.0;
        nextRetryAt = 0.0;
        juce::StringArray notes;
        if (substituted)
            notes.add ("your saved " + juce::String (in != settings.inputDevice ? "microphone" : "output")
                       + " isn't connected; using " + (in != settings.inputDevice ? in : out) + " until it's back");
        if (! failures.isEmpty())
            notes.add ("using " + type + (out != wantedOutput ? " with output " + out : juce::String())
                       + " because: " + failures.joinIntoString ("; "));
        lastMessage = notes.isEmpty() ? juce::String() : notes.joinIntoString (". ").substring (0, 1).toUpperCase()
                                                             + notes.joinIntoString (". ").substring (1);
        return {};
    }

    activeType = activeInput = activeOutput = {};
    return lastMessage = "Couldn't open the audio devices. " + failures.joinIntoString ("; ");
}

juce::String AudioEngine::changeLiveSetup (double rate, int bufferSize)
{
    if (! isDeviceRunning())
        return "No device running";

    const double t0 = nowSeconds();
    const auto before = deviceManager.getAudioDeviceSetup();
    auto setup = before;
    if (rate > 0.0)
        setup.sampleRate = rate;
    if (bufferSize > 0)
        setup.bufferSize = bufferSize;

    auto error = deviceManager.setAudioDeviceSetup (setup, true);
    if (error.isEmpty())
        error = verifyRunning (setup.inputDeviceName.isNotEmpty(), setup.outputDeviceName.isNotEmpty());
    logOpen ("change to " + juce::String ((int) setup.sampleRate) + " Hz / " + juce::String (setup.bufferSize) + " samples",
             error, (nowSeconds() - t0) * 1000.0);

    if (error.isNotEmpty())
    {
        // Put back exactly what was running before.
        openExactly (settings.deviceType, settings.inputDevice, settings.outputDevice, before.sampleRate, before.bufferSize,
                     "restore after failed change");
    }
    healthKey = {};
    return error;
}

void AudioEngine::start()
{
    settings = store.loadDeviceSettings();
    const bool firstLaunch = ! store.getFile().existsAsFile();

    applyMute (settings.muted);
    deviceManager.addAudioCallback (this);
    deviceManager.addChangeListener (this);

    juce::StringArray order;
    if (settings.deviceType.isNotEmpty())
    {
        order.add (settings.deviceType);
    }
    else
    {
        std::vector<std::string> available;
        for (auto* t : deviceManager.getAvailableDeviceTypes())
            available.push_back (t->getTypeName().toStdString());
        for (const auto& c : DeviceModePolicy::candidates (available))
            order.add (c);
    }
    openWithFallback (order, "start");

    if (firstLaunch)
    {
        if (! DeviceModePolicy::looksLikeVirtualCable (settings.outputDevice.toStdString()))
        {
            // Mic -> speakers on first launch would howl. Start muted.
            applyMute (true);
            settings.muted = true;
            autoMutedForFeedback = true;
        }
    }

    started = true;
    if (isDeviceRunning() && settings.autoBufferSize)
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
    if (isDeviceRunning())
    {
        auto* device = deviceManager.getCurrentAudioDevice();
        const auto available = device->getAvailableBufferSizes();
        const int smallest = BufferSizeTuner::smallestUsable ({ available.begin(), available.end() });
        if (smallest > 0 && smallest != device->getCurrentBufferSizeSamples())
            changeLiveSetup (0.0, smallest);   // restores the previous size on failure
    }
    restartTuner();
}

void AudioEngine::restartTuner()
{
    tuner.stop();
    tunerPending = settings.autoBufferSize && isDeviceRunning();
    // The xrun baseline is taken after a grace period so start-up glitches of
    // a freshly (re)opened device don't count (see tick()).
    tunerStartAt = nowSeconds() + tunerGraceSeconds;
}

void AudioEngine::setBypassed (bool shouldBypass)
{
    bypassed.store (shouldBypass);
    applyBypassToEffects();
}

void AudioEngine::applyBypassToEffects()
{
    const bool b = bypassed.load();
    const auto& g = graph.getGraph();
    for (const auto& spec : g.nodes)
        if (const auto* info = builtinNodeRegistry().find (spec.type); info != nullptr && info->isUserEffect)
            if (auto node = graph.getNode (spec.id))
                node->setSuspended (b);
}

std::vector<NodeSpec> AudioEngine::getVoiceEffects() const
{
    return voice::effects (graph.snapshotGraph());
}

juce::String AudioEngine::setVoiceEffects (const std::vector<NodeSpec>& effects)
{
    auto next = voice::buildGraph (effects);
    // Keep the live values of the fixed nodes (mixer faders, limiter); effects
    // take exactly what the caller passed.
    const auto live = graph.snapshotGraph();
    for (auto& node : next.nodes)
        if (const auto* s = live.findNode (node.id);
            s != nullptr && s->type == node.type
            && std::none_of (effects.begin(), effects.end(), [&] (const NodeSpec& e) { return e.id == node.id; }))
        {
            node.params = s->params;
            node.bypassed = s->bypassed;
        }
    const auto error = graph.setGraph (next);
    applyBypassToEffects();
    lastGraphCheck = 0.0;   // persist on the next tick
    return juce::String (error);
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

void AudioEngine::noteUiFrame (double ms) noexcept
{
    slowestUiFrameMs = juce::jmax (slowestUiFrameMs, ms);
    if (ms > 50.0)
        ++slowUiFrames;
}

void AudioEngine::watchdog (double now)
{
    if (! started || now - lastWatchdog < 0.5)
        return;
    lastWatchdog = now;

    const auto cb = callbackCount.load (std::memory_order_relaxed);
    if (cb != lastSeenCallbacks)
    {
        lastSeenCallbacks = cb;
        lastCallbackSeenAt = now;
    }

    const bool running = isDeviceRunning();
    const bool stalled = running && now - lastCallbackSeenAt > 2.5;
    if (running && ! stalled)
    {
        retryDelay = 2.0;
        // A saved device that was unplugged is back: switch to it.
        if (switchBackPending && now >= nextRetryAt)
        {
            nextRetryAt = now + 2.0;
            if (auto* type = findType (settings.deviceType))
            {
                const bool inBack = settings.inputDevice != activeInput && type->getDeviceNames (true).contains (settings.inputDevice);
                const bool outBack = settings.outputDevice != activeOutput && type->getDeviceNames (false).contains (settings.outputDevice);
                if (inBack || outBack)
                {
                    ++automaticReopens;
                    if (openWithFallback ({ settings.deviceType }, "saved device reconnected").isEmpty())
                        restartTuner();
                }
            }
        }
        return;
    }
    if (now < nextRetryAt)
        return;

    // Device lost (unplugged, wireless headset asleep, taken by another app) or
    // never opened: reopen the user's choice, backing off up to 30 s.
    ++automaticReopens;
    const auto error = openWithFallback ({ settings.deviceType }, stalled ? "audio stopped" : "device not running");
    nextRetryAt = nowSeconds() + retryDelay;
    retryDelay = juce::jmin (retryDelay * 2.0, 30.0);
    if (error.isEmpty())
    {
        restartTuner();
        captureAndSaveSettings();
    }
}

void AudioEngine::tick()
{
    const double t0 = nowSeconds();
    graph.collectGarbage();
    const double now = nowSeconds();
    saveGraphIfChanged (now);
    updateInputHealth (now);
    watchdog (now);
    const int xruns = deviceManager.getXRunCount();

    if (xruns > lastXruns)
        lastXrunTime = now;
    lastXruns = xruns;

    if (tunerPending && now >= tunerStartAt)
    {
        tunerPending = false;
        if (isDeviceRunning())
        {
            auto* device = deviceManager.getCurrentAudioDevice();
            const auto available = device->getAvailableBufferSizes();
            tuner.start ({ available.begin(), available.end() }, device->getCurrentBufferSizeSamples(), now, xruns);
        }
    }
    else if (tuner.isActive())
    {
        switch (tuner.update (now, xruns))
        {
            case BufferSizeTuner::Action::StepUp:
                lastMessage = "Dropouts at " + juce::String (tuner.getCurrentSize()) + " samples, trying "
                              + juce::String (tuner.getRecommendedSize());
                changeLiveSetup (0.0, tuner.getRecommendedSize());
                restartTuner();
                break;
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
    slowestTickMs = juce::jmax (slowestTickMs, (nowSeconds() - t0) * 1000.0);
}

void AudioEngine::updateInputHealth (double now)
{
    if (now - lastHealthCheck < 0.25)
        return;
    lastHealthCheck = now;

    auto* device = deviceManager.getCurrentAudioDevice();
    const juce::String key = activeType + "|" + activeInput + "|"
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
    const int channels = device != nullptr && activeInput.isNotEmpty()
                           ? callbackInputChannels.load (std::memory_order_relaxed) : 0;
    inputHealth.update (now, isDeviceRunning(), channels, lastInputPeak, callbackCount.load (std::memory_order_relaxed));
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
    s.inputDevice = activeInput;
    s.outputDevice = activeOutput;

    if (isDeviceRunning())
    {
        auto* device = deviceManager.getCurrentAudioDevice();
        s.deviceOpen = true;
        s.sampleRate = device->getCurrentSampleRate();
        s.bufferSize = device->getCurrentBufferSizeSamples();
        s.xrunsSupported = device->getXRunCount() >= 0;
        s.inputChannels = activeInput.isNotEmpty() ? callbackInputChannels.load (std::memory_order_relaxed) : 0;

        s.latency.sampleRate = s.sampleRate;
        s.latency.inputSamples = device->getInputLatencyInSamples();
        s.latency.outputSamples = device->getOutputLatencyInSamples();
        s.latency.appSamples = graph.getLatencySamples();
    }

    return s;
}

void AudioEngine::setDeviceType (const juce::String& typeName)
{
    if (typeName == settings.deviceType && isDeviceRunning() && typeName == deviceManager.getCurrentAudioDeviceType())
        return;
    settings.deviceType = typeName;
    if (openWithFallback ({ typeName }, "device mode changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setInputDevice (const juce::String& name)
{
    settings.inputDevice = name;
    if (openWithFallback ({ settings.deviceType }, "microphone changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setOutputDevice (const juce::String& name)
{
    settings.outputDevice = name;
    if (openWithFallback ({ settings.deviceType }, "output changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setSampleRate (double rate)
{
    settings.sampleRate = rate;
    lastMessage = changeLiveSetup (rate, 0);
    restartTuner();
    captureAndSaveSettings();
}

void AudioEngine::setBufferSize (int samples)
{
    settings.autoBufferSize = false;
    settings.bufferSize = samples;
    tuner.stop();
    lastMessage = changeLiveSetup (0.0, samples);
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
    // Deliberately NOT copied into the saved settings: after a failure JUCE's
    // own setup has cleared device names, and saving that silently replaced
    // the user's choice (v0.1.0-alpha.3: output became empty). The watchdog
    // reopens the saved choice instead.
}

void AudioEngine::captureAndSaveSettings()
{
    if (! started)
        return;

    if (isDeviceRunning())
    {
        auto* device = deviceManager.getCurrentAudioDevice();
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
    auto orNone = [] (const juce::String& x) { return x.isEmpty() ? juce::String ("<none>") : x; };

    juce::String r;
    r << "VoiceChanger " << VC_VERSION_STRING << " diagnostics\n"
      << "OS: " << juce::SystemStats::getOperatingSystemName() << "\n"
      << "JUCE: " << juce::SystemStats::getJUCEVersion() << "\n\n";

    const auto s = getStatus();
    const auto setup = deviceManager.getAudioDeviceSetup();
    auto* device = deviceManager.getCurrentAudioDevice();
    r << "Open now: mode " << orNone (activeType) << " | mic " << orNone (activeInput) << " | output " << orNone (activeOutput) << "\n"
      << "Chosen (saved): mode " << orNone (settings.deviceType) << " | mic " << orNone (settings.inputDevice)
      << " | output " << orNone (settings.outputDevice) << "\n"
      << "JUCE current: mode " << orNone (deviceManager.getCurrentAudioDeviceType()) << " | mic "
      << orNone (setup.inputDeviceName) << " | output " << orNone (setup.outputDeviceName) << "\n"
      << "Device: " << (device == nullptr ? juce::String ("none")
                                          : juce::String ("object yes, open ") + (device->isOpen() ? "yes" : "NO")
                                                + ", playing " + (device->isPlaying() ? "yes" : "NO"))
      << " -> running: " << (s.deviceOpen ? "yes" : "NO") << "\n";
    if (device != nullptr)
    {
        const auto inNames = device->getInputChannelNames();
        r << "Sample rate: " << device->getCurrentSampleRate() << " Hz, buffer " << device->getCurrentBufferSizeSamples()
          << " samples, bit depth " << device->getCurrentBitDepth() << "\n"
          << "Device input channels: " << inNames.size()
          << " | active input mask: " << device->getActiveInputChannels().toString (2)
          << " | active output mask: " << device->getActiveOutputChannels().toString (2) << "\n"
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
      << "Automatic reopens: " << automaticReopens << "\n"
      << "UI thread: slowest frame " << juce::String (slowestUiFrameMs, 1) << " ms, frames over 50 ms: " << slowUiFrames
      << ", slowest engine tick " << juce::String (slowestTickMs, 1) << " ms, slowest device open "
      << juce::String (slowestOpenMs, 0) << " ms\n"
      << "Power throttling: " << powerStatus << "\n"
      << "Settings file: " << store.getFile().getFullPathName() << "\n\n";

    r << "Recent device opens (newest last):\n";
    for (const auto& e : openLog)
        r << "  " << e.time << "  " << juce::String (e.ms, 0) << " ms  " << e.what << "  ->  " << e.result << "\n";
    r << "\n";

    r << "Available devices:\n";
    for (auto* type : const_cast<EngineDeviceManager&> (deviceManager).getAvailableDeviceTypes())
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
