#include "AudioEngine.h"
#include "app/AppAudio.h"

#include <cstring>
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
      graph (builtinNodeRegistry(), NodeContext { &soundboard, &actionQueue, &sbMix, &inputTable }),
      graphFile (graphFileToUse == juce::File() ? GraphPersistence::defaultFile() : graphFileToUse)
{
    monitor = std::make_unique<MonitorOutput> (monitorBridge, deviceTypes);
    channelDeviceTypes = deviceTypes;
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
    lastSavedGraph = graph.snapshotGraph().toJson();
    soundboardFile = graphFileToUse == juce::File() ? SoundboardEngine::defaultFile()
                                                   : graphFile.getSiblingFile ("soundboard.json");

    // Channels (D30): in_1 and out_1 always exist; out_1 runs `graph`.
    for (int k = 0; k < kMaxChannels; ++k)
    {
        inSlots[(size_t) k] = std::make_unique<Channel>();
        inSlots[(size_t) k]->input = true;
        inSlots[(size_t) k]->slot = k;
        inSlots[(size_t) k]->id = "in_" + std::to_string (k + 1);
        outSlots[(size_t) k] = std::make_unique<Channel>();
        outSlots[(size_t) k]->slot = k;
        outSlots[(size_t) k]->id = "out_" + std::to_string (k + 1);
    }
    outSlots[(size_t) masterSlot]->master = true;   // D35: the last output slot is Master
    outSlots[(size_t) masterSlot]->id = masterId;
    for (auto& t : taps)
        t = std::make_unique<AppTap>();
    auto& out1 = *outSlots[0];
    out1.rt = &graph;
    out1.name = "Main output";
    out1.custom = live.custom;
    out1.used = true;
    out1.active.store (true);
    auto& in1 = *inSlots[0];
    in1.own = std::make_unique<GraphRuntime> (builtinNodeRegistry(), channelContext());
    in1.rt = in1.own.get();
    in1.name = "Microphone";
    in1.rt->setGraph (defaultChannelGraph (true));
    in1.custom = true;
    in1.used = true;
    in1.active.store (true);
    // channels.json next to graph.json (tests: "<their graph file>.channels.json").
    channelsFile = graphFile.getSiblingFile (graphFile.getFileName() == "graph.json" ? juce::String ("channels.json")
                                                                                   : graphFile.getFileNameWithoutExtension() + ".channels.json");
    mutedAppsFile = graphFile.getSiblingFile (graphFile.getFileName() == "graph.json" ? juce::String ("muted-apps.json")
                                                                                     : graphFile.getFileNameWithoutExtension() + ".muted-apps.json");
    loadChannels();
    if (! outSlots[(size_t) masterSlot]->used)
        openSlot (false, masterSlot, "Master");
    channelGraphChanged (in1);
    channelGraphChanged (out1);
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
    for (int k = 1; k < kMaxChannels; ++k)
    {
        inSlots[(size_t) k]->active.store (false);
        outSlots[(size_t) k]->active.store (false);
        if (inSlots[(size_t) k]->capture != nullptr)
            inSlots[(size_t) k]->capture->close();
        if (outSlots[(size_t) k]->output != nullptr)
            outSlots[(size_t) k]->output->close();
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
    // REAL-TIME CRITICAL: every channel graph for one device block (D30).
    // Blocks larger than the channel buffers run in pieces.
    if (blockCap <= 0)
    {
        graph.process (in, numIn, out, numOut, numSamples);   // not prepared yet (tests): the main graph alone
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

        // 0. Apps on channels (D35): each recorded app, once per block.
        std::uint32_t appsIn = 0, appsOut = 0;
        for (auto& tp : taps)
        {
            auto& t = *tp;
            t.live = t.active.load (std::memory_order_acquire);
            if (! t.live)
                continue;
            t.bridge->pull (t.buf, 2, n);
            appsIn |= t.inMask.load (std::memory_order_relaxed);
            appsOut |= t.outMask.load (std::memory_order_relaxed);
        }
        // Copies a channel's graph input into its own buffer (2 ch) and adds its apps.
        auto withApps = [this, n] (Channel& ch, bool input, const float* const* src, int ns) noexcept
        {
            for (int c = 0; c < 2; ++c)
            {
                const float* x = src != nullptr && ns > 0 ? src[std::min (c, ns - 1)] : nullptr;
                if (x != nullptr)
                {
                    if (x != ch.raw[c])
                        std::copy (x, x + n, ch.raw[c]);
                }
                else
                    std::fill (ch.raw[c], ch.raw[c] + n, 0.0f);
            }
            addTaps (input, ch.slot, ch.raw, n);
        };

        // 1. Input channels: each one's graph cleans up its device. In order, so
        //    an input graph can listen to the input channels before it.
        for (auto& slot : inputTable.slots)
            slot.valid = false;
        for (int k = 0; k < kMaxChannels; ++k)
        {
            auto& ch = *inSlots[(size_t) k];
            auto& slot = inputTable.slots[(size_t) k];
            if (! ch.active.load (std::memory_order_acquire))
            {
                slot.valid = false;
                continue;
            }
            const float* const* raw = inP;
            int nr = in != nullptr ? ni : 0;
            if (k > 0)
            {
                ch.bridge->pull (ch.raw, 2, n);
                raw = ch.raw;
                nr = 2;
            }
            if (((appsIn >> k) & 1u) != 0)
            {
                withApps (ch, true, raw, nr);
                raw = ch.raw;
                nr = 2;
            }
            const float* const* processed = raw;
            int np = nr;
            if (! ch.passthrough.load (std::memory_order_relaxed))
            {
                ch.rt->process (raw, nr, ch.buf, 2, n);
                processed = ch.buf;
                np = 2;
            }
            slot.channels = channelGain (ch, processed, np, n, slot.numChannels);
            slot.numSamples = n;
            slot.valid = true;
        }

        // 2. The soundboard mix, once for every graph.
        sbMix.silent = ! soundboard.render (sbL.data(), sbR.data(), n);
        sbMix.left = sbL.data();
        sbMix.right = sbR.data();
        sbMix.numSamples = n;
        sbMix.valid = true;

        // 3. Output channels. Every graph's own input is in_1's audio (plus the
        //    channel's apps); Master's input is its apps only.
        const auto& main = inputTable.slots[0];
        auto& out1 = *outSlots[0];
        if ((appsOut & 1u) != 0)
        {
            withApps (out1, false, main.channels, main.numChannels);
            graph.process (out1.raw, 2, outP, no, n);
        }
        else
            graph.process (main.channels, main.numChannels, outP, no, n);
        // Input channels sent to an output channel (D32), after its graph.
        auto addSends = [this, n] (int outSlot, float* const* dst, int numDst) noexcept
        {
            if (dst == nullptr)
                return;
            for (int k = 0; k < kMaxChannels; ++k)
            {
                const auto& src = inputTable.slots[(size_t) k];
                if (! src.valid || src.channels == nullptr || src.numChannels <= 0
                    || ((inSlots[(size_t) k]->sendMask.load (std::memory_order_relaxed) >> outSlot) & 1u) == 0)
                    continue;
                for (int c = 0; c < numDst; ++c)
                {
                    float* d = dst[c];
                    const float* x = src.channels[c % src.numChannels];
                    if (d == nullptr || x == nullptr)
                        continue;
                    for (int i = 0; i < n; ++i)
                        d[i] += x[i];
                }
            }
        };
        addSends (0, outP, no);
        if (! sbMix.silent && outP != nullptr && ! soundboardInGraphs.load (std::memory_order_relaxed))
        {
            // No Soundboard node anywhere: the soundboard still reaches the main output.
            for (int c = 0; c < no; ++c)
                if (float* o = outP[c])
                {
                    const float* s = no == 1 ? nullptr : (c % 2 == 0 ? sbL.data() : sbR.data());
                    for (int i = 0; i < n; ++i)
                        o[i] += s != nullptr ? s[i] : 0.5f * (sbL[(size_t) i] + sbR[(size_t) i]);
                }
        }
        if (outP != nullptr)
            gainInPlace (out1, outP, no, n);
        for (int k = 1; k < kMaxChannels; ++k)
        {
            auto& ch = *outSlots[(size_t) k];
            if (! ch.active.load (std::memory_order_acquire))
                continue;
            if (ch.master)
                withApps (ch, false, nullptr, 0);
            else if (((appsOut >> k) & 1u) != 0)
                withApps (ch, false, main.channels, main.numChannels);
            const bool ownInput = ch.master || ((appsOut >> k) & 1u) != 0;
            ch.rt->process (ownInput ? ch.raw : main.channels, ownInput ? 2 : main.numChannels, ch.buf, 2, n);
            addSends (k, ch.buf, 2);
            gainInPlace (ch, ch.buf, 2, n);
            ch.bridge->push (ch.buf, 2, n);
        }
        sbMix.valid = false;
    }
}

void AudioEngine::addTaps (bool input, int slot, float* const* dst, int n) noexcept
{
    const auto bit = 1u << slot;
    for (auto& tp : taps)
    {
        const auto& t = *tp;
        if (! t.live || ((input ? t.inMask : t.outMask).load (std::memory_order_relaxed) & bit) == 0)
            continue;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i)
                dst[c][i] += t.buf[c][i];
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
    const float target = channelTarget (c.gainDb.load (std::memory_order_relaxed),
                                        c.slot != 0 && c.mute.load (std::memory_order_relaxed));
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
    for (int k = 1; k < kMaxChannels; ++k)
    {
        if (auto& in = *inSlots[(size_t) k]; in.used && in.bridge != nullptr)
            in.bridge->prepareConsumer (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
        if (auto& out = *outSlots[(size_t) k]; out.used && out.bridge != nullptr)
            out.bridge->setProducerFormat (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
    }
    for (auto& t : taps)
        if (t->used && t->bridge != nullptr)
            t->bridge->prepareConsumer (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
}

void AudioEngine::audioDeviceStopped()
{
    for (int k = 1; k < kMaxChannels; ++k)
        if (auto& in = *inSlots[(size_t) k]; in.bridge != nullptr)
            in.bridge->stopConsumer();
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
    if (editChannel().libraryVoice.empty())
        editChannel().libraryVoice = library.getActiveId();
    library.setActiveId (editChannel().libraryVoice);
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
            if (c != nullptr && c->used)
                baseline (*c);
    followedLibraryChange = library.getChangeCounter();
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
    restoreMutedApps();
    rescanApps();   // starts recording the apps that are on channels (D35)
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
    // Every effect AND every other bypassable node (triggers, actions): with Bypass
    // on, a graph voice is the plain voice too.
    // Every channel's graph (D30).
    const bool b = bypassed.load();
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
        {
            if (c == nullptr || c->rt == nullptr || ! c->used)
                continue;
            auto& rt = *c->rt;
            for (const auto& spec : rt.getGraph().nodes)
                if (auto node = rt.getNode (spec.id))
                {
                    const auto* info = builtinNodeRegistry().find (spec.type);
                    if ((info != nullptr && info->isUserEffect) || node->isBypassable())
                        node->setSuspended (b);
                }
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
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
        {
            if (c == nullptr || ! c->used || c->rt == nullptr)
                continue;
            auto& rt = *c->rt;
            if (! rt.isPrepared())
                rt.prepare (48000.0, n);
            for (int i = 0; i < 4; ++i)   // fade-out + fade-in of a pending swap
                rt.process (in, 2, out, 2, n);
            rt.collectGarbage();
        }
}

juce::String AudioEngine::setGraphVoice (const NodeGraph& voiceGraph)
{
    VoicePreset p;
    p.graph = voiceGraph;
    return applyPresetOn (editChannel(), p);
}

juce::String AudioEngine::setCustomGraph (const NodeGraph& g)
{
    return setCustomGraphOn (editChannel(), g);
}

juce::String AudioEngine::setCustomGraphOn (Channel& ch, const NodeGraph& g)
{
    const auto issues = GraphRules::check (g);
    if (GraphRules::hasErrors (issues))
        return juce::String (GraphRules::firstError (issues));
    const auto error = ch.rt->setGraph (g);
    if (! error.empty())
        return juce::String (error);
    ch.custom = ch.input || ! voice::isChainGraph (g);
    if (ch.rt == &graph)
        graphProblem.clear();
    applyBypassToEffects();
    channelGraphChanged (ch);
    if (&ch == scratch.get())
        pumpOffline();
    lastGraphCheck = 0.0;   // persist on the next tick
    return {};
}

std::vector<NodeSpec> AudioEngine::getVoiceEffects() const
{
    return voice::effects (editRt().snapshotGraph());
}

std::vector<NodeSpec> AudioEngine::getAdjustableNodes() const
{
    const auto g = editRt().snapshotGraph();
    return isCustomGraph() ? voice::adjustableNodes (g) : voice::effects (g);
}

juce::String AudioEngine::setVoiceEffects (const std::vector<NodeSpec>& effects)
{
    return setVoiceEffectsOn (editChannel(), effects);
}

juce::String AudioEngine::setVoiceEffectsOn (Channel& ch, const std::vector<NodeSpec>& effects)
{
    auto next = voice::buildGraph (effects);
    if (ch.input)
    {
        // An input channel's chain has no soundboard (it reaches every output already).
        next.connections.erase (std::remove_if (next.connections.begin(), next.connections.end(),
                                                [] (const Connection& c) { return c.from.node == chain::soundboard || c.to.node == chain::soundboard; }),
                                next.connections.end());
        next.nodes.erase (std::remove_if (next.nodes.begin(), next.nodes.end(),
                                          [] (const NodeSpec& n) { return n.id == chain::soundboard; }),
                          next.nodes.end());
    }
    // Keep the live values of the fixed nodes (mixer faders, limiter); effects
    // take exactly what the caller passed.
    const auto live = ch.rt->snapshotGraph();
    for (auto& node : next.nodes)
        if (const auto* s = live.findNode (node.id);
            s != nullptr && s->type == node.type
            && std::none_of (effects.begin(), effects.end(), [&] (const NodeSpec& e) { return e.id == node.id; }))
        {
            node.params = s->params;
            node.bypassed = s->bypassed;
        }
    const auto error = ch.rt->setGraph (next);
    if (error.empty())
    {
        ch.custom = ch.input;
        if (ch.rt == &graph)
            graphProblem.clear();
        channelGraphChanged (ch);
        if (&ch == scratch.get())
            pumpOffline();
    }
    applyBypassToEffects();
    lastGraphCheck = 0.0;   // persist on the next tick
    return juce::String (error);
}

juce::String AudioEngine::applyPresetOn (Channel& ch, const VoicePreset& p)
{
    if (! p.isGraphVoice())
        return setVoiceEffectsOn (ch, p.effects);
    auto g = *p.graph;
    const auto live = ch.rt->snapshotGraph();
    for (auto& n : g.nodes)
        if (n.type == "mixer" || n.type == "limiter")
            if (const auto* s = live.findNode (n.id); s != nullptr && s->type == n.type)
                n.params = s->params;
    return setCustomGraphOn (ch, g);
}

//==============================================================================
// Graphs (D31): standalone, autosaved, each channel runs one.

AudioEngine::Channel& AudioEngine::ensureScratch()
{
    if (scratch == nullptr)
    {
        scratch = std::make_unique<Channel>();
        scratch->id = scratchId;
        scratch->name = "Not on a channel";
        // No soundboard, action queue or audio tables: it is never heard and
        // its nodes must never send actions.
        scratch->own = std::make_unique<GraphRuntime> (builtinNodeRegistry(), NodeContext {});
        scratch->rt = scratch->own.get();
        scratch->rt->prepare (blockRate > 0.0 ? blockRate : 48000.0, blockCap > 0 ? blockCap : 512);
        scratch->rt->setGraph (defaultChannelGraph (false));
        pumpOffline();
    }
    return *scratch;
}

void AudioEngine::pumpOffline()
{
    // Message thread: the offline graph is never processed by the audio
    // thread; a few silent blocks complete its plan swap.
    if (scratch == nullptr)
        return;
    auto& rt = *scratch->rt;
    const int n = 256;
    std::vector<float> l ((size_t) n), r ((size_t) n), ol ((size_t) n), orr ((size_t) n);
    const float* in[2] { l.data(), r.data() };
    float* out[2] { ol.data(), orr.data() };
    for (int i = 0; i < 4; ++i)
        rt.process (in, 2, out, 2, n);
    rt.collectGarbage();
}

juce::String AudioEngine::graphJson (const Channel& ch) const
{
    auto g = ch.rt->snapshotGraph();
    if (auto* m = g.findNode (chain::mixer))
        m->params.erase ("mic_mute");   // the Mute switch, not part of the graph
    return juce::JSON::toString (g.toVar(), true);
}

juce::String AudioEngine::entryJson (const VoicePreset& p)
{
    if (p.isGraphVoice())
        return juce::JSON::toString (p.graph->toVar(), true);
    return juce::JSON::toString (voice::buildGraph (p.effects).toVar(), true);
}

void AudioEngine::baseline (Channel& ch)
{
    ch.autosaved = graphJson (ch);
    if (const auto* p = library.find (ch.libraryVoice))
        ch.followed = entryJson (*p);
}

std::string AudioEngine::autosaveEdited()
{
    auto& c = editChannel();
    const auto json = graphJson (c);
    if (json == c.autosaved)
        return c.libraryVoice;
    const auto snap = c.rt->snapshotGraph();
    const auto* p = library.find (c.libraryVoice);
    if (p == nullptr && json == juce::JSON::toString (defaultChannelGraph (c.input).toVar(), true))
    {
        c.autosaved = json;   // a plain new channel: nothing worth saving
        return {};
    }
    const bool asGraph = c.custom || c.input || (p != nullptr && p->isGraphVoice());
    std::string id;
    if (p != nullptr && ! p->builtin)
    {
        id = p->id;
        if (! (asGraph ? library.updateGraphVoice (id, snap) : library.updateVoice (id, voice::effects (snap))))
            return c.libraryVoice;   // invalid right now: retried on the next change
    }
    else
    {
        // A starter is a read-only template, and an unsaved graph has no
        // entry yet: the changes become a new user graph.
        const auto name = p != nullptr ? "My " + p->name
                        : c.slot == 0 && ! c.input && &c != scratch.get() ? juce::String ("My voice")
                                                                          : c.name + " graph";
        id = asGraph ? library.addGraphVoice (name, snap) : library.addChainVoice (name, voice::effects (snap));
        if (id.empty())
        {
            c.autosaved = json;   // library full (shown in the editor); don't retry every second
            autosaveNote = "My Library is full: your changes couldn't be saved. Delete some graphs to make room.";
            ++autosaveNotes;
            return {};
        }
        const auto* added = library.find (id);
        autosaveNote = (p != nullptr ? "\"" + p->name + "\" is a starter graph: your changes were saved as \""
                                     : juce::String ("Saved as \""))
                     + (added != nullptr ? added->name : juce::String()) + "\" in My Library.";
        ++autosaveNotes;
        c.libraryVoice = id;
        library.setActiveId (id);
        ++channelsChange;
    }
    c.autosaved = json;
    if (const auto* now = library.find (id))
        c.followed = entryJson (*now);
    return id;
}

void AudioEngine::followLibrary()
{
    // Other channels running the edited graph pick up its saved changes.
    if (library.getChangeCounter() == followedLibraryChange)
        return;
    followedLibraryChange = library.getChangeCounter();
    auto& edit = editChannel();
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
        {
            if (c == nullptr || ! c->used || c.get() == &edit)
                continue;
            const auto* p = library.find (c->libraryVoice);
            if (p == nullptr || p->builtin)
                continue;
            const auto json = entryJson (*p);
            if (json == c->followed)
                continue;
            c->followed = json;
            const auto preset = *p;
            applyPresetOn (*c, preset);
        }
}

juce::String AudioEngine::editGraph (const std::string& graphId)
{
    if (graphId == getEditGraph() && ! graphId.empty())
        return {};
    const auto* p = library.find (graphId);
    if (p == nullptr)
        return "That graph is no longer in My Library.";
    autosaveEdited();
    // Live on a channel that runs it (the edited channel first).
    if (editChannel().libraryVoice == graphId && editId != scratchId)
        return {};
    for (const auto* slots : { &outSlots, &inSlots })
        for (const auto& c : *slots)
            if (c != nullptr && c->used && c->libraryVoice == graphId)
            {
                setEditChannel (c->id);
                return {};
            }
    // Offline.
    const auto preset = *p;
    auto& s = ensureScratch();
    const auto error = applyPresetOn (s, preset);
    if (error.isNotEmpty())
        return error;
    s.libraryVoice = graphId;
    editId = scratchId;
    library.setActiveId (graphId);
    baseline (s);
    ++channelsChange;
    return {};
}

std::vector<std::string> AudioEngine::getChannelsUsing (const std::string& graphId) const
{
    std::vector<std::string> out;
    if (graphId.empty())
        return out;
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
            if (c != nullptr && c->used && c->libraryVoice == graphId)
                out.push_back (c->id);
    return out;
}

juce::String AudioEngine::assignGraph (const std::string& channelId, const std::string& graphId)
{
    auto* c = findChannel (channelId);
    if (c == nullptr)
        return "That channel no longer exists.";
    if (library.find (graphId) == nullptr)
        return "That graph is no longer in My Library.";
    autosaveEdited();
    const auto* p = library.find (graphId);   // autosave may have added an entry
    if (p == nullptr)
        return "That graph is no longer in My Library.";
    const auto preset = *p;
    const auto error = applyPresetOn (*c, preset);
    if (error.isNotEmpty())
        return error;
    c->libraryVoice = graphId;
    baseline (*c);
    if (editId == scratchId && scratch != nullptr && scratch->libraryVoice == graphId)
        setEditChannel (channelId);   // the graph being edited offline now runs: edit it live
    else if (c == &editChannel())
        library.setActiveId (graphId);
    ++channelsChange;
    return {};
}

std::string AudioEngine::saveEditedGraph()
{
    return autosaveEdited();
}

std::string AudioEngine::saveEditedGraphAs (const juce::String& name)
{
    auto& c = editChannel();
    const auto snap = c.rt->snapshotGraph();
    const auto* p = library.find (c.libraryVoice);
    const bool asGraph = c.custom || c.input || (p != nullptr && p->isGraphVoice());
    const auto id = asGraph ? library.addGraphVoice (name, snap) : library.addChainVoice (name, voice::effects (snap));
    if (id.empty())
        return {};
    // The original keeps what it had saved; the live graph is the copy now.
    c.libraryVoice = id;
    library.setActiveId (id);
    baseline (c);
    ++channelsChange;
    return id;
}

std::string AudioEngine::createGraph (const juce::String& name, const NodeGraph& g)
{
    const auto id = library.addGraphVoice (name, g);
    if (id.empty())
        return {};
    if (editGraph (id).isNotEmpty())
        return {};
    return id;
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
        // Voice hotkeys (and triggers) change the MAIN output's voice, whichever
        // channel the editor shows.
        std::string id = b.target;
        if (a != "voice")
        {
            const auto all = library.all();
            if (! all.empty())
            {
                int index = -1;
                for (int i = 0; i < (int) all.size(); ++i)
                    if (all[(size_t) i]->id == outSlots[0]->libraryVoice)
                        index = i;
                const int n = (int) all.size();
                index = a == "next_voice" ? (index + 1) % n : (index <= 0 ? n - 1 : index - 1);
                id = all[(size_t) index]->id;
            }
        }
        juce::String kept;
        const auto before = library.getUserVoices().size();
        const auto error = id.empty() ? juce::String ("My Library is empty.") : assignGraph ("out_1", id);
        if (library.getUserVoices().size() > before && ! library.getUserVoices().empty())
            kept = library.getUserVoices().back().name;   // autosave kept unsaved changes as a new graph
        if (error.isNotEmpty())
            what = "Couldn't load the voice: " + error;
        else if (const auto* p = library.find (id))
            what = "Voice: " + p->name + (kept.isNotEmpty() ? " (your changes were saved as \"" + kept + "\")" : juce::String());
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

bool AudioEngine::isVoiceModified() const
{
    // Edits are autosaved (D31): "modified" only until the next save.
    auto& c = editChannel();
    return graphJson (c) != c.autosaved;
}

juce::String AudioEngine::applyLibraryVoice (const std::string& id, juce::String* keptAs)
{
    if (library.find (id) == nullptr)
        return "That voice is no longer in My Library.";
    const auto before = library.getUserVoices().size();
    const auto saved = autosaveEdited();
    if (keptAs != nullptr && library.getUserVoices().size() > before)
        if (const auto* v = library.find (saved))
            *keptAs = v->name;
    const auto target = editId == scratchId ? std::string ("out_1") : editId;
    return assignGraph (target, id);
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
    if (started && now - lastAutosave >= 1.0)
    {
        lastAutosave = now;
        autosaveEdited();   // D31: every edit is saved into My Library
        followLibrary();
    }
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
    for (const auto& c : outSlots)   // every output channel's voice
        if (c != nullptr && c->used && c->rt != nullptr)
            if (auto mixer = c->rt->getNode (chain::mixer))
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
      << "Graph: " << (outSlots[0]->custom ? "custom" : "chain") << ", " << (int) graph.getGraph().nodes.size() << " nodes, "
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
// Channels (D30)

NodeContext AudioEngine::channelContext()
{
    return NodeContext { &soundboard, &actionQueue, &sbMix, &inputTable };
}

NodeGraph AudioEngine::defaultChannelGraph (bool input)
{
    if (! input)
        return voice::buildGraph ({});
    NodeGraph g;
    g.addNode (chain::mic, "input", 0.0f, 0.0f);
    g.addNode (chain::out, "output", 2.0f, 0.0f);
    g.connect (chain::mic, 0, chain::out, 0);
    return g;
}

AudioEngine::Channel* AudioEngine::findChannel (const std::string& id) const
{
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
            if (c != nullptr && c->used && c->id == id)
                return c.get();
    return nullptr;
}

AudioEngine::Channel& AudioEngine::editChannel() const
{
    if (editId == scratchId && scratch != nullptr)
        return *scratch;
    if (auto* c = findChannel (editId))
        return *c;
    return *outSlots[0];
}

void AudioEngine::prepareChannel (Channel& c)
{
    // The audio thread doesn't run this channel (inactive or stopped device).
    if (blockCap <= 0)
        return;
    if (c.rt != nullptr && c.rt != &graph)
        c.rt->prepare (blockRate, blockCap);
    for (auto* v : { &c.l, &c.r, &c.rawL, &c.rawR })
        v->assign ((size_t) blockCap, 0.0f);
    c.buf[0] = c.l.data();
    c.buf[1] = c.r.data();
    c.raw[0] = c.rawL.data();
    c.raw[1] = c.rawR.data();
}

void AudioEngine::prepareRuntimes (double rate, int cap)
{
    // Device stopped (or never started): nothing runs on the audio thread.
    blockRate = rate;
    blockCap = std::max (1, cap);
    sbL.assign ((size_t) blockCap, 0.0f);
    sbR.assign ((size_t) blockCap, 0.0f);
    graph.prepare (rate, blockCap);
    if (scratch != nullptr)
    {
        scratch->rt->prepare (rate, blockCap);
        pumpOffline();
    }
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
            if (c != nullptr && c->used)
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

void AudioEngine::channelGraphChanged (Channel& c)
{
    if (c.input)
    {
        // A plain Microphone -> Output graph is skipped (bit-exact, no work).
        const auto& g = c.rt->getFlatGraph();
        bool plain = g.nodes.size() == 2 && g.connections.size() == 1;
        for (const auto& n : g.nodes)
            plain = plain && (n.type == "output" || (n.type == "input" && n.props.count ("channel") == 0));
        c.passthrough.store (plain, std::memory_order_relaxed);
    }
    bool sb = false;
    for (const auto& o : outSlots)
        if (o != nullptr && o->used)
            for (const auto& n : o->rt->getFlatGraph().nodes)
                sb = sb || n.type == "soundboard_source";
    soundboardInGraphs.store (sb, std::memory_order_relaxed);
    if (! c.input)
        if (auto mixer = c.rt->getNode (chain::mixer))
            mixer->setParameter ("mic_mute", muted ? 1.0f : 0.0f);
    ++channelsChange;
}

std::vector<AudioEngine::ChannelInfo> AudioEngine::getChannels() const
{
    std::vector<ChannelInfo> out;
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
        {
            if (c == nullptr || ! c->used)
                continue;
            ChannelInfo i;
            i.id = c->id;
            i.name = c->name;
            i.input = c->input;
            i.main = c->slot == 0;
            i.device = c->slot == 0 ? (c->input ? activeInput : activeOutput) : c->device;
            i.custom = c->custom;
            i.graphId = c->libraryVoice;
            if (const auto* v = library.find (c->libraryVoice))
                i.graphName = v->name;
            i.master = c->master;
            i.gainDb = c->gainDb.load();
            i.muted = c->slot == 0 && c->input ? muted : c->mute.load();
            if (c->input)
                for (int k = 0; k < kMaxChannels; ++k)
                    if ((c->sendMask.load() >> k) & 1u)
                        if (outSlots[(size_t) k]->used)
                            i.sends.push_back (outSlots[(size_t) k]->id);
            i.latencySamples = c->input && c->passthrough.load() ? 0 : c->rt->getLatencySamples();
            if (c->slot == 0)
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
                         : st.state == MonitorOutput::State::notChosen ? juce::String ("Choose an output device for this channel.")
                         : st.message.replace ("monitor", "channel").replace ("Monitor", "Channel");
            }
            else if (c->capture != nullptr)
            {
                const auto st = c->capture->getStatus();
                i.running = st.state == ChannelInput::State::running;
                i.bridgeMs = st.bridgeMs;
                i.status = i.running ? "Running, +" + juce::String (st.bridgeMs, 1) + " ms clock bridge" : st.message;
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

bool AudioEngine::setEditChannel (const std::string& id)
{
    auto* next = findChannel (id);
    if (next == nullptr)
        return false;
    if (id == editId)
        return true;
    autosaveEdited();   // every edit is kept before switching (D31)
    editId = id;
    library.setActiveId (next->libraryVoice);
    baseline (*next);
    ++channelsChange;
    return true;
}

std::string AudioEngine::addChannel (bool input, const juce::String& name)
{
    auto& slots = input ? inSlots : outSlots;
    for (int k = 1; k < (input ? kMaxChannels : masterSlot); ++k)
        if (! slots[(size_t) k]->used)
            return openSlot (input, k, name).id;
    return {};
}

AudioEngine::Channel& AudioEngine::openSlot (bool input, int k, const juce::String& name)
{
    auto& c = input ? *inSlots[(size_t) k] : *outSlots[(size_t) k];
    if (c.used)
        return c;
    if (c.own == nullptr)
        c.own = std::make_unique<GraphRuntime> (builtinNodeRegistry(), channelContext());
    c.rt = c.own.get();
    c.name = name.trim().isNotEmpty() ? name.trim().substring (0, 40)
                                      : juce::String (input ? "Input " : "Output ") + juce::String (k + 1);
    c.device = {};
    c.libraryVoice = {};
    c.rt->setGraph (defaultChannelGraph (input || c.master));   // Master: its apps straight through
    c.custom = input || c.master;
    if (c.bridge == nullptr)
        c.bridge = std::make_unique<MonitorBridge>();
    if (input)
    {
        c.capture = std::make_unique<ChannelInput> (*c.bridge, channelDeviceTypes);
    }
    else
    {
        c.output = std::make_unique<MonitorOutput> (*c.bridge, channelDeviceTypes);
        c.output->setPreference ({ ! c.master || takeOver, {}, 0.0f });   // Master plays only while it takes over
    }
    prepareChannel (c);
    if (auto* d = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr)
    {
        if (input)
            c.bridge->prepareConsumer (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples());
        else
            c.bridge->setProducerFormat (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples());
    }
    c.used = true;
    applyBypassToEffects();
    channelGraphChanged (c);
    c.active.store (blockCap > 0, std::memory_order_release);   // else: when the device starts
    return c;
}

bool AudioEngine::removeChannel (const std::string& id)
{
    auto* c = findChannel (id);
    if (c == nullptr || c->slot == 0 || c->master)
        return false;
    c->active.store (false, std::memory_order_release);
    waitForAudioBlock();
    c->sendMask.store (0);
    c->gainDb.store (0.0f);
    c->mute.store (false);
    c->appliedGain = 1.0f;
    for (auto& route : appRoutes)   // its apps go back to Master
        if (route.channel == id)
            route.channel.clear();
    appRoutes.erase (std::remove_if (appRoutes.begin(), appRoutes.end(), [] (const AppRoute& r) { return r.channel.empty(); }),
                     appRoutes.end());
    if (! c->input)
        for (auto& in : inSlots)
            in->sendMask.store (in->sendMask.load() & ~(1u << c->slot));
    if (c->output != nullptr)
        c->output->close();
    if (c->capture != nullptr)
        c->capture->close();
    c->output.reset();
    c->capture.reset();
    if (c->bridge != nullptr && c->input)
        c->bridge->stopConsumer();
    c->used = false;
    c->rt->setGraph (defaultChannelGraph (c->input));   // frees the old nodes (worker threads, buffers)
    if (editId == id)
        setEditChannel ("out_1");
    channelGraphChanged (*outSlots[0]);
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
    if (c == nullptr || c->slot == 0)
        return false;
    c->device = device;
    if (c->output != nullptr)
        c->output->setPreference ({ ! c->master || takeOver, device, 0.0f });
    if (c->capture != nullptr)
        c->capture->setDevice (device);
    ++channelsChange;
    return true;
}

bool AudioEngine::setChannelSend (const std::string& inputId, const std::string& outputId, bool on)
{
    auto* in = findChannel (inputId);
    auto* out = findChannel (outputId);
    if (in == nullptr || out == nullptr || ! in->input || out->input || out->master)
        return false;
    const auto bit = 1u << out->slot;
    const auto mask = in->sendMask.load();
    in->sendMask.store (on ? (mask | bit) : (mask & ~bit), std::memory_order_relaxed);
    ++channelsChange;
    return true;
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
    if (c->input && c->slot == 0)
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
    for (int k = 1; k < kMaxChannels; ++k)
    {
        auto& c = input ? *inSlots[(size_t) k] : *outSlots[(size_t) k];
        if (input && c.capture != nullptr)
            return c.capture->getAvailableDevices();
        if (! input && c.output != nullptr)
            return c.output->getAvailableDevices();
    }
    if (! input)
        return monitor->getAvailableDevices();
    MonitorBridge scratch;
    ChannelInput probe (scratch, channelDeviceTypes);
    return probe.getAvailableDevices();
}

void AudioEngine::tickChannels (double now)
{
    auto* device = isDeviceRunning() ? deviceManager.getCurrentAudioDevice() : nullptr;
    const double rate = device != nullptr ? device->getCurrentSampleRate() : 0.0;
    const double inMs = device != nullptr && rate > 0.0 ? device->getInputLatencyInSamples() * 1000.0 / rate : 0.0;
    for (int k = 0; k < kMaxChannels; ++k)
    {
        if (auto& in = *inSlots[(size_t) k]; in.used)
        {
            in.rt->collectGarbage();
            if (in.capture != nullptr)
                in.capture->tick (now, device != nullptr ? activeInput : juce::String(), rate);
        }
        if (auto& out = *outSlots[(size_t) k]; out.used && k > 0)
        {
            out.rt->collectGarbage();
            const double appMs = rate > 0.0 ? out.rt->getLatencySamples() * 1000.0 / rate : 0.0;
            if (out.output != nullptr)
                out.output->tick (now, device != nullptr ? activeOutput : juce::String(), rate, inMs, appMs);
        }
    }
    for (auto& t : taps)
        if (t->used && t->input != nullptr)
            t->input->tick (now, device != nullptr ? activeInput : juce::String(), rate);
    if (now - lastAppScan >= 2.0)
        rescanApps();
}

juce::var AudioEngine::channelsToVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", 1);
    root->setProperty ("edit", juce::String (editId == scratchId ? std::string ("out_1") : editId));
    juce::Array<juce::var> list;
    for (const auto* slots : { &inSlots, &outSlots })
        for (const auto& c : *slots)
        {
            if (c == nullptr || ! c->used)
                continue;
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", juce::String (c->id));
            o->setProperty ("name", c->name);
            const auto& voiceId = c->libraryVoice;
            if (! voiceId.empty())
                o->setProperty ("voice", juce::String (voiceId));
            if (c->slot > 0)
                o->setProperty ("device", c->device);
            if (c->gainDb.load() != 0.0f)
                o->setProperty ("gainDb", c->gainDb.load());
            if (c->mute.load())
                o->setProperty ("muted", true);
            if (c->input)
            {
                juce::Array<juce::var> sends;
                for (int k = 0; k < kMaxChannels; ++k)
                    if (((c->sendMask.load() >> k) & 1u) && outSlots[(size_t) k]->used)
                        sends.add (juce::String (outSlots[(size_t) k]->id));
                if (! sends.isEmpty())
                    o->setProperty ("sends", sends);
            }
            if (c->rt != &graph)   // out_1's graph is graph.json
                o->setProperty ("graph", c->rt->snapshotGraph().toVar());
            list.add (juce::var (o));
        }
    root->setProperty ("channels", list);
    juce::Array<juce::var> appList;
    for (const auto& r : appRoutes)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("exe", r.exe);
        o->setProperty ("channel", juce::String (r.channel));
        if (r.alsoMaster)
            o->setProperty ("alsoMaster", true);
        appList.add (juce::var (o));
    }
    root->setProperty ("apps", appList);
    root->setProperty ("takeOver", takeOver);
    return juce::var (root);
}

void AudioEngine::loadChannels()
{
    if (! channelsFile.existsAsFile())
        return;
    const auto v = juce::JSON::parse (channelsFile.loadFileAsString());
    if (! v.isObject() || (int) v.getProperty ("schemaVersion", 1) > 1)
        return;
    takeOver = (bool) v.getProperty ("takeOver", false);
    std::vector<AppRoute> migrated;
    if (auto* arr = v.getProperty ("channels", {}).getArray())
        for (const auto& item : *arr)
        {
            const auto id = item.getProperty ("id", "").toString().toStdString();
            const bool master = id == masterId;
            const bool input = id.rfind ("in_", 0) == 0;
            if (! input && ! master && id.rfind ("out_", 0) != 0)
                continue;
            int k = masterSlot;
            if (! master)
            {
                k = InputNode::channelIndexOf ("in_" + id.substr (input ? 3 : 4));
                if (id != (input ? "in_" : "out_") + std::to_string (k + 1) || (! input && k == masterSlot))
                    continue;
            }
            const auto device = item.getProperty ("device", "").toString();
            if (input && k > 0 && device.startsWith ("app:"))
            {
                // v0.5 app input channel -> the app is put on the channel it was sent to (D35).
                AppRoute r;
                r.exe = device.fromFirstOccurrenceOf ("app:", false, false);
                r.channel = "out_1";
                if (auto* sends = item.getProperty ("sends", {}).getArray(); sends != nullptr && ! sends->isEmpty())
                    r.channel = sends->getFirst().toString().toStdString();
                r.alsoMaster = ! (bool) item.getProperty ("muteApp", false);
                if (r.exe.isNotEmpty())
                    migrated.push_back (r);
                continue;
            }
            auto& c = k == 0 ? (input ? *inSlots[0] : *outSlots[0]) : openSlot (input, k, master ? juce::String ("Master") : juce::String());
            if (auto name = item.getProperty ("name", "").toString(); name.isNotEmpty())
                c.name = name.substring (0, 40);
            c.libraryVoice = item.getProperty ("voice", "").toString().toStdString();
            if (k > 0)
                setChannelDevice (c.id, device);
            c.gainDb.store (juce::jlimit (-60.0f, 12.0f, (float) (double) item.getProperty ("gainDb", 0.0)));
            c.mute.store ((bool) item.getProperty ("muted", false));
            if (c.rt != &graph)
            {
                const auto g = item.getProperty ("graph", {});
                if (auto parsed = g.isObject() ? NodeGraph::fromVar (g) : std::nullopt)
                    if (c.rt->setGraph (*parsed).empty())
                        c.custom = c.input || c.master || ! voice::isChainGraph (*parsed);
            }
            channelGraphChanged (c);
        }
    // Sends need every output channel open first.
    if (auto* arr = v.getProperty ("channels", {}).getArray())
        for (const auto& item : *arr)
            if (auto* sends = item.getProperty ("sends", {}).getArray())
                for (const auto& to : *sends)
                    setChannelSend (item.getProperty ("id", "").toString().toStdString(), to.toString().toStdString(), true);
    appRoutes.clear();
    if (auto* arr = v.getProperty ("apps", {}).getArray())
        for (const auto& item : *arr)
        {
            AppRoute r;
            r.exe = item.getProperty ("exe", "").toString().substring (0, 260);
            r.channel = item.getProperty ("channel", "").toString().toStdString();
            r.alsoMaster = (bool) item.getProperty ("alsoMaster", false);
            if (r.exe.isNotEmpty() && findChannel (r.channel) != nullptr && r.channel != masterId && findRoute (r.exe) == nullptr)
                appRoutes.push_back (r);
        }
    for (const auto& r : migrated)
        if (findChannel (r.channel) != nullptr && findRoute (r.exe) == nullptr)
            appRoutes.push_back (r);
    if (auto* c = findChannel (v.getProperty ("edit", "out_1").toString().toStdString()))
        editId = c->id;
    lastSavedChannels = migrated.empty() ? juce::JSON::toString (channelsToVar()) : juce::String();
}

//==============================================================================
// Apps on channels (D35)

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
    playingApps = std::move (now);
    if (changed)
        ++appsChange;
    updateTaps();
}

std::vector<AudioEngine::AppInfo> AudioEngine::getApps() const
{
    std::vector<AppInfo> out;
    auto status = [this] (const juce::String& exe, AppInfo& i)
    {
        for (const auto& t : taps)
            if (t->used && t->exe.equalsIgnoreCase (exe) && t->input != nullptr)
            {
                const auto st = t->input->getStatus();
                i.captured = st.state == ChannelInput::State::running;
                i.status = st.message;
            }
    };
    for (const auto& a : playingApps)
    {
        AppInfo i;
        i.exe = a.exe;
        i.name = a.name.isNotEmpty() ? a.name : apps::displayName (a.exe);
        i.playing = a.playing;
        for (const auto& r : appRoutes)
            if (r.exe.equalsIgnoreCase (a.exe))
            {
                i.channel = r.channel;
                i.alsoMaster = r.alsoMaster;
            }
        status (a.exe, i);
        out.push_back (std::move (i));
    }
    for (const auto& r : appRoutes)
    {
        const bool listed = std::any_of (out.begin(), out.end(), [&r] (const AppInfo& i) { return i.exe.equalsIgnoreCase (r.exe); });
        if (listed)
            continue;
        AppInfo i;
        i.exe = r.exe;
        i.name = apps::displayName (r.exe);
        i.channel = r.channel;
        i.alsoMaster = r.alsoMaster;
        status (r.exe, i);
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
        if (findChannel (channelId) == nullptr)
            return false;
        if (auto* r = findRoute (exe))
            r->channel = channelId;
        else
        {
            // Default: muted in Windows (heard only through the channel), except on
            // the mic and the main output: you'd stop hearing it yourself.
            const bool keepPlaying = channelId == "out_1" || channelId.rfind ("in_", 0) == 0;
            appRoutes.push_back ({ exe.trim(), channelId, keepPlaying });
        }
    }
    ++appsChange;
    ++channelsChange;
    updateTaps();
    return true;
}

bool AudioEngine::setAppAlsoMaster (const juce::String& exe, bool also)
{
    auto* r = findRoute (exe);
    if (r == nullptr)
        return false;
    r->alsoMaster = also;
    ++appsChange;
    ++channelsChange;
    updateTaps();
    return true;
}

void AudioEngine::setTakeOver (bool on)
{
    if (on == takeOver)
        return;
    takeOver = on;
    auto& m = *outSlots[(size_t) masterSlot];
    if (on && m.device.isEmpty())
    {
        // Master plays on a real device: not the main output (often the virtual
        // cable) and not another virtual cable.
        for (const auto& d : getChannelDevices (false))
            if (d != activeOutput && ! DeviceModePolicy::looksLikeVirtualCable (d.toStdString()))
            {
                m.device = d;
                break;
            }
    }
    if (m.output != nullptr)
        m.output->setPreference ({ on, m.device, 0.0f });
    ++appsChange;
    ++channelsChange;
    updateTaps();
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
    t.input.reset();   // unmutes the app in Windows
    if (t.bridge != nullptr)
        t.bridge->stopConsumer();
    t.inMask.store (0);
    t.outMask.store (0);
    t.used = false;
    t.exe = {};
}

void AudioEngine::updateTaps()
{
    // What should be recorded, where it goes and whether Windows plays it too.
    struct Want { juce::String exe; std::uint32_t in = 0, out = 0; bool mute = false; };
    std::vector<Want> want;
    for (const auto& r : appRoutes)
    {
        const auto* c = findChannel (r.channel);
        if (c == nullptr)
            continue;
        Want w { r.exe };
        (c->input ? w.in : w.out) |= 1u << c->slot;
        if (r.alsoMaster && takeOver)
            w.out |= 1u << masterSlot;
        w.mute = ! r.alsoMaster || takeOver;
        want.push_back (w);
    }
    if (takeOver)
        for (const auto& a : playingApps)
            if (findRoute (a.exe) == nullptr)
                want.push_back ({ a.exe, 0u, 1u << masterSlot, true });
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
            tap->muteInWindows = ! w.mute;   // forces the call below
            prepareTap (*tap);
        }
        tap->inMask.store (w.in, std::memory_order_relaxed);
        tap->outMask.store (w.out, std::memory_order_relaxed);
        if (tap->muteInWindows != w.mute)
        {
            tap->muteInWindows = w.mute;
            tap->input->setMuteApp (w.mute);
        }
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
    // Apps we had muted when the app last quit (or crashed) play normally again.
    if (mutedAppsFile == juce::File() || ! mutedAppsFile.existsAsFile())
        return;
    juce::StringArray list;
    list.addLines (mutedAppsFile.loadFileAsString());
    for (const auto& exe : list)
        if (exe.trim().isNotEmpty())
            apps::setAppMuted (exe.trim(), false);
    mutedAppsFile.deleteFile();
}

void AudioEngine::saveChannelsIfChanged (bool force)
{
    if (! started && ! force)
        return;
    const auto json = juce::JSON::toString (channelsToVar());
    if (json != lastSavedChannels && channelsFile.replaceWithText (json))
        lastSavedChannels = json;
}


} // namespace vc
