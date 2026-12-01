#include "AudioEngine.h"

#include <cstring>
#include <optional>

#include <cmath>

#include "core/DeviceModePolicy.h"
#include "core/DevicePreferenceIO.h"
#include "graph/GraphPersistence.h"
#include "graph/GraphRules.h"
#include "graph/VoiceChain.h"
#include "app/HotkeyBackendPlatform.h"

#include <algorithm>
#include "version.h"

namespace vc {

namespace {

double nowSeconds() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

constexpr double tunerGraceSeconds = 0.75;   // ignore start-up glitches after (re)opening
constexpr double xrunWarningSeconds = 3.0;   // "recent dropouts" window for the UI warning

} // namespace

AudioEngine::AudioEngine (juce::File graphFileToUse) : AudioEngine (std::move (graphFileToUse), {}, {}) {}

AudioEngine::AudioEngine (juce::File graphFileToUse, juce::File settingsFileToUse, DeviceTypeFactory deviceTypes,
                          ProbeFactory probes)
    : store (settingsFileToUse == juce::File() ? SettingsStore().getFile() : settingsFileToUse),
      probeFactory (probes ? std::move (probes) : ProbeFactory ([] { return createPlatformDeviceProbe(); })),
      library (graphFileToUse == juce::File() ? VoiceLibrary::defaultFile()
                                              : graphFileToUse.getSiblingFile ("library.json")),
      graph (builtinNodeRegistry(), NodeContext { &soundboard, &actionQueue }),
      graphFile (graphFileToUse == juce::File() ? GraphPersistence::defaultFile() : graphFileToUse)
{
    monitor = std::make_unique<MonitorOutput> (monitorBridge, deviceTypes);
    setHotkeyBackend (createPlatformHotkeyBackend());
    deviceManager.factory = std::move (deviceTypes);
    auto live = GraphPersistence::loadLive (graphFile);
    if (live.failSafe)
    {
        // Keep the unusable file for the user / a newer version: it will be
        // overwritten as soon as the voice changes.
        graphFile.copyFileTo (graphFile.getSiblingFile (graphFile.getFileNameWithoutExtension() + ".unusable.json"));
        graphProblem = "Your saved voice couldn't be loaded: " + juce::String (live.problem)
                       + " The microphone is disconnected so your real voice isn't sent. Choose a voice to continue.";
    }
    auto error = graph.setGraph (live.graph);
    if (! error.empty())
    {
        // Values that the nodes reject: same fail-safe, never the raw mic.
        const auto why = error;
        error = graph.setGraph (GraphPersistence::failSafeGraph (nullptr));
        graphProblem = "Your saved voice couldn't be started (" + juce::String (why)
                       + "). The microphone is disconnected so your real voice isn't sent. Choose a voice to continue.";
        live.custom = false;
    }
    jassert (error.empty());
    customGraph = live.custom;
    lastSavedGraph = graph.snapshotGraph().toJson();
    soundboardFile = graphFileToUse == juce::File() ? SoundboardEngine::defaultFile()
                                                   : graphFile.getSiblingFile ("soundboard.json");
}

AudioEngine::~AudioEngine()
{
    hotkeyManager = nullptr;   // stops the poll thread and releases every registered combination
    monitor->close();
    if (monitorDirty)
        store.saveMonitorSettings (monitor->getPreference());
    deviceManager.removeChangeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();
    if (started)
    {
        lastGraphCheck = -1.0e9;
        saveGraphIfChanged (nowSeconds());
        saveSoundboardIfChanged (true);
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
    inputMeter.pushBlock (inputChannelData, numInputChannels, numSamples);   // before the gate: the mic still shows its level
    if (micGate.isTransparent())
        graph.process (inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);
    else
        processGated (inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);
    outputMeter.pushBlock (outputChannelData, numOutputChannels, numSamples);
    monitorBridge.push (outputChannelData, numOutputChannels, numSamples);   // wait-free; no-op without a monitor
}

void AudioEngine::processGated (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
{
    // REAL-TIME CRITICAL: push-to-talk released or ramping. Gated copies of
    // the mic go into the graph (the soundboard is added inside the graph,
    // so it is never gated).
    const int capacity = micGate.getCapacity();
    if (capacity <= 0)   // never prepared: fail closed (silence in, never the raw mic)
    {
        graph.process (nullptr, 0, out, numOut, numSamples);
        return;
    }
    constexpr int maxCh = 64;
    float* outChunk[maxCh];
    const int no = numOut < maxCh ? numOut : maxCh;
    for (int pos = 0; pos < numSamples; pos += capacity)
    {
        const int n = std::min (capacity, numSamples - pos);
        int channels = 0;
        const auto* gated = micGate.process (in, numIn, pos, n, channels);
        for (int c = 0; c < no; ++c)
            outChunk[c] = out != nullptr && out[c] != nullptr ? out[c] + pos : nullptr;
        graph.process (channels > 0 ? gated : nullptr, channels, out != nullptr ? outChunk : nullptr, no, n);
    }
}

void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    micGate.prepare (device->getCurrentSampleRate(), juce::jmax (4096, device->getCurrentBufferSizeSamples() * 2),
                     juce::jmax (2, device->getActiveInputChannels().countNumberOfSetBits()));
    // Called before callbacks start (device stopped), so preparing here is safe.
    // Head-room for drivers that deliver bigger callbacks than advertised; the
    // engine also splits oversized callbacks, so this only affects efficiency.
    soundboard.prepareAudio (device->getCurrentSampleRate());
    monitorBridge.setProducerFormat (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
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
                         result.isEmpty() ? juce::String ("OK") : result, ms, lastOpenBreakdown });
    lastOpenBreakdown = {};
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
    // Each step is timed for diagnostics ("Recent device opens"). The 658 ms
    // open seen in v0.2.0 is most likely the driver's own start-up inside
    // initialise() (our code around it is a few XML attributes); the
    // breakdown shows which step it is on a real machine (TODO.md).
    deviceManager.closeAudioDevice();
    const double t1 = nowSeconds();
    auto error = deviceManager.initialise (input.isNotEmpty() ? 2 : 0, output.isNotEmpty() ? 2 : 0, &xml, false);
    const double t2 = nowSeconds();
    if (error.isEmpty())
        error = verifyRunning (input.isNotEmpty(), output.isNotEmpty());
    if (error.isNotEmpty())
        deviceManager.closeAudioDevice();
    lastOpenBreakdown = "close " + juce::String (juce::roundToInt ((t1 - t0) * 1000.0)) + " ms, driver open "
                        + juce::String (juce::roundToInt ((t2 - t1) * 1000.0)) + " ms, check "
                        + juce::String (juce::roundToInt ((nowSeconds() - t2) * 1000.0)) + " ms";

    healthKey = {};                          // input health restarts its grace period
    lastCallbackSeenAt = nowSeconds();
    logOpen (type + " | in: " + (input.isEmpty() ? juce::String ("-") : input) + " | out: "
                 + (output.isEmpty() ? juce::String ("-") : output) + (reason.isNotEmpty() ? " (" + reason + ")" : juce::String()),
             error, (nowSeconds() - t0) * 1000.0);
    return error;
}

std::vector<std::string> AudioEngine::availableTypeNames()
{
    std::vector<std::string> available;
    for (auto* t : deviceManager.getAvailableDeviceTypes())
        available.push_back (t->getTypeName().toStdString());
    return available;
}

juce::String AudioEngine::deviceListKey()
{
    juce::String key;
    for (auto* t : deviceManager.getAvailableDeviceTypes())
        key << t->getTypeName() << ":" << t->getDeviceNames (true).joinIntoString (",") << "/"
            << t->getDeviceNames (false).joinIntoString (",") << ";";
    return key;
}

AudioEngine::Choice AudioEngine::planPreference()
{
    const auto available = availableTypeNames();

    // Device names are resolved with the preferred type (all WASAPI modes list
    // the same endpoints); a missing saved device is substituted for this
    // session only.
    juce::String resolveType (settings.mode);
    if (settings.isAutoMode() || findType (resolveType) == nullptr)
    {
        const auto order = DeviceModePolicy::candidates (available);
        resolveType = order.empty() ? juce::String() : juce::String (order.front());
    }
    const auto c = resolveChoice (resolveType);

    juce::String defaultOutput;
    if (auto* sharedType = findType (DeviceModePolicy::shared))
    {
        const auto outs = sharedType->getDeviceNames (false);
        if (! outs.isEmpty())
            defaultOutput = outs[juce::jlimit (0, outs.size() - 1, sharedType->getDefaultDeviceIndex (false))];
    }

    // Read-only probe of the Windows formats (no stream). Unavailable -> reported, not guessed.
    const double probeStart = nowSeconds();
    lastProbe = probeFactory()->probe();
    lastProbe.durationMs = (nowSeconds() - probeStart) * 1000.0;
    lastPref = toPreference (settings, c.input, c.output);
    lastPref.bufferSize = settings.autoBufferSize ? 0 : settings.bufferSize;
    lastPlan = planOpen (lastPref, lastProbe, available, defaultOutput.toStdString());
    return c;
}

LatencyReportData AudioEngine::diagnoseWithoutOpening()
{
    jassert (! started);
    settings = store.loadDeviceSettings();
    for (auto* t : deviceManager.getAvailableDeviceTypes())
        t->scanForDevices();
    planPreference();
    lastOutcome = {};
    auto r = getLatencyReport();
    r.context = "diagnostics (no stream opened)";
    r.outcomeSummary = "Not opened (diagnostics only). The app would try the plan above in order.";
    return r;
}

juce::String AudioEngine::openPreference (const juce::String& reason)
{
    const auto c = planPreference();

    if (lastPlan.attempts.empty())
    {
        deviceManager.closeAudioDevice();
        activeType = activeInput = activeOutput = {};
        lastOutcome = {};
        lastOutcome.summary = "No audio devices found";
        return lastMessage = "No audio devices found. Check that your headset or mic is connected.";
    }

    std::vector<std::string> failures;
    int openedIndex = -1;
    for (size_t i = 0; i < lastPlan.attempts.size(); ++i)
    {
        const auto& a = lastPlan.attempts[i];
        const auto error = openExactly (juce::String (a.type), juce::String (a.input), juce::String (a.output), a.rate,
                                        a.bufferSize, reason);
        if (error.isEmpty())
        {
            openedIndex = (int) i;
            break;
        }
        failures.push_back (a.type + " @ " + formatRate (a.rate)
                            + (a.output != lastPref.output ? " (output " + a.output + ")" : std::string()) + ": "
                            + error.replace ("\n", " ").trim().toStdString());
    }
    lastOutcome = describeOutcome (lastPlan, openedIndex, failures);
    openedDeviceListKey = deviceListKey();

    auto* device = deviceManager.getCurrentAudioDevice();
    const auto record = toLastOpened (lastOutcome, openedIndex >= 0 && device != nullptr ? device->getCurrentBufferSizeSamples() : 0);
    auto comparable = [] (LastOpened l) { l.time = {}; return l; };
    if (comparable (record) != comparable (lastOpenedSaved))
    {
        store.saveLastOpened (record);   // informational only, never read back as a preference
        lastOpenedSaved = record;
    }

    if (openedIndex < 0)
    {
        activeType = activeInput = activeOutput = {};
        return lastMessage = juce::String (lastOutcome.summary);
    }

    const auto& a = lastOutcome.openedAttempt;
    activeType = a.type;
    activeInput = a.input;
    activeOutput = a.output;
    switchBackPending = c.inputMissing || c.outputMissing;
    retryDelay = 2.0;
    nextRetryAt = 0.0;
    nextReprobeAt = nowSeconds() + 5.0;

    juce::StringArray notes;
    if (c.inputMissing)
        notes.add ("Your saved microphone isn't connected; using " + activeInput + " until it's back");
    if (c.outputMissing)
        notes.add ("Your saved output isn't connected; using " + activeOutput + " until it's back");
    if (lastOutcome.fallback)
        notes.add (juce::String (lastOutcome.summary));
    lastMessage = notes.joinIntoString (". ");
    return {};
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
        openExactly (activeType, activeInput, activeOutput, before.sampleRate, before.bufferSize,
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

    soundboard.loadFromFile (soundboardFile);
    savedSoundboardChange = soundboard.getChangeCounter();
    library.load();
    savedLibraryChange = library.getChangeCounter();
    monitor->setPreference (store.loadMonitorSettings());
    hotkeyManager->apply (store.loadHotkeySettings(), {});
    applyHotkeys();
    lastOpenedSaved = store.load().lastOpened;
    openPreference ("start");   // the preference, every launch (never last session's fallback)

    if (firstLaunch)
    {
        if (! DeviceModePolicy::looksLikeVirtualCable (activeOutput.toStdString()))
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
    savePreference();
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
    // Every effect AND every other bypassable node (Time offset): with Bypass
    // on, a graph voice is the plain voice too.
    const bool b = bypassed.load();
    const auto& g = graph.getGraph();
    for (const auto& spec : g.nodes)
        if (auto node = graph.getNode (spec.id))
        {
            const auto* info = builtinNodeRegistry().find (spec.type);
            if ((info != nullptr && info->isUserEffect) || node->isBypassable())
                node->setSuspended (b);
        }
}

void AudioEngine::renderPreviewBlock()
{
    if (isDeviceRunning())
        return;
    constexpr int n = 256;
    if (! graph.isPrepared())
        graph.prepare (48000.0, n);
    std::vector<float> l (n), r (n), ol (n), orr (n);
    const float* in[2] { l.data(), r.data() };
    float* out[2] { ol.data(), orr.data() };
    for (int i = 0; i < 4; ++i)   // fade-out + fade-in of a pending swap
        graph.process (in, 2, out, 2, n);
    graph.collectGarbage();
}

juce::String AudioEngine::setGraphVoice (const NodeGraph& voiceGraph)
{
    auto g = voiceGraph;
    const auto live = graph.snapshotGraph();
    for (auto& n : g.nodes)
        if (n.type == "mixer" || n.type == "limiter")
            if (const auto* s = live.findNode (n.id); s != nullptr && s->type == n.type)
                n.params = s->params;
    return setCustomGraph (g);
}

juce::String AudioEngine::setCustomGraph (const NodeGraph& g)
{
    const auto issues = GraphRules::check (g);
    if (GraphRules::hasErrors (issues))
        return juce::String (GraphRules::firstError (issues));
    const auto error = graph.setGraph (g);
    if (! error.empty())
        return juce::String (error);
    customGraph = ! voice::isChainGraph (g);
    graphProblem.clear();
    applyBypassToEffects();
    lastGraphCheck = 0.0;   // persist on the next tick
    return {};
}

std::vector<NodeSpec> AudioEngine::getVoiceEffects() const
{
    return voice::effects (graph.snapshotGraph());
}

std::vector<NodeSpec> AudioEngine::getAdjustableNodes() const
{
    const auto g = graph.snapshotGraph();
    return isCustomGraph() ? voice::adjustableNodes (g) : voice::effects (g);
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
    if (error.empty())
    {
        customGraph = false;
        graphProblem.clear();
    }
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

void AudioEngine::saveSoundboardIfChanged (bool force)
{
    if (! started || (! force && soundboard.getChangeCounter() == savedSoundboardChange
                      && library.getChangeCounter() == savedLibraryChange))
        return;
    if (soundboard.getChangeCounter() != savedSoundboardChange && soundboard.saveToFile (soundboardFile))
        savedSoundboardChange = soundboard.getChangeCounter();
    if (library.getChangeCounter() != savedLibraryChange && library.save())
        savedLibraryChange = library.getChangeCounter();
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
            if (auto* type = findType (activeType))
            {
                const bool inBack = settings.inputDevice.isNotEmpty() && settings.inputDevice != activeInput
                                    && type->getDeviceNames (true).contains (settings.inputDevice);
                const bool outBack = settings.outputDevice.isNotEmpty() && settings.outputDevice != activeOutput
                                     && type->getDeviceNames (false).contains (settings.outputDevice);
                if (inBack || outBack)
                {
                    ++automaticReopens;
                    if (openPreference ("saved device reconnected").isEmpty())
                        restartTuner();
                    return;
                }
            }
        }

        if (lastOutcome.fallback)
        {
            // Running in a fallback: retry the preference when the device list
            // changes (hot-plug, default device change) ...
            if (deviceListKey() != openedDeviceListKey)
            {
                ++automaticReopens;
                if (openPreference ("device list changed").isEmpty())
                    restartTuner();
                return;
            }
            // ... or when the Windows formats change (e.g. the user applied the
            // suggested fix). The probe runs off the message thread.
            if (pendingProbe.valid())
            {
                if (pendingProbe.wait_for (std::chrono::seconds (0)) == std::future_status::ready)
                {
                    const auto report = pendingProbe.get();
                    const auto now2 = decideRate (lastPref, report);
                    if (now2.rate != lastPlan.rate.rate || now2.tryLowLatency != lastPlan.rate.tryLowLatency)
                    {
                        ++automaticReopens;
                        if (openPreference ("Windows device format changed").isEmpty())
                            restartTuner();
                        return;
                    }
                }
            }
            else if (now >= nextReprobeAt)
            {
                nextReprobeAt = now + 5.0;
                pendingProbe = std::async (std::launch::async, [f = probeFactory] { return f()->probe(); });
            }
        }
        return;
    }
    if (now < nextRetryAt)
        return;

    // Device lost (unplugged, wireless headset asleep, taken by another app) or
    // never opened: reopen the user's choice, backing off up to 30 s.
    ++automaticReopens;
    const auto error = openPreference (stalled ? "audio stopped" : "device not running");
    nextRetryAt = nowSeconds() + retryDelay;
    retryDelay = juce::jmin (retryDelay * 2.0, 30.0);
    if (error.isEmpty())
        restartTuner();
}

juce::String AudioEngine::monitorSummary() const
{
    const auto& p = monitor->getPreference();
    if (! p.enabled)
        return "off" + (p.device.isNotEmpty() ? " (device " + p.device + ")" : juce::String());
    const auto st = monitor->getStatus();
    if (st.state != MonitorOutput::State::running)
        return "on, " + p.device + ": " + st.message;
    const auto& b = st.bridge;
    return "on, " + p.device + " [" + st.deviceType + "] " + juce::String (juce::roundToInt (st.sampleRate)) + " Hz/" + juce::String (st.bufferSize)
           + ", level " + juce::String (p.levelDb, 1) + " dB, ~" + juce::String (st.totalMs, 1) + " ms mic-to-ears, fill "
           + juce::String (b.fillMs, 1) + "/" + juce::String (b.targetMs, 1) + " ms, drift " + juce::String (juce::roundToInt (b.correctionPpm))
           + " ppm, underruns " + juce::String ((int) b.underruns) + ", overruns " + juce::String ((int) b.overruns)
           + ", resyncs " + juce::String ((int) b.resyncs) + ", reconnects " + juce::String (st.reopens);
}

//==============================================================================
// Global hotkeys

void AudioEngine::setHotkeyBackend (std::unique_ptr<IHotkeyBackend> backend)
{
    const auto current = hotkeyManager != nullptr ? hotkeyManager->getSettings() : hotkeys::Settings {};
    hotkeyManager = nullptr;   // releases the old backend's registrations first
    hotkeyManager = std::make_unique<GlobalHotkeys> (std::move (backend));
    hotkeyManager->onGate = [this] (bool open) { micGate.setOpen (open); };   // poll thread: atomic store only
    hotkeyManager->onAction = [this] (const hotkeys::Binding& b) { runHotkeyAction (b); };
    hotkeyManager->apply (current, {});
    applyHotkeys();
}

void AudioEngine::applyHotkeys()
{
    hotkeyManager->apply (hotkeyManager->getSettings(), [this] (const hotkeys::Binding& b)
    {
        if (b.action == "pad")
        {
            const auto pads = soundboard.getPads();
            return std::any_of (pads.begin(), pads.end(), [&] (const auto& p) { return p.settings.id == b.target; });
        }
        if (b.action == "voice")
            return library.find (b.target) != nullptr;
        return true;
    });
}

void AudioEngine::setHotkeySettings (const hotkeys::Settings& s)
{
    hotkeyManager->apply (s, {});
    applyHotkeys();
    if (started)
        store.saveHotkeySettings (s);
}

juce::String AudioEngine::runHotkeyAction (const hotkeys::Binding& b)
{
    juce::String what;
    const auto& a = b.action;
    if (a == "mute")
    {
        setMuted (! muted);
        what = muted ? "Mic muted" : "Mic on";
    }
    else if (a == "bypass")
    {
        setBypassed (! isBypassed());
        what = isBypassed() ? "Bypass on: your plain voice" : "Effects on";
    }
    else if (a == "monitor")
    {
        auto m = getMonitorSettings();
        if (m.device.isEmpty() && ! m.enabled)
            what = "Choose a monitor device in Settings > Monitor first.";
        else
        {
            m.enabled = ! m.enabled;
            setMonitorSettings (m);
            what = m.enabled ? "Monitor on" : "Monitor off";
        }
    }
    else if (a == "stop_sounds")
    {
        soundboard.stopAll();
        what = "Sounds stopped";
    }
    else if (a == "pad")
    {
        soundboard.play (b.target);
        for (const auto& p : soundboard.getPads())
            if (p.settings.id == b.target)
                what = "Sound: " + p.settings.name;
    }
    else if (a == "voice" || a == "next_voice" || a == "prev_voice")
    {
        std::string id = b.target;
        if (a != "voice")
        {
            const auto all = library.all();
            if (! all.empty())
            {
                int index = -1;
                for (int i = 0; i < (int) all.size(); ++i)
                    if (all[(size_t) i]->id == library.getActiveId())
                        index = i;
                const int n = (int) all.size();
                index = a == "next_voice" ? (index + 1) % n : (index <= 0 ? n - 1 : index - 1);
                id = all[(size_t) index]->id;
            }
        }
        juce::String kept;
        const auto error = id.empty() ? juce::String ("My Library is empty.") : applyLibraryVoice (id, &kept);
        if (error.isNotEmpty())
            what = "Couldn't load the voice: " + error;
        else if (const auto* p = library.find (id))
            what = "Voice: " + p->name + (kept.isNotEmpty() ? " (your changes were kept as \"" + kept + "\")" : juce::String());
    }
    if (onHotkeyAction)
        onHotkeyAction (b, what);
    return what;
}

void AudioEngine::drainTriggerActions()
{
    juce::String last;
    AppAction a;
    for (int n = 0; n < 256 && actionQueue.pop (a); ++n)
        if (auto what = runTriggerAction (a); what.isNotEmpty())
            last = what;
    if (last.isNotEmpty() && onTriggerAction)
        onTriggerAction (last);
}

juce::String AudioEngine::runTriggerAction (const AppAction& a)
{
    using T = AppAction::Type;
    const auto text = juce::String::fromUTF8 (a.text, (int) strnlen (a.text, sizeof (a.text)));
    auto findPad = [this, &text]() -> std::optional<SoundboardEngine::PadInfo>
    {
        const auto pads = soundboard.getPads();
        for (const auto& p : pads)   // by id (what the editor stores)...
            if (juce::String (p.settings.id) == text)
                return p;
        for (const auto& p : pads)   // ...or by name, for hand-typed values
            if (p.settings.name.equalsIgnoreCase (text.trim()))
                return p;
        return std::nullopt;
    };
    switch (a.type)
    {
        case T::playPad:
        case T::stopPad:
        case T::togglePad:
        {
            const auto pad = findPad();
            if (! pad)
                return "Trigger: no sound called \"" + text + "\" on the soundboard.";
            const bool play = a.type == T::playPad || (a.type == T::togglePad && ! pad->playing);
            if (play)
                soundboard.play (pad->settings.id);
            else
                soundboard.stop (pad->settings.id);
            return play ? "Sound: " + pad->settings.name : juce::String();
        }
        case T::stopAllSounds:
            soundboard.stopAll();
            return "Sounds stopped";
        case T::muteOn:
        case T::muteOff:
        {
            const bool want = a.type == T::muteOn;
            if (muted == want)
                return {};
            setMuted (want);
            return want ? "Mic muted" : "Mic on";
        }
        case T::toggleMute:
        case T::toggleBypass:
        case T::nextVoice:
        case T::previousVoice:
        {
            hotkeys::Binding b;
            b.action = a.type == T::toggleMute ? "mute" : a.type == T::toggleBypass ? "bypass"
                       : a.type == T::nextVoice ? "next_voice" : "prev_voice";
            const auto keep = std::move (onHotkeyAction);   // reported once, as a trigger
            const auto what = runHotkeyAction (b);
            onHotkeyAction = keep;
            return what;
        }
        case T::notify:
            return text.isNotEmpty() ? text : juce::String ("Trigger!");
    }
    return {};
}

bool AudioEngine::isVoiceModified() const
{
    const auto* p = library.find (library.getActiveId());
    const bool custom = isCustomGraph();
    const auto current = custom ? std::vector<NodeSpec> {} : getVoiceEffects();
    if (p != nullptr && p->isGraphVoice())
        return ! library.sameGraph (*p->graph, getGraphSnapshot());
    if (p != nullptr)
        return custom || ! library.sameEffects (p->effects, current);
    return custom || ! current.empty();
}

juce::String AudioEngine::applyLibraryVoice (const std::string& id, juce::String* keptAs)
{
    if (library.find (id) == nullptr)
        return "That voice is no longer in My Library.";
    if (id != library.getActiveId() && isVoiceModified())
    {
        const auto* current = library.find (library.getActiveId());
        const auto name = library.uniqueName ((current != nullptr ? current->name : juce::String ("My voice")) + " (unsaved)");
        const auto newId = isCustomGraph() ? library.addGraphVoice (name, getGraphSnapshot())
                                           : library.addChainVoice (name, getVoiceEffects());
        if (! newId.empty() && keptAs != nullptr)
            *keptAs = name;
    }
    const auto* p = library.find (id);   // the user list may have grown (pointers re-fetched)
    if (p == nullptr)
        return "That voice is no longer in My Library.";
    const auto preset = *p;
    const auto error = preset.isGraphVoice() ? setGraphVoice (*preset.graph) : setVoiceEffects (preset.effects);
    if (error.isEmpty())
        library.setActiveId (id);
    return error;
}

void AudioEngine::setMonitorSettings (const MonitorSettings& s)
{
    MonitorSettings clean = s;
    clean.levelDb = juce::jlimit (-60.0f, 6.0f, std::isfinite (s.levelDb) ? s.levelDb : -6.0f);
    monitor->setPreference (clean);
    monitorDirty = true;   // saved by tick() at most once a second (level drags)
}

void AudioEngine::tick()
{
    const double t0 = nowSeconds();
    // Each part is timed so the diagnostics can say what a slow tick was
    // doing (the "slowest UI frame" used to include all of this).
    double phaseStart = t0;
    auto mark = [this, &phaseStart] (const char* phase)
    {
        const double t = nowSeconds(), ms = (t - phaseStart) * 1000.0;
        if (ms > slowestPhaseMs)
        {
            slowestPhaseMs = ms;
            slowestPhase = phase;
        }
        phaseStart = t;
    };
    graph.collectGarbage();
    soundboard.tick();
    mark ("soundboard");
    hotkeyManager->tick();   // pass-through presses -> runHotkeyAction
    drainTriggerActions();   // graph triggers -> soundboard / mute / voices
    if (const auto key = soundboard.getChangeCounter() * 1000003u + library.getChangeCounter(); key != hotkeyTargetsKey)
    {
        hotkeyTargetsKey = key;   // pads / voices added or removed: re-check the hotkeys that use them
        applyHotkeys();
    }
    mark ("hotkeys and triggers");
    const double now = nowSeconds();
    saveGraphIfChanged (now);
    if (now - lastGraphCheck < 0.05)   // same once-a-second cadence as the graph
        saveSoundboardIfChanged (false);
    mark ("saving settings");
    updateInputHealth (now);
    watchdog (now);
    mark ("device watchdog");
    if (started)
    {
        auto* device = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr;
        const double rate = device != nullptr ? device->getCurrentSampleRate() : 0.0;
        const double inMs = device != nullptr && rate > 0.0 ? device->getInputLatencyInSamples() * 1000.0 / rate : 0.0;
        const double appMs = rate > 0.0 ? graph.getLatencySamples() * 1000.0 / rate : 0.0;
        monitor->tick (now, device != nullptr ? activeOutput : juce::String(), rate, inMs, appMs);
        if (monitorDirty && now - lastMonitorSave > 1.0)
        {
            monitorDirty = false;
            lastMonitorSave = now;
            store.saveMonitorSettings (monitor->getPreference());
        }
    }
    mark ("monitor output");
    const int xruns = deviceManager.getXRunCount();
    if (isDeviceRunning())
        overload.update (now, deviceManager.getCpuUsage(), std::max (0, xruns));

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
                savePreference();   // the settled size (auto mode) is a preference, not a fallback
                break;
            case BufferSizeTuner::Action::GaveUp:
                lastMessage = "Dropouts even at the largest buffer size. Try another device mode.";
                break;
            case BufferSizeTuner::Action::None:
                break;
        }
    }
    mark ("buffer size tuner");
    lastTickMs = (nowSeconds() - t0) * 1000.0;
    slowestTickMs = juce::jmax (slowestTickMs, lastTickMs);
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
    s.overload = overload.getState();
    s.mutedBlocks = graph.getEngine().getInvalidBlockCount();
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

    s.preferredMode = settings.isAutoMode() ? juce::String (DeviceSettings::autoMode) : settings.mode;
    s.preferredRate = settings.sampleRate;
    s.requestedRate = lastOutcome.opened ? lastOutcome.openedAttempt.rate : 0.0;
    s.fallback = lastOutcome.opened && lastOutcome.fallback;
    s.fallbackReason = s.fallback ? juce::String (lastOutcome.summary) : juce::String();
    return s;
}

void AudioEngine::setDeviceType (const juce::String& typeNameOrAuto)
{
    const auto mode = typeNameOrAuto.isEmpty() ? juce::String (DeviceSettings::autoMode) : typeNameOrAuto;
    if (mode == settings.mode && isDeviceRunning() && ! lastOutcome.fallback)
        return;
    settings.mode = mode;
    if (openPreference ("device mode changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    savePreference();
}

void AudioEngine::setInputDevice (const juce::String& name)
{
    settings.inputDevice = name;
    if (openPreference ("microphone changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    savePreference();
}

void AudioEngine::setOutputDevice (const juce::String& name)
{
    settings.outputDevice = name;
    if (openPreference ("output changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    savePreference();
}

void AudioEngine::setSampleRate (double rate)
{
    // A rate change can change which mode works (Low Latency needs the devices'
    // own Windows rate), so the whole preference is re-planned.
    settings.sampleRate = rate > 0.0 ? rate : 0.0;
    if (openPreference ("sample rate changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    else
        restartTuner();
    savePreference();
}

void AudioEngine::setMaxAutoRate (double rate)
{
    settings.maxAutoRate = rate;
    if (settings.isAutoRate() && openPreference ("max auto rate changed").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
    savePreference();
}

void AudioEngine::retryPreference()
{
    if (openPreference ("retry").isEmpty() && settings.autoBufferSize)
        applySmallestBufferAndStartTuner();
}

void AudioEngine::setBufferSize (int samples)
{
    settings.autoBufferSize = false;
    settings.bufferSize = samples;
    tuner.stop();
    lastMessage = changeLiveSetup (0.0, samples);
    savePreference();
}

int AudioEngine::getLargerBufferSize()
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr)
        return 0;
    const int current = device->getCurrentBufferSizeSamples();
    int doubled = 0, next = 0;
    for (auto size : device->getAvailableBufferSizes())
    {
        if (size > current && (next == 0 || size < next))
            next = size;
        if (size >= current * 2 && (doubled == 0 || size < doubled))
            doubled = size;
    }
    return doubled > 0 ? doubled : next;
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
    savePreference();
}

void AudioEngine::setMuted (bool shouldMute)
{
    applyMute (shouldMute);
    settings.muted = shouldMute;
    autoMutedForFeedback = false;
    savePreference();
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

void AudioEngine::savePreference()
{
    if (! started)
        return;

    // Only the user's preference. What actually opened (fallback mode, the
    // rate Auto picked, a substitute device) lives in lastOpened.
    settings.muted = muted;
    if (settings != savedSettings)
    {
        store.saveDeviceSettings (settings);
        savedSettings = settings;
    }
}

LatencyReportData AudioEngine::getLatencyReport() const
{
    LatencyReportData r;
    r.context = "live";
    r.appVersion = VC_VERSION_STRING;
    r.preferredMode = settings.isAutoMode() ? std::string ("auto") : settings.mode.toStdString();
    r.preferredRate = settings.sampleRate;
    r.maxAutoRate = settings.maxAutoRate;
    r.preferredBuffer = settings.autoBufferSize ? 0 : settings.bufferSize;
    r.input = lastPref.input;
    r.output = lastPref.output;
    r.plan = lastPlan;
    r.probe = lastProbe;
    r.fallback = lastOutcome.opened && lastOutcome.fallback;
    r.outcomeSummary = lastOutcome.summary;
    r.failures = lastOutcome.failures;
    const auto s = getStatus();
    r.streamOpen = s.deviceOpen;
    if (s.deviceOpen)
    {
        r.actualMode = activeType.toStdString();
        r.actualInput = activeInput.toStdString();
        r.actualOutput = activeOutput.toStdString();
        r.requestedRate = s.requestedRate;
        r.actualRate = s.sampleRate;
        r.requestedBuffer = lastOutcome.openedAttempt.bufferSize;
        r.actualBuffer = s.bufferSize;
        r.driverInputLatency = s.latency.inputSamples;
        r.driverOutputLatency = s.latency.outputSamples;
        r.appLatency = s.latency.appSamples;
    }
    const auto& mp = monitor->getPreference();
    const auto ms = monitor->getStatus();
    r.monitor.enabled = mp.enabled;
    r.monitor.device = mp.device.toStdString();
    r.monitor.running = mp.enabled && ms.state == MonitorOutput::State::running;
    r.monitor.state = r.monitor.running ? std::string ("running") : ms.message.toStdString();
    r.monitor.rate = ms.sampleRate;
    r.monitor.buffer = ms.bufferSize;
    r.monitor.outputLatencyMs = ms.outputLatencyMs;
    r.monitor.bridgeMs = ms.bridgeMs;
    r.monitor.totalMs = ms.totalMs;
    r.monitor.correctionPpm = ms.bridge.correctionPpm;
    r.monitor.resampling = ms.bridge.resampling();
    r.monitor.underruns = (int) ms.bridge.underruns;
    r.monitor.resyncs = (int) ms.bridge.resyncs;
    return r;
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
      << "Preference (saved): mode " << settings.mode << ", rate "
      << (settings.isAutoRate() ? "Auto (max " + juce::String ((int) settings.maxAutoRate) + ")" : juce::String (settings.sampleRate))
      << " | mic " << orNone (settings.inputDevice)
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
      << "Dropouts: " << s.xruns << ", CPU " << juce::String (s.cpuLoad * 100.0, 1) << "% (average "
      << juce::String (juce::roundToInt (overload.getAverage() * 100.0)) << "%, "
      << (s.overload == OverloadPolicy::State::overloaded ? "OVERLOADED" : s.overload == OverloadPolicy::State::high ? "high" : "ok")
      << ", overload events " << overload.getOverloadEvents() << ")\n"
      << "Graph: " << (customGraph ? "custom" : "chain") << ", " << (int) graph.getGraph().nodes.size() << " nodes, "
      << (graph.getPlan() != nullptr ? graph.getPlan()->getNumAlignedConnections() : 0) << " aligned connections, "
      << "plan swaps " << graph.getEngine().getSwapCount() << ", muted (NaN) blocks " << s.mutedBlocks << ", trigger actions dropped " << getDroppedTriggerActions()
      << (graphProblem.isNotEmpty() ? ", FAIL-SAFE: " + graphProblem : juce::String()) << "\n"
      << "Status message: " << s.message << "\n"
      << "Automatic reopens: " << automaticReopens << "\n"
      << "UI thread: slowest frame " << juce::String (slowestUiFrameMs, 1) << " ms, frames over 50 ms: " << slowUiFrames
      << " (UI work only), slowest engine tick " << juce::String (slowestTickMs, 1) << " ms"
      << (slowestPhase != nullptr ? " (" + juce::String (slowestPhase) + " " + juce::String (slowestPhaseMs, 1) + " ms)" : juce::String())
      << ", slowest device open "
      << juce::String (juce::roundToInt (slowestOpenMs)) << " ms\n"
      << "Power throttling: " << powerStatus << "\n"
      << "Monitor: " << monitorSummary() << "\n"
      << "Hotkeys: " << [this]
         {
             const auto& hk = *hotkeyManager;
             const auto st = hk.getStatus();
             juce::String t;
             t << (hk.isSupported() ? "" : "unsupported platform, ") << (hk.getSettings().enabled ? "on" : "off") << ", "
               << hk.getActiveCount() << "/" << (int) st.size() << " active";
             int problems = 0;
             for (const auto& x : st)
                 problems += x.state == GlobalHotkeys::State::problem || x.state == GlobalHotkeys::State::taken ? 1 : 0;
             if (problems > 0)
                 t << ", " << problems << " with problems";
             if (hk.hasTalkKey())
                 t << ", push-to-talk (mic " << (micGate.isOpen() ? "open" : "closed") << ")";
             return t;
         }() << "\n"
      << "Settings file: " << store.getFile().getFullPathName() << "\n\n";

    r << "Open plan / outcome: " << lastOutcome.summary << "\n"
      << "Auto rate: " << lastPlan.rate.explanation << "\n";
    if (! lastPlan.rate.fix.empty())
        r << "Fix: " << lastPlan.rate.fix << "\n";
    r << "\n";

    r << "Recent device opens (newest last):\n";
    for (const auto& e : openLog)
        r << "  " << e.time << "  " << juce::String (juce::roundToInt (e.ms)) << " ms  " << e.what << "  ->  " << e.result
          << (e.breakdown.isNotEmpty() ? "  (" + e.breakdown + ")" : juce::String()) << "\n";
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
