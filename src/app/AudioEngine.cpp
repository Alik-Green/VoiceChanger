#include "AudioEngine.h"

#include "graph/GraphFlatten.h"
#include "app/AppAudio.h"

#include <cstring>
#include <map>
#include <optional>

#include <cmath>

#include "core/DeviceModePolicy.h"
#include "core/DevicePreferenceIO.h"
#include "graph/GraphPersistence.h"
#include "graph/GraphRules.h"
#include "graph/VoiceChain.h"
#include "nodes/BasicNodes.h"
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
      graph (builtinNodeRegistry(), NodeContext { &soundboard, &actionQueue, &sbMix, &inputTable, &outputTable }),
      graphFile (graphFileToUse == juce::File() ? GraphPersistence::defaultFile() : graphFileToUse)
{
    monitor = std::make_unique<MonitorOutput> (monitorBridge, deviceTypes);
    channelDeviceTypes = deviceTypes;
    setHotkeyBackend (createPlatformHotkeyBackend());
    deviceManager.factory = std::move (deviceTypes);
    soundboardFile = graphFileToUse == juce::File() ? SoundboardEngine::defaultFile()
                                                   : graphFile.getSiblingFile ("soundboard.json");

    // Channels (D38): the microphone, Master and the main output always exist.
    for (int k = 0; k < kMaxSources; ++k)
    {
        auto& c = *(sources[(size_t) k] = std::make_unique<Channel>());
        c.slot = k;
        c.id = sourceIdOf (k);
        c.kind = k < kMaxInputs ? ChannelKind::input : ChannelKind::apps;
    }
    for (int k = 0; k < kMaxOutputs; ++k)
    {
        auto& c = *(outputs[(size_t) k] = std::make_unique<Channel>());
        c.slot = k;
        c.id = outputIdOf (k);
        c.kind = ChannelKind::output;
    }
    for (auto& t : taps)
        t = std::make_unique<AppTap>();
    for (auto* c : { sources[0].get(), sources[(size_t) InputChannelTable::kMasterSlot].get(), outputs[0].get() })
        c->used = true;
    sources[0]->name = "Microphone";
    sources[(size_t) InputChannelTable::kMasterSlot]->name = "Master";
    outputs[0]->name = "Main output";

    // channels.json next to graph.json (tests: "<their graph file>.channels.json").
    auto sibling = [this] (const char* name)
    {
        return graphFile.getSiblingFile (graphFile.getFileName() == "graph.json" ? juce::String (name)
                                                                                 : graphFile.getFileNameWithoutExtension() + "." + name);
    };
    channelsFile = sibling ("channels.json");
    mutedAppsFile = sibling ("muted-apps.json");

    // The main graph (D38): graph.json holds it once channels.json is schema 2.
    // Older files hold the main output's voice: it becomes the Voice subgraph.
    bool legacy = false;
    loadChannels (legacy);
    auto live = GraphPersistence::loadLive (graphFile);
    if (legacy || (! channelsFile.existsAsFile() && graphFile.existsAsFile()))
    {
        const auto v1 = channelsFile.existsAsFile() ? juce::JSON::parse (channelsFile.loadFileAsString()) : juce::var();
        if (graphFile.existsAsFile())
            graphFile.copyFileTo (graphFile.getSiblingFile (graphFile.getFileNameWithoutExtension() + ".v0.6.json"));
        migrateLegacy (v1, live.failSafe ? maingraph::defaultVoiceGraph() : live.graph);
        if (live.failSafe && graphFile.existsAsFile())
        {
            // The old voice can't run: keep the file, and never send the raw mic.
            graphFile.copyFileTo (graphFile.getSiblingFile (graphFile.getFileNameWithoutExtension() + ".unusable.json"));
            graphProblem = "Your saved voice couldn't be loaded: " + juce::String (live.problem)
                           + " The microphone is disconnected so your real voice isn't sent. Pick a voice to continue.";
            auto cut = graph.snapshotGraph();
            const auto mics = maingraph::nodesOf (cut, "in_1");
            cut.connections.erase (std::remove_if (cut.connections.begin(), cut.connections.end(),
                                                   [&mics] (const Connection& c)
                                                   { return std::find (mics.begin(), mics.end(), c.from.node) != mics.end(); }),
                                   cut.connections.end());
            graph.setGraph (cut);
        }
    }
    else
    {
        NodeGraph main = graphFile.existsAsFile() && ! live.failSafe ? live.graph : maingraph::buildDefault ({});
        const bool migrated = maingraph::ensureSoundboardInput (main);   // D41: every soundboard sound through the Soundboard input
        if (! graphFile.existsAsFile())
            pendingAppsOutput = true;   // fresh install: Master's output is picked once devices are known
        if (live.failSafe && graphFile.existsAsFile())
        {
            // Keep the unusable file for the user / a newer version, and never send the raw mic.
            graphFile.copyFileTo (graphFile.getSiblingFile (graphFile.getFileNameWithoutExtension() + ".unusable.json"));
            graphProblem = "Your saved graph couldn't be loaded: " + juce::String (live.problem)
                           + " The microphone is disconnected so your real voice isn't sent. Fix the graph to continue.";
            main.connections.erase (std::remove_if (main.connections.begin(), main.connections.end(),
                                                    [] (const Connection& c) { return c.from.node == "in_1"; }),
                                    main.connections.end());
        }
        if (const auto error = graph.setGraph (main); ! error.empty())
        {
            graphProblem = "Your saved graph couldn't be started (" + juce::String (error)
                           + "). The microphone is disconnected so your real voice isn't sent.";
            auto safe = maingraph::buildDefault ({});
            safe.connections.erase (std::remove_if (safe.connections.begin(), safe.connections.end(),
                                                    [] (const Connection& c) { return c.from.node == "in_1"; }),
                                    safe.connections.end());
            graph.setGraph (safe);
            pendingAppsOutput = true;
        }
        lastSavedGraph = {};
        if (! migrated)
            lastSavedGraph = graph.snapshotGraph().toJson();
    }
    graphChanged();
}

AudioEngine::~AudioEngine()
{
    hotkeyManager = nullptr;   // stops the poll thread and releases every registered combination
    monitor->close();
    for (auto& t : taps)       // every app plays normally again
        if (t->used)
        {
            t->active.store (false);
            if (t->input != nullptr)
                t->input->close();
            t->input.reset();
        }
    if (started && mutedAppsFile != juce::File())
        mutedAppsFile.deleteFile();
    if (started)
        saveChannelsIfChanged (true);
    for (auto* c : allSlots())
        {
            c->active.store (false);
            if (c->capture != nullptr)
                c->capture->close();
            if (c->output != nullptr)
                c->output->close();
        }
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
        processAll (inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);
    else
        processGated (inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);
    audioBlocks.fetch_add (1, std::memory_order_release);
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
        processAll (nullptr, 0, out, numOut, numSamples);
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
        processAll (channels > 0 ? gated : nullptr, channels, out != nullptr ? outChunk : nullptr, no, n);
    }
}

void AudioEngine::processAll (const float* const* in, int numIn, float* const* out, int numOut, int numSamples) noexcept
{
    // REAL-TIME CRITICAL: the main graph for one device block (D38). Sources
    // (mic, inputs, app channels) are filled in, the graph runs once, then
    // each output's buffer goes to its device. Blocks larger than the channel
    // buffers run in pieces.
    if (blockCap <= 0)
    {
        graph.process (in, numIn, out, numOut, numSamples);   // not prepared yet (tests): the graph alone
        return;
    }
    constexpr int maxCh = 64;
    const float* inChunk[maxCh];
    float* outChunk[maxCh];
    const int ni = std::min (numIn, maxCh), no = std::min (numOut, maxCh);
    for (int pos = 0; pos < numSamples; pos += blockCap)
    {
        const int n = std::min (blockCap, numSamples - pos);
        for (int c = 0; c < ni; ++c)
            inChunk[c] = in != nullptr && in[c] != nullptr ? in[c] + pos : nullptr;
        for (int c = 0; c < no; ++c)
            outChunk[c] = out != nullptr && out[c] != nullptr ? out[c] + pos : nullptr;
        const float* const* inP = in != nullptr ? inChunk : nullptr;
        float* const* outP = out != nullptr ? outChunk : nullptr;

        // 0. Recorded apps, once per block each.
        for (auto& tp : taps)
        {
            auto& t = *tp;
            t.live = t.active.load (std::memory_order_acquire);
            if (t.live)
            {
                t.bridge->pull (t.buf, 2, n);
                float pk = 0.0f;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < n; ++i)
                        pk = std::max (pk, std::abs (t.buf[c][i]));
                if (pk > t.peak.load (std::memory_order_relaxed))
                    t.peak.store (pk, std::memory_order_relaxed);
            }
        }

        // 1. Sources: the mic (the device input), other inputs (their bridge),
        //    app channels (the sum of their apps), each after its volume.
        for (int k = 0; k < kMaxSources; ++k)
        {
            auto& ch = *sources[(size_t) k];
            auto& slot = inputTable.slots[(size_t) k];
            if (! ch.active.load (std::memory_order_acquire))
            {
                slot.valid = false;
                continue;
            }
            const float* const* raw = ch.buf;
            int nr = 2;
            if (k == 0)
            {
                raw = inP;
                nr = in != nullptr ? ni : 0;
            }
            else if (ch.kind == ChannelKind::input)
            {
                ch.bridge->pull (ch.buf, 2, n);
            }
            else
            {
                bool any = false;
                for (auto& tp : taps)
                {
                    const auto& t = *tp;
                    if (! t.live || t.source.load (std::memory_order_relaxed) != k)
                        continue;
                    for (int c = 0; c < 2; ++c)
                    {
                        if (! any)
                            std::copy (t.buf[c], t.buf[c] + n, ch.buf[c]);
                        else
                            for (int i = 0; i < n; ++i)
                                ch.buf[c][i] += t.buf[c][i];
                    }
                    any = true;
                }
                if (! any)
                    for (int c = 0; c < 2; ++c)
                        std::fill (ch.buf[c], ch.buf[c] + n, 0.0f);
            }
            slot.channels = channelGain (ch, raw, nr, n, slot.numChannels);
            slot.numSamples = n;
            slot.valid = true;
        }

        // 2. The soundboard mix, once for every Soundboard node.
        sbMix.silent = ! soundboard.render (sbL.data(), sbR.data(), n);
        sbMix.left = sbL.data();
        sbMix.right = sbR.data();
        sbMix.numSamples = n;
        sbMix.valid = true;

        // 3. The main graph; its Output nodes write the outputs' buffers.
        for (int k = 0; k < kMaxOutputs; ++k)
        {
            auto& oc = *outputs[(size_t) k];
            auto& os = outputTable.slots[(size_t) k];
            os.valid = oc.active.load (std::memory_order_acquire);
            os.channels[0] = oc.buf[0];
            os.channels[1] = oc.buf[1];
            os.numSamples = n;
            os.written = false;
        }
        const auto& mic = inputTable.slots[0];
        graph.process (mic.valid ? mic.channels : nullptr, mic.valid ? mic.numChannels : 0, nullptr, 0, n);

        // 4. Outputs: volume, meter, then the device (out_1) or its bridge.
        for (int k = 0; k < kMaxOutputs; ++k)
        {
            auto& oc = *outputs[(size_t) k];
            const auto& os = outputTable.slots[(size_t) k];
            if (! os.valid)
                continue;
            // D41: VoiceChanger off = nothing to the headphones / other outputs
            // (the apps play through Windows); the virtual mic keeps working.
            if (! os.written || (k > 0 && ! outputsLive.load (std::memory_order_relaxed)))
                for (int c = 0; c < 2; ++c)
                    std::fill (oc.buf[c], oc.buf[c] + n, 0.0f);
            if (k == 0 && ! sbMix.silent && ! soundboardInGraphs.load (std::memory_order_relaxed))
                for (int c = 0; c < 2; ++c)   // no Soundboard node anywhere: it still reaches the main output
                {
                    const float* x = c == 0 ? sbL.data() : sbR.data();
                    for (int i = 0; i < n; ++i)
                        oc.buf[c][i] += x[i];
                }
            gainInPlace (oc, oc.buf, 2, n);
            if (k > 0)
            {
                oc.bridge->push (oc.buf, 2, n);
                continue;
            }
            if (outP == nullptr)
                continue;
            for (int c = 0; c < no; ++c)
            {
                float* d = outP[c];
                if (d == nullptr)
                    continue;
                if (no == 1)
                    for (int i = 0; i < n; ++i)
                        d[i] = 0.5f * (oc.buf[0][i] + oc.buf[1][i]);
                else if (c < 2)
                    std::copy (oc.buf[c], oc.buf[c] + n, d);
                else
                    std::fill (d, d + n, 0.0f);
            }
        }
        if (! outputTable.slots[0].valid && outP != nullptr)
            for (int c = 0; c < no; ++c)
                if (outP[c] != nullptr)
                    std::fill (outP[c], outP[c] + n, 0.0f);
        sbMix.valid = false;
    }
}

namespace {
float channelTarget (float db, bool mute) noexcept
{
    return mute || db <= -60.0f ? 0.0f : std::pow (10.0f, db * 0.05f);
}
} // namespace

const float* const* AudioEngine::channelGain (Channel& c, const float* const* src, int numSrc, int n, int& numOut) noexcept
{
    // REAL-TIME CRITICAL. Unity: the input is passed on untouched (bit-exact).
    const float target = channelTarget (c.gainDb.load (std::memory_order_relaxed), c.mute.load (std::memory_order_relaxed));
    if (target == 1.0f && c.appliedGain == 1.0f)
    {
        c.meter.pushBlock (src, numSrc, n);
        numOut = numSrc;
        return src;
    }
    const float from = c.appliedGain, step = (target - from) / (float) std::max (1, n);
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = src != nullptr && numSrc > 0 ? src[std::min (ch, numSrc - 1)] : nullptr;
        float* d = c.buf[ch];
        for (int i = 0; i < n; ++i)
            d[i] = x != nullptr ? x[i] * (from + step * (float) (i + 1)) : 0.0f;
    }
    c.appliedGain = target;
    c.meter.pushBlock (c.buf, 2, n);
    numOut = 2;
    return c.buf;
}

void AudioEngine::gainInPlace (Channel& c, float* const* d, int numD, int n) noexcept
{
    const float target = channelTarget (c.gainDb.load (std::memory_order_relaxed), c.mute.load (std::memory_order_relaxed));
    if (target != 1.0f || c.appliedGain != 1.0f)
    {
        const float from = c.appliedGain, step = (target - from) / (float) std::max (1, n);
        for (int ch = 0; ch < numD; ++ch)
            if (float* x = d[ch])
                for (int i = 0; i < n; ++i)
                    x[i] *= from + step * (float) (i + 1);
        c.appliedGain = target;
    }
    c.meter.pushBlock (d, numD, n);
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
    prepareRuntimes (device->getCurrentSampleRate(), juce::jmax (1024, device->getCurrentBufferSizeSamples()));
    for (auto* c : allSlots())
            if (c->used && c->bridge != nullptr)
            {
                if (c->kind == ChannelKind::output)
                    c->bridge->setProducerFormat (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
                else
                    c->bridge->prepareConsumer (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
            }
    for (auto& t : taps)
        if (t->used && t->bridge != nullptr)
            t->bridge->prepareConsumer (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
}

void AudioEngine::audioDeviceStopped()
{
    for (auto& c : sources)
        if (c->bridge != nullptr)
            c->bridge->stopConsumer();
    for (auto& t : taps)
        if (t->bridge != nullptr)
            t->bridge->stopConsumer();
}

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

    // The main output's default name says what it is (D38).
    auto& out1 = *outputs[0];
    if (out1.name == "Main output" && DeviceModePolicy::looksLikeVirtualCable (activeOutput.toStdString()))
        out1.name = "Virtual mic";
    if (pendingAppsOutput)
    {
        // Master (every app) plays on a real device: a second output when the
        // main output is the virtual cable, else the main output itself.
        pendingAppsOutput = false;
        auto g = graph.snapshotGraph();
        if (! DeviceModePolicy::looksLikeVirtualCable (activeOutput.toStdString()) && activeOutput.isNotEmpty())
            maingraph::setDirectRoute (g, masterId, "out_1", true);
        else if (const auto device = defaultAppsDevice(); device.isNotEmpty())
        {
            auto& o = openOutput (1, "Headphones");
            setChannelDevice (o.id, device);
            maingraph::setDirectRoute (g, masterId, o.id, true);
        }
        applyGraphEdit (g);
    }

    started = true;
    restoreMutedApps();
    rescanApps();   // every app plays through its channel (D38)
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
    // Every effect AND every other bypassable node (triggers, actions), inside
    // subgraphs too: with Bypass on, everything plays plain.
    const bool b = bypassed.load();
    for (const auto& spec : graph.getFlatGraph().nodes)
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
    std::vector<float> l (n), r (n), ol (n), orr (n);
    const float* in[2] { l.data(), r.data() };
    float* out[2] { ol.data(), orr.data() };
    if (! graph.isPrepared())
        graph.prepare (48000.0, n);
    for (int i = 0; i < 4; ++i)   // fade-out + fade-in of a pending swap
        graph.process (in, 2, out, 2, n);
    graph.collectGarbage();
}

std::vector<NodeSpec> AudioEngine::getAdjustableNodes() const
{
    const auto flat = flattenSubgraphs (graph.snapshotGraph());
    return flat ? voice::adjustableNodes (flat->graph) : std::vector<NodeSpec> {};
}

juce::String AudioEngine::setCustomGraph (const NodeGraph& g)
{
    const auto issues = GraphRules::check (g);
    if (GraphRules::hasErrors (issues))
        return juce::String (GraphRules::firstError (issues));
    if (const auto error = graph.setGraph (g); ! error.empty())
        return juce::String (error);
    graphProblem.clear();
    graphChanged();
    lastGraphCheck = 0.0;   // persist on the next tick
    return {};
}

bool AudioEngine::applyGraphEdit (const NodeGraph& g)
{
    return setCustomGraph (g).isEmpty();
}

void AudioEngine::graphChanged()
{
    // After any change to the main graph: bypass state for new nodes, the
    // soundboard fallback, the mic mute, which apps are recorded.
    applyBypassToEffects();
    bool sb = false;   // no Soundboard input / node anywhere (tests, very old graphs): the main output still plays it
    for (const auto& n : graph.getFlatGraph().nodes)
        sb = sb || n.type == "soundboard_source" || (n.type == "input" && maingraph::sourceOf (n) == kSoundboardSourceId);
    soundboardInGraphs.store (sb, std::memory_order_relaxed);
    ++channelsChange;
    if (started)
        updateTaps();
}

juce::String AudioEngine::applyLibraryVoice (const std::string& id)
{
    const auto* p = library.find (id);
    if (p == nullptr)
        return "That graph is no longer in My Library.";
    auto g = graph.snapshotGraph();
    const auto standalone = p->isGraphVoice() ? *p->graph : voice::buildGraph (p->effects);
    if (! maingraph::setVoice (g, standalone, p->name.toStdString()))
        return "The Voice node isn't a subgraph.";
    if (const auto error = setCustomGraph (g); error.isNotEmpty())
        return error;
    library.setActiveId (id);
    return {};
}

juce::String AudioEngine::getVoiceName() const
{
    const auto& g = graph.getGraph();
    if (const auto* n = g.findNode (maingraph::voiceNodeId); n != nullptr && n->type == "subgraph")
        if (auto it = n->props.find ("def"); it != n->props.end())
            if (const auto* d = g.findSubgraph (it->second))
                return juce::String (d->name);
    return {};
}

std::string AudioEngine::saveSubgraphToLibrary (const std::string& defId, const juce::String& name)
{
    const auto snap = graph.snapshotGraph();
    if (snap.findSubgraph (defId) == nullptr)
        return {};
    return library.addGraphVoice (name, maingraph::definitionAsGraph (snap, defId));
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
    saveChannelsIfChanged (false);
}

void AudioEngine::saveNow()
{
    lastGraphCheck = -1.0e9;
    saveGraphIfChanged (nowSeconds());
    saveSoundboardIfChanged (false);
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
        // Voice hotkeys (and triggers) switch the main graph's Voice subgraph (D38).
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
        const auto error = id.empty() ? juce::String ("My Library is empty.") : applyLibraryVoice (id);
        if (error.isNotEmpty())
            what = "Couldn't load the voice: " + error;
        else if (const auto* p = library.find (id))
            what = "Voice: " + p->name;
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
                soundboard.play (pad->settings.id, a.bus);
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
        tickChannels (now);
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
    sources[0]->mute.store (shouldMute, std::memory_order_relaxed);   // the microphone channel, before the graph (D38)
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
      << "Main graph: " << (int) graph.getGraph().nodes.size() << " nodes (" << (int) graph.getFlatGraph().nodes.size() << " with subgraphs), voice \"" << getVoiceName() << "\", "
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

//==============================================================================
// Channels and outputs (D38)

NodeContext AudioEngine::channelContext()
{
    return NodeContext { &soundboard, &actionQueue, &sbMix, &inputTable, &outputTable };
}

std::vector<AudioEngine::Channel*> AudioEngine::allSlots() const
{
    std::vector<Channel*> all;
    for (const auto& c : sources)
        all.push_back (c.get());
    for (const auto& c : outputs)
        all.push_back (c.get());
    return all;
}

AudioEngine::Channel* AudioEngine::findChannel (const std::string& id) const
{
    for (auto* c : allSlots())
            if (c->used && c->id == id)
                return c;
    return nullptr;
}

void AudioEngine::prepareChannel (Channel& c)
{
    // The audio thread doesn't run this channel (inactive or stopped device).
    if (blockCap <= 0)
        return;
    c.l.assign ((size_t) blockCap, 0.0f);
    c.r.assign ((size_t) blockCap, 0.0f);
    c.buf[0] = c.l.data();
    c.buf[1] = c.r.data();
}

void AudioEngine::prepareRuntimes (double rate, int cap)
{
    // Device stopped (or never started): nothing runs on the audio thread.
    blockRate = rate;
    blockCap = std::max (1, cap);
    sbL.assign ((size_t) blockCap, 0.0f);
    sbR.assign ((size_t) blockCap, 0.0f);
    graph.prepare (rate, blockCap);
    for (auto* c : allSlots())
            if (c->used)
            {
                prepareChannel (*c);
                c->active.store (true, std::memory_order_release);
            }
    for (auto& t : taps)
        if (t->used)
        {
            prepareTap (*t);
            t->active.store (true, std::memory_order_release);
        }
}

void AudioEngine::waitForAudioBlock()
{
    // After a channel was deactivated: let a running callback finish with it.
    if (! isDeviceRunning())
        return;
    const auto start = audioBlocks.load (std::memory_order_acquire);
    const double until = nowSeconds() + 0.2;
    while (audioBlocks.load (std::memory_order_acquire) - start < 2 && nowSeconds() < until)
        juce::Thread::sleep (1);
}

std::vector<AudioEngine::ChannelInfo> AudioEngine::getChannels() const
{
    std::vector<ChannelInfo> out;
    const auto& g = graph.getGraph();
    for (auto* c : allSlots())
        {
            if (c == nullptr || ! c->used)
                continue;
            ChannelInfo i;
            i.id = c->id;
            i.name = c->name;
            i.kind = c->kind;
            i.main = c->slot == 0 && c->kind != ChannelKind::apps;
            i.master = c->id == masterId;
            i.device = ! i.main ? c->device : c->kind == ChannelKind::input ? activeInput : activeOutput;
            i.gainDb = c->gainDb.load();
            i.muted = c->mute.load();
            if (c->kind != ChannelKind::output)
                i.routes = maingraph::routesFrom (g, c->id);
            if (i.main)
            {
                i.running = isDeviceRunning();
                i.status = i.running ? juce::String ("Main device (Settings > Audio)") : juce::String ("The main device isn't running");
            }
            else if (c->output != nullptr)
            {
                const auto st = c->output->getStatus();
                i.running = st.state == MonitorOutput::State::running;
                i.bridgeMs = st.bridgeMs;
                i.status = i.running ? "Running, +" + juce::String (st.bridgeMs, 1) + " ms clock bridge"
                         : st.state == MonitorOutput::State::sameAsMain ? juce::String ("This is the main output's device: pick another one.")
                         : st.state == MonitorOutput::State::notChosen ? juce::String ("Choose an output device.")
                         : st.message.replace ("monitor", "output").replace ("Monitor", "Output");
            }
            else if (c->capture != nullptr)
            {
                const auto st = c->capture->getStatus();
                i.running = st.state == ChannelInput::State::running;
                i.bridgeMs = st.bridgeMs;
                i.status = i.running ? "Running, +" + juce::String (st.bridgeMs, 1) + " ms clock bridge" : st.message;
            }
            else if (c->kind == ChannelKind::apps)
            {
                i.running = runApps && apps::isCaptureSupported();
                i.status = ! apps::isCaptureSupported() ? juce::String ("Recording apps needs Windows 10 version 2004 or later.")
                         : ! runApps ? juce::String ("VoiceChanger is off: apps play normally through Windows.")
                         : i.routes.empty() ? juce::String ("Not connected to an output in the graph: these apps are silent while VoiceChanger is on.")
                                            : juce::String();
            }
            out.push_back (std::move (i));
        }
    return out;
}

juce::String AudioEngine::getChannelName (const std::string& id) const
{
    const auto* c = findChannel (id);
    return c != nullptr ? c->name : juce::String();
}

AudioEngine::Channel& AudioEngine::openSource (int k, ChannelKind kind, const juce::String& name)
{
    auto& c = *sources[(size_t) k];
    if (c.used)
        return c;
    c.kind = kind;
    c.name = name.trim().isNotEmpty() ? name.trim().substring (0, 40)
           : kind == ChannelKind::input ? "Input " + juce::String (k + 1)
                                        : "Apps " + juce::String (k - InputChannelTable::kMasterSlot + 1);
    c.device = {};
    if (kind == ChannelKind::input)
    {
        if (c.bridge == nullptr)
            c.bridge = std::make_unique<MonitorBridge>();
        c.capture = std::make_unique<ChannelInput> (*c.bridge, channelDeviceTypes);
        if (auto* d = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr)
            c.bridge->prepareConsumer (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples());
    }
    prepareChannel (c);
    c.used = true;
    c.active.store (blockCap > 0, std::memory_order_release);   // else: when the device starts
    ++channelsChange;
    return c;
}

AudioEngine::Channel& AudioEngine::openOutput (int k, const juce::String& name)
{
    auto& c = *outputs[(size_t) k];
    if (c.used)
        return c;
    c.name = name.trim().isNotEmpty() ? name.trim().substring (0, 40) : "Output " + juce::String (k + 1);
    c.device = {};
    if (c.bridge == nullptr)
        c.bridge = std::make_unique<MonitorBridge>();
    c.output = std::make_unique<MonitorOutput> (*c.bridge, channelDeviceTypes);
    c.output->setPreference ({ true, {}, 0.0f });
    if (auto* d = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr)
        c.bridge->setProducerFormat (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples());
    prepareChannel (c);
    c.used = true;
    c.active.store (blockCap > 0, std::memory_order_release);
    ++channelsChange;
    return c;
}

void AudioEngine::closeChannel (Channel& c)
{
    c.active.store (false, std::memory_order_release);
    waitForAudioBlock();
    if (c.output != nullptr)
        c.output->close();
    if (c.capture != nullptr)
        c.capture->close();
    c.output.reset();
    c.capture.reset();
    if (c.bridge != nullptr && c.kind == ChannelKind::input)
        c.bridge->stopConsumer();
    c.gainDb.store (0.0f);
    c.mute.store (false);
    c.appliedGain = 1.0f;
    c.device = {};
    c.used = false;
    ++channelsChange;
}

std::string AudioEngine::addChannel (ChannelKind kind, const juce::String& name)
{
    Channel* added = nullptr;
    if (kind == ChannelKind::output)
    {
        for (int k = 1; k < kMaxOutputs && added == nullptr; ++k)
            if (! outputs[(size_t) k]->used)
                added = &openOutput (k, name);
    }
    else
    {
        const int from = kind == ChannelKind::input ? 1 : InputChannelTable::kMasterSlot + 1;
        const int to = kind == ChannelKind::input ? kMaxInputs : kMaxSources;
        for (int k = from; k < to && added == nullptr; ++k)
            if (! sources[(size_t) k]->used)
                added = &openSource (k, kind, name);
    }
    if (added == nullptr)
        return {};
    auto g = graph.snapshotGraph();
    if (kind == ChannelKind::apps)
    {
        // Heard where Master is heard, so moving an app here doesn't silence it.
        const auto masterRoutes = maingraph::routesFrom (g, masterId);
        for (const auto& r : masterRoutes)
            maingraph::setDirectRoute (g, added->id, r.output, true);
        if (masterRoutes.empty())
            maingraph::addChannelNode (g, added->id);
    }
    else
        maingraph::addChannelNode (g, added->id);
    applyGraphEdit (g);
    return added->id;
}

bool AudioEngine::removeChannel (const std::string& id)
{
    auto* c = findChannel (id);
    if (c == nullptr || id == "in_1" || id == "out_1" || id == masterId)
        return false;
    appRoutes.erase (std::remove_if (appRoutes.begin(), appRoutes.end(), [&id] (const AppRoute& r) { return r.channel == id; }),
                     appRoutes.end());   // its apps go back to Master
    closeChannel (*c);
    auto g = graph.snapshotGraph();
    maingraph::removeChannelNodes (g, id);
    applyGraphEdit (g);
    ++appsChange;
    updateTaps();
    return true;
}

bool AudioEngine::renameChannel (const std::string& id, const juce::String& name)
{
    auto* c = findChannel (id);
    if (c == nullptr || name.trim().isEmpty())
        return false;
    c->name = name.trim().substring (0, 40);
    ++channelsChange;
    return true;
}

bool AudioEngine::setChannelDevice (const std::string& id, const juce::String& device)
{
    auto* c = findChannel (id);
    if (c == nullptr || c->slot == 0 || c->kind == ChannelKind::apps)
        return false;
    c->device = device;
    if (c->output != nullptr)
        c->output->setPreference ({ true, device, 0.0f });
    if (c->capture != nullptr)
        c->capture->setDevice (device);
    ++channelsChange;
    return true;
}

bool AudioEngine::setRoute (const std::string& sourceId, const std::string& outputId, bool on)
{
    const auto* src = findChannel (sourceId);
    const auto* dst = findChannel (outputId);
    if (src == nullptr || dst == nullptr || src->kind == ChannelKind::output || dst->kind != ChannelKind::output)
        return false;
    auto g = graph.snapshotGraph();
    if (! maingraph::setDirectRoute (g, sourceId, outputId, on))
        return false;
    return applyGraphEdit (g);
}

bool AudioEngine::setChannelGain (const std::string& id, float db)
{
    auto* c = findChannel (id);
    if (c == nullptr)
        return false;
    c->gainDb.store (juce::jlimit (-60.0f, 12.0f, db), std::memory_order_relaxed);
    return true;
}

bool AudioEngine::setChannelMute (const std::string& id, bool mute)
{
    auto* c = findChannel (id);
    if (c == nullptr)
        return false;
    if (id == "in_1")
        setMuted (mute);
    else
        c->mute.store (mute, std::memory_order_relaxed);
    ++channelsChange;
    return true;
}

StereoLevelMeter* AudioEngine::getChannelMeter (const std::string& id)
{
    auto* c = findChannel (id);
    return c != nullptr ? &c->meter : nullptr;
}

juce::StringArray AudioEngine::getChannelDevices (bool input)
{
    for (auto* c : allSlots())
    {
        if (input && c->capture != nullptr)
            return c->capture->getAvailableDevices();
        if (! input && c->output != nullptr)
            return c->output->getAvailableDevices();
    }
    if (! input)
        return monitor->getAvailableDevices();
    MonitorBridge probeBridge;
    ChannelInput probe (probeBridge, channelDeviceTypes);
    return probe.getAvailableDevices();
}

juce::String AudioEngine::defaultAppsDevice()
{
    // A real device for the apps: not the main output (often the virtual
    // cable), not another virtual cable, not used by another output.
    for (const auto& d : getChannelDevices (false))
    {
        if (d == activeOutput || DeviceModePolicy::looksLikeVirtualCable (d.toStdString()))
            continue;
        const bool taken = std::any_of (outputs.begin(), outputs.end(), [&d] (const auto& c) { return c->used && c->device == d; });
        if (! taken)
            return d;
    }
    return {};
}

void AudioEngine::tickChannels (double now)
{
    graph.collectGarbage();
    auto* device = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr;
    const double rate = device != nullptr ? device->getCurrentSampleRate() : 0.0;
    const double inMs = device != nullptr && rate > 0.0 ? device->getInputLatencyInSamples() * 1000.0 / rate : 0.0;
    const double appMs = rate > 0.0 ? graph.getLatencySamples() * 1000.0 / rate : 0.0;
    for (auto& c : sources)
        if (c->used && c->capture != nullptr)
            c->capture->tick (now, device != nullptr ? activeInput : juce::String(), rate);
    for (auto& c : outputs)
        if (c->used && c->output != nullptr)
            c->output->tick (now, device != nullptr ? activeOutput : juce::String(), rate, inMs, appMs);
    bool soundChanged = false;
    for (auto& t : taps)
        if (t->used && t->input != nullptr)
        {
            t->input->tick (now, device != nullptr ? activeInput : juce::String(), rate);
            if (t->peak.exchange (0.0f, std::memory_order_relaxed) > 1.0e-5f)
                t->lastSoundAt = now;
            const bool sounding = now - t->lastSoundAt < 1.5;
            soundChanged = soundChanged || sounding != t->sounding;
            t->sounding = sounding;
        }
    if (soundChanged)
        ++appsChange;
    if (now - lastAppScan >= 2.0)
        rescanApps();
}

//==============================================================================
// channels.json (schema 2, D38)

juce::var AudioEngine::channelsToVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", 2);
    root->setProperty ("runApps", runApps);
    juce::Array<juce::var> list;
    for (auto* c : allSlots())
        {
            if (c == nullptr || ! c->used)
                continue;
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", juce::String (c->id));
            o->setProperty ("name", c->name);
            if (c->slot > 0 && c->kind != ChannelKind::apps)
                o->setProperty ("device", c->device);
            if (c->gainDb.load() != 0.0f)
                o->setProperty ("gainDb", c->gainDb.load());
            if (c->mute.load() && c->id != "in_1")   // the mic mute lives in settings.json
                o->setProperty ("muted", true);
            list.add (juce::var (o));
        }
    root->setProperty ("channels", list);
    juce::Array<juce::var> appList;
    for (const auto& r : appRoutes)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("exe", r.exe);
        o->setProperty ("channel", juce::String (r.channel));
        if (const auto known = appNames.find (r.exe.toLowerCase()); known != appNames.end())
            o->setProperty ("name", known->second);   // shown while the app isn't running
        appList.add (juce::var (o));
    }
    root->setProperty ("apps", appList);
    return juce::var (root);
}

void AudioEngine::loadChannels (bool& legacy)
{
    legacy = false;
    if (! channelsFile.existsAsFile())
        return;
    const auto v = juce::JSON::parse (channelsFile.loadFileAsString());
    if (! v.isObject())
        return;
    const int schema = (int) v.getProperty ("schemaVersion", 1);
    if (schema < 2)
    {
        legacy = true;   // v0.4 - v0.6: migrated with the old graph (migrateLegacy)
        return;
    }
    if (schema > 2)
        return;   // a newer version's file: defaults, and it isn't overwritten until something changes
    runApps = (bool) v.getProperty ("runApps", true);
    outputsLive.store (runApps, std::memory_order_relaxed);
    if (auto* arr = v.getProperty ("channels", {}).getArray())
        for (const auto& item : *arr)
        {
            const auto id = item.getProperty ("id", "").toString().toStdString();
            const bool output = id.rfind ("out_", 0) == 0;
            const int k = output ? outputSlotOf (id) : sourceSlotOf (id);
            if (k < 0 || id != (output ? outputIdOf (k) : sourceIdOf (k)))
                continue;
            const auto name = item.getProperty ("name", "").toString();
            auto& c = output ? (k == 0 ? *outputs[0] : openOutput (k, name))
                             : (sources[(size_t) k]->used ? *sources[(size_t) k]
                                                          : openSource (k, k < kMaxInputs ? ChannelKind::input : ChannelKind::apps, name));
            if (name.isNotEmpty())
                c.name = name.substring (0, 40);
            if (c.slot > 0 && c.kind != ChannelKind::apps)
                setChannelDevice (c.id, item.getProperty ("device", "").toString());
            c.gainDb.store (juce::jlimit (-60.0f, 12.0f, (float) (double) item.getProperty ("gainDb", 0.0)));
            if (c.id != "in_1")
                c.mute.store ((bool) item.getProperty ("muted", false));
        }
    appRoutes.clear();
    if (auto* arr = v.getProperty ("apps", {}).getArray())
        for (const auto& item : *arr)
        {
            AppRoute r;
            r.exe = item.getProperty ("exe", "").toString().substring (0, 260);
            r.channel = item.getProperty ("channel", "").toString().toStdString();
            if (const auto name = item.getProperty ("name", "").toString().substring (0, 40); name.isNotEmpty() && r.exe.isNotEmpty())
                appNames[r.exe.toLowerCase()] = name;
            const auto* c = findChannel (r.channel);
            if (r.exe.isNotEmpty() && c != nullptr && c->kind == ChannelKind::apps && r.channel != masterId && findRoute (r.exe) == nullptr)
                appRoutes.push_back (r);
        }
    lastSavedChannels = juce::JSON::toString (channelsToVar());
}

void AudioEngine::migrateLegacy (const juce::var& v1, const NodeGraph& voice)
{
    // v0.4 - v0.6 (D30 / D35): every channel ran its own graph. Now (D38) one
    // main graph: the main output's voice becomes the Voice subgraph, each
    // extra output's graph a subgraph between the mic and that output, the
    // mic's own graph (if any) a "Microphone cleanup" subgraph after it. Apps
    // that were on channels go back to Master; Master's device becomes an
    // output called Headphones.
    auto main = maingraph::buildDefault ({});
    maingraph::replaceDefinition (main, maingraph::voiceNodeId, voice, "Voice");
    const auto* arr = v1.getProperty ("channels", {}).getArray();
    auto parsedGraph = [] (const juce::var& item) -> std::optional<NodeGraph>
    {
        const auto g = item.getProperty ("graph", {});
        return g.isObject() ? NodeGraph::fromVar (g) : std::nullopt;
    };
    auto applyLevels = [] (Channel& c, const juce::var& item)
    {
        c.gainDb.store (juce::jlimit (-60.0f, 12.0f, (float) (double) item.getProperty ("gainDb", 0.0)));
        if (c.id != "in_1")
            c.mute.store ((bool) item.getProperty ("muted", false));
    };
    std::string micHead = "in_1";
    float y = maingraph::nodesOf (main, masterId).empty() ? 240.0f : main.findNode (masterId)->y + 120.0f;
    juce::var masterItem;
    if (arr != nullptr)
    {
        for (const auto& item : *arr)   // the microphone first: other paths start after its cleanup
            if (item.getProperty ("id", "").toString() == "in_1")
            {
                applyLevels (*sources[0], item);
                if (auto g = parsedGraph (item); g && g->nodes.size() > 2)
                {
                    const auto def = maingraph::addAsDefinition (main, *g, "Microphone cleanup");
                    main.addNode ("mic_fx", "subgraph", 120.0f, -120.0f).props["def"] = def;
                    for (auto& c : main.connections)
                        if (c.from.node == "in_1")
                            c.from.node = "mic_fx";
                    main.connect ("in_1", 0, "mic_fx", 0);
                    micHead = "mic_fx";
                }
            }
        for (const auto& item : *arr)
        {
            const auto id = item.getProperty ("id", "").toString().toStdString();
            const auto name = item.getProperty ("name", "").toString();
            const auto device = item.getProperty ("device", "").toString();
            if (id == masterId)
                masterItem = item;
            else if (id == "out_1")
            {
                if (name.isNotEmpty())
                    outputs[0]->name = name.substring (0, 40);
                applyLevels (*outputs[0], item);
            }
            else if (id.rfind ("in_", 0) == 0 && id != "in_1")
            {
                const int k = sourceSlotOf (id);
                if (k <= 0 || k >= kMaxInputs || device.startsWith ("app:"))
                    continue;   // v0.5 app channels: the apps are on Master now
                auto& c = openSource (k, ChannelKind::input, name);
                setChannelDevice (c.id, device);
                applyLevels (c, item);
                maingraph::addChannelNode (main, c.id);
            }
            else if (id.rfind ("out_", 0) == 0 && id != "out_1")
            {
                const int k = outputSlotOf (id);
                if (k <= 0 || device.isEmpty())
                    continue;   // an output without a device played nowhere: not worth a confusing empty row
                auto& c = openOutput (k, name);
                setChannelDevice (c.id, device);
                applyLevels (c, item);
                const auto outNode = maingraph::addChannelNode (main, c.id);
                main.findNode (outNode)->y = y;
                if (auto g = parsedGraph (item))
                {
                    const auto def = maingraph::addAsDefinition (main, *g, c.name.toStdString() + " graph");
                    const auto inst = maingraph::freeNodeId (main, "fx_" + c.id);
                    main.addNode (inst, "subgraph", 240.0f, y).props["def"] = def;
                    main.connect (micHead, 0, inst, 0);
                    main.connect (inst, 0, outNode, 0);
                }
                else
                    main.connect (micHead, 0, outNode, 0);
                y += 120.0f;
            }
        }
    }
    pendingAppsOutput = true;
    if (masterItem.isObject())
    {
        auto& m = *sources[(size_t) InputChannelTable::kMasterSlot];
        applyLevels (m, masterItem);
        const auto device = masterItem.getProperty ("device", "").toString();
        const bool taken = std::any_of (outputs.begin(), outputs.end(), [&device] (const auto& c) { return c->used && c->device == device; });
        if (device.isNotEmpty() && ! taken)
            for (int k = 1; k < kMaxOutputs; ++k)
                if (! outputs[(size_t) k]->used)
                {
                    auto& o = openOutput (k, "Headphones");
                    setChannelDevice (o.id, device);
                    maingraph::setDirectRoute (main, masterId, o.id, true);
                    pendingAppsOutput = false;
                    break;
                }
    }
    maingraph::ensureSoundboardInput (main);
    if (const auto error = graph.setGraph (main); ! error.empty())
    {
        graph.setGraph (maingraph::buildDefault ({}));
        graphProblem = "Your old channel graphs couldn't be combined into the main graph (" + juce::String (error)
                       + "). They are kept in " + graphFile.getFileNameWithoutExtension() + ".v0.6.json.";
    }
    lastSavedGraph = {};       // saved on the first tick
    lastSavedChannels = {};
}

void AudioEngine::saveChannelsIfChanged (bool force)
{
    if (! started && ! force)
        return;
    const auto json = juce::JSON::toString (channelsToVar());
    if (json != lastSavedChannels && channelsFile.replaceWithText (json))
        lastSavedChannels = json;
}

//==============================================================================
// Apps (D38)

AudioEngine::AppRoute* AudioEngine::findRoute (const juce::String& exe)
{
    for (auto& r : appRoutes)
        if (r.exe.equalsIgnoreCase (exe))
            return &r;
    return nullptr;
}

void AudioEngine::rescanApps()
{
    lastAppScan = nowSeconds();
    auto now = apps::list();
    auto key = [] (const std::vector<apps::AudioApp>& l)
    {
        juce::String k;
        for (const auto& a : l)
            k << a.exe << (a.playing ? "+" : "-") << ";";
        return k;
    };
    const bool changed = key (now) != key (playingApps);
    for (const auto& a : now)
        if (a.name.isNotEmpty())
            appNames[a.exe.toLowerCase()] = a.name;
    playingApps = std::move (now);
    if (changed)
        ++appsChange;
    updateTaps();
}

std::vector<AudioEngine::AppInfo> AudioEngine::getApps() const
{
    std::vector<AppInfo> out;
    auto fill = [this] (const juce::String& exe, AppInfo& i)
    {
        for (const auto& r : appRoutes)
            if (r.exe.equalsIgnoreCase (exe))
                i.channel = r.channel;
        for (const auto& t : taps)
            if (t->used && t->exe.equalsIgnoreCase (exe) && t->input != nullptr)
            {
                const auto st = t->input->getStatus();
                i.captured = st.state == ChannelInput::State::running;
                i.sounding = i.captured && t->sounding;
                i.status = st.message;
            }
    };
    for (const auto& a : playingApps)
    {
        AppInfo i;
        i.exe = a.exe;
        i.name = a.name.isNotEmpty() ? a.name : apps::displayName (a.exe);
        i.playing = a.playing;
        fill (a.exe, i);
        out.push_back (std::move (i));
    }
    for (const auto& r : appRoutes)
    {
        if (std::any_of (out.begin(), out.end(), [&r] (const AppInfo& i) { return i.exe.equalsIgnoreCase (r.exe); }))
            continue;
        AppInfo i;
        i.exe = r.exe;
        const auto known = appNames.find (r.exe.toLowerCase());
        i.name = known != appNames.end() ? known->second : apps::displayName (r.exe);
        fill (r.exe, i);
        out.push_back (std::move (i));
    }
    return out;
}

bool AudioEngine::assignApp (const juce::String& exe, const std::string& channelId)
{
    if (exe.trim().isEmpty())
        return false;
    if (channelId.empty() || channelId == masterId)
    {
        appRoutes.erase (std::remove_if (appRoutes.begin(), appRoutes.end(),
                                         [&exe] (const AppRoute& r) { return r.exe.equalsIgnoreCase (exe); }),
                         appRoutes.end());
    }
    else
    {
        const auto* c = findChannel (channelId);
        if (c == nullptr || c->kind != ChannelKind::apps)
            return false;
        if (auto* r = findRoute (exe))
            r->channel = channelId;
        else
            appRoutes.push_back ({ exe.trim(), channelId });
    }
    ++appsChange;
    ++channelsChange;
    updateTaps();
    return true;
}

void AudioEngine::setRunApps (bool on)
{
    if (on == runApps)
        return;
    runApps = on;
    outputsLive.store (on, std::memory_order_relaxed);
    ++appsChange;
    ++channelsChange;
    updateTaps();
}

bool AudioEngine::canRecordApps() const
{
    return apps::isCaptureSupported();
}

void AudioEngine::prepareTap (AppTap& t)
{
    if (blockCap <= 0)
        return;
    t.l.assign ((size_t) blockCap, 0.0f);
    t.r.assign ((size_t) blockCap, 0.0f);
    t.buf[0] = t.l.data();
    t.buf[1] = t.r.data();
}

void AudioEngine::releaseTap (AppTap& t)
{
    t.active.store (false, std::memory_order_release);
    waitForAudioBlock();
    if (t.input != nullptr)
        t.input->close();
    t.input.reset();   // gives the app its Windows volume back
    t.peak.store (0.0f);
    t.lastSoundAt = -100.0;
    t.sounding = false;
    if (t.bridge != nullptr)
        t.bridge->stopConsumer();
    t.source.store (-1);
    t.used = false;
    t.exe = {};
}

void AudioEngine::updateTaps()
{
    // D41: while VoiceChanger is on, EVERY playing app is recorded and plays
    // only through its channel (Master unless moved): a channel the graph
    // doesn't send anywhere is silent. Off: no app is recorded (Windows plays
    // them all normally).
    struct Want { juce::String exe; int source = -1; };
    std::vector<Want> want;
    auto channelOf = [this] (const juce::String& exe)
    {
        const auto* r = findRoute (exe);
        return r != nullptr && findChannel (r->channel) != nullptr ? r->channel : std::string (masterId);
    };
    auto consider = [&] (const juce::String& exe)
    {
        if (std::any_of (want.begin(), want.end(), [&exe] (const Want& w) { return w.exe.equalsIgnoreCase (exe); }))
            return;
        const auto ch = channelOf (exe);
        want.push_back ({ exe, sourceSlotOf (ch) });
    };
    if (runApps)
    {
        for (const auto& a : playingApps)
            consider (a.exe);
        for (const auto& r : appRoutes)
            consider (r.exe);
    }
    if (want.size() > (size_t) kMaxTaps)
        want.resize ((size_t) kMaxTaps);

    // Stop recording what isn't wanted any more.
    for (auto& t : taps)
        if (t->used && std::none_of (want.begin(), want.end(), [&t] (const Want& w) { return w.exe.equalsIgnoreCase (t->exe); }))
            releaseTap (*t);
    auto* device = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr;
    for (const auto& w : want)
    {
        AppTap* tap = nullptr;
        for (auto& t : taps)
            if (t->used && t->exe.equalsIgnoreCase (w.exe))
                tap = t.get();
        if (tap == nullptr)
        {
            for (auto& t : taps)
                if (! t->used)
                {
                    tap = t.get();
                    break;
                }
            if (tap == nullptr)
                break;
            tap->used = true;
            tap->exe = w.exe;
            if (tap->bridge == nullptr)
                tap->bridge = std::make_unique<MonitorBridge>();
            if (device != nullptr)
                tap->bridge->prepareConsumer (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
            tap->input = std::make_unique<ChannelInput> (*tap->bridge, channelDeviceTypes);
            tap->input->setDevice ("app:" + w.exe);
            tap->input->setTurnDownApp (true);   // heard only through VoiceChanger (D39)
            tap->muteInWindows = true;
            prepareTap (*tap);
        }
        tap->source.store (w.source, std::memory_order_relaxed);
        tap->active.store (blockCap > 0, std::memory_order_release);
    }

    // Remember what we muted: after a crash the next start unmutes it.
    juce::StringArray mutedNow;
    for (const auto& t : taps)
        if (t->used && t->muteInWindows)
            mutedNow.add (t->exe);
    if (started && mutedNow != mutedAppsSaved && mutedAppsFile != juce::File())
    {
        mutedAppsSaved = mutedNow;
        if (mutedNow.isEmpty())
            mutedAppsFile.deleteFile();
        else
            mutedAppsFile.replaceWithText (mutedNow.joinIntoString ("\n"));
    }
}

void AudioEngine::restoreMutedApps()
{
    // Apps we had turned down (or, before 0.7.1, muted) when the app last quit
    // or crashed play normally again.
    if (mutedAppsFile == juce::File() || ! mutedAppsFile.existsAsFile())
        return;
    juce::StringArray list;
    list.addLines (mutedAppsFile.loadFileAsString());
    for (const auto& exe : list)
        if (exe.trim().isNotEmpty())
            apps::setAppTurnedDown (exe.trim(), false);
    mutedAppsFile.deleteFile();
}


} // namespace vc
