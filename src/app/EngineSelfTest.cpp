#include "EngineSelfTest.h"

#include "app/AppAudio.h"
#include "app/AudioEngine.h"
#include "graph/VoiceChain.h"
#include "graph/GraphRules.h"
#include "graph/GraphMain.h"
#include "graph/GraphTemplates.h"
#include "core/DeviceModePolicy.h"
#include "core/HotkeyBackend.h"

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace vc {

namespace {

const juce::String headsetMic = "Headset Microphone (Sim HS80 Wireless)";
const juce::String sonarMic = "SteelSeries Sonar - Microphone (Sim Virtual Device)";
const juce::String sonarGaming = "SteelSeries Sonar - Gaming (Sim Virtual Device)";
const juce::String headsetOut = "Corsair HS80 Headset (Sim HS80 Wireless)";

/** Shared state of the simulated machine. */
struct SimWorld
{
    std::atomic<bool> headsetPresent { true };
    /** Returns an error to make open() fail for (type, input, output). */
    std::function<juce::String (const juce::String&, const juce::String&, const juce::String&)> openRule;

    /** Each endpoint's Windows mix-format rate (default 48 kHz). Low Latency
        and Exclusive only open at it, like the real WASAPI modes. */
    double nativeRate (const juce::String& name) const
    {
        const std::lock_guard<std::mutex> lock (mutex);
        const auto it = rates.find (name);
        return it != rates.end() ? it->second : 48000.0;
    }
    void setNativeRate (const juce::String& name, double rate)
    {
        const std::lock_guard<std::mutex> lock (mutex);
        rates[name] = rate;
    }

private:
    mutable std::mutex mutex;
    std::map<juce::String, double> rates;
};

class SimDevice final : public juce::AudioIODevice,
                        private juce::Thread
{
public:
    SimDevice (const juce::String& type, juce::String in, juce::String out, SimWorld& w)
        : juce::AudioIODevice (out.isNotEmpty() ? out : in, type), juce::Thread ("SimAudio"),
          inName (std::move (in)), outName (std::move (out)), world (w) {}

    ~SimDevice() override { close(); }

    juce::StringArray getOutputChannelNames() override { return outName.isEmpty() ? juce::StringArray() : juce::StringArray { "L", "R" }; }
    juce::StringArray getInputChannelNames() override { return inName.isEmpty() ? juce::StringArray() : juce::StringArray { "Mic" }; }   // mono mic
    juce::Array<double> getAvailableSampleRates() override { return { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 128, 256, 480 }; }
    int getDefaultBufferSize() override { return 480; }

    juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double rate, int buffer) override
    {
        close();
        lastError = world.openRule ? world.openRule (getTypeName(), inName, outName) : juce::String();
        const double r = rate > 0.0 ? rate : 48000.0;
        if (lastError.isEmpty() && getTypeName() != DeviceModePolicy::shared)
            for (const auto& name : { inName, outName })
                if (name.isNotEmpty() && world.nativeRate (name) != r)
                    lastError = name + ": format not supported at " + juce::String ((int) r) + " Hz (sim: no conversion in this mode)";
        if (lastError.isNotEmpty())
            return lastError;
        activeIn = ins;
        activeIn.setRange (getInputChannelNames().size(), juce::jmax (0, activeIn.getHighestBit() + 1), false);
        activeOut = outs;
        activeOut.setRange (getOutputChannelNames().size(), juce::jmax (0, activeOut.getHighestBit() + 1), false);
        sampleRate = rate > 0.0 ? rate : 48000.0;
        bufferSize = buffer > 0 ? buffer : 480;
        opened = true;
        return {};
    }

    void close() override
    {
        stop();
        opened = false;
    }

    bool isOpen() override { return opened; }

    void start (juce::AudioIODeviceCallback* cb) override
    {
        if (! opened || cb == nullptr)
            return;
        stop();
        callback = cb;
        callback->audioDeviceAboutToStart (this);
        playing = true;
        startThread();
    }

    void stop() override
    {
        if (! playing)
            return;
        stopThread (2000);
        playing = false;
        if (auto* cb = std::exchange (callback, nullptr))
            cb->audioDeviceStopped();
    }

    bool isPlaying() override { return playing; }
    juce::String getLastError() override { return lastError; }
    int getCurrentBufferSizeSamples() override { return opened ? bufferSize : 0; }
    double getCurrentSampleRate() override { return opened ? sampleRate : 0.0; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return opened ? activeOut : juce::BigInteger(); }
    juce::BigInteger getActiveInputChannels() const override { return opened ? activeIn : juce::BigInteger(); }
    int getOutputLatencyInSamples() override { return bufferSize; }
    int getInputLatencyInSamples() override { return bufferSize; }

private:
    void run() override
    {
        constexpr int block = 240;   // 5 ms at 48 kHz
        juce::AudioBuffer<float> in (2, block), out (2, block);
        double phase = 0.0;
        while (! threadShouldExit())
        {
            const bool micAlive = inName != headsetMic || world.headsetPresent.load();
            if (micAlive)   // an unplugged wireless headset stops delivering audio
            {
                for (int i = 0; i < block; ++i, phase += 0.0573)
                    in.setSample (0, i, 0.1f * (float) std::sin (phase));
                const int nIn = activeIn.countNumberOfSetBits(), nOut = activeOut.countNumberOfSetBits();
                callback->audioDeviceIOCallbackWithContext (in.getArrayOfReadPointers(), nIn, out.getArrayOfWritePointers(), nOut,
                                                            block, {});
            }
            wait (5);
        }
    }

    juce::String inName, outName, lastError;
    SimWorld& world;
    juce::BigInteger activeIn, activeOut;
    double sampleRate = 48000.0;
    int bufferSize = 480;
    std::atomic<bool> opened { false }, playing { false };
    juce::AudioIODeviceCallback* callback = nullptr;
};

class SimType final : public juce::AudioIODeviceType
{
public:
    SimType (const juce::String& name, SimWorld& w) : juce::AudioIODeviceType (name), world (w) {}

    void scanForDevices() override
    {
        inputs = { sonarMic };
        if (world.headsetPresent)
            inputs.add (headsetMic);
        outputs = { sonarGaming };
        if (world.headsetPresent)
            outputs.add (headsetOut);
    }
    juce::StringArray getDeviceNames (bool wantInputs) const override { return wantInputs ? inputs : outputs; }
    int getDefaultDeviceIndex (bool) const override { return 0; }   // Sonar is the Windows default, as in the report
    int getIndexOfDevice (juce::AudioIODevice* d, bool asInput) const override
    {
        return d == nullptr ? -1 : (asInput ? inputs : outputs).indexOf (d->getName());
    }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice (const juce::String& out, const juce::String& in) override
    {
        if ((out.isNotEmpty() && ! outputs.contains (out)) || (in.isNotEmpty() && ! inputs.contains (in)))
            return nullptr;
        return new SimDevice (getTypeName(), in, out, world);
    }
    void notifyChanged()
    {
        scanForDevices();
        callDeviceChangeListeners();
    }

private:
    SimWorld& world;
    juce::StringArray inputs, outputs;
};

/** Read-only probe of the simulated machine (what the WASAPI probe reports on Windows). */
class SimProbe final : public IDeviceProbe
{
public:
    explicit SimProbe (SimWorld& w) : world (w) {}
    ProbeReport probe() override
    {
        ProbeReport r;
        r.ok = true;
        r.platform = "simulated";
        auto add = [&] (const juce::String& name, bool isInput)
        {
            ProbedDevice d;
            d.name = name.toStdString();
            d.isInput = isInput;
            d.mix.valid = true;
            d.mix.sampleRate = world.nativeRate (name);
            d.mix.channels = isInput ? 1 : 2;
            d.mix.bitsPerSample = d.mix.validBits = 32;
            d.mix.isFloat = true;
            d.shared.error = "simulated";
            d.exclusive.periodsError = "simulated";
            classifyVirtual (d);
            r.devices.push_back (std::move (d));
        };
        add (sonarMic, true);
        add (sonarGaming, false);
        if (world.headsetPresent)
        {
            add (headsetMic, true);
            add (headsetOut, false);
        }
        return r;
    }

private:
    SimWorld& world;
};

/** One engine on temp files with the three simulated WASAPI modes. */
struct Rig
{
    SimWorld world;
    std::vector<SimType*> types;
    juce::TemporaryFile settingsFile { ".json" }, graphFile { ".json" };
    std::unique_ptr<AudioEngine> engine;

    explicit Rig (const juce::String& savedSettingsJson = {})
    {
        if (savedSettingsJson.isNotEmpty())
            settingsFile.getFile().replaceWithText (savedSettingsJson);
        create();
    }

    void create()
    {
        types.clear();
        engine = std::make_unique<AudioEngine> (graphFile.getFile(), settingsFile.getFile(),
                                                [this] (juce::OwnedArray<juce::AudioIODeviceType>& list)
                                                {
                                                    for (const char* n : { DeviceModePolicy::shared, DeviceModePolicy::exclusive,
                                                                           DeviceModePolicy::lowLatency })
                                                    {
                                                        auto* t = new SimType (n, world);
                                                        list.add (t);
                                                        types.push_back (t);
                                                    }
                                                },
                                                [this] { return std::make_unique<SimProbe> (world); });
    }

    /** Quit and relaunch the app on the same settings file. */
    void relaunch()
    {
        engine = nullptr;
        create();
        engine->start();
    }

    AppSettings savedFile() const { return SettingsStore (settingsFile.getFile()).load(); }

    ~Rig() { engine = nullptr; }

    void run (double seconds)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < end)
        {
            engine->tick();
            juce::Thread::sleep (33);
        }
    }

    void setHeadsetPresent (bool present)
    {
        world.headsetPresent = present;
        for (auto* t : types)
            t->notifyChanged();
    }
};

class Report
{
public:
    void check (bool ok, const std::string& what, const juce::String& detail = {})
    {
        out << (ok ? "  [PASS] " : "  [FAIL] ") << what;
        if (! ok && detail.isNotEmpty())
            out << "\n         " << detail.replace ("\n", "\n         ").toStdString();
        out << "\n";
        failures += ok ? 0 : 1;
    }
    void section (const std::string& s) { out << s << "\n"; }
    std::ostringstream out;
    int failures = 0;
};

juce::String savedV3 (const juce::String& type, const juce::String& in, const juce::String& out)
{
    juce::DynamicObject::Ptr d = new juce::DynamicObject(), root = new juce::DynamicObject();
    d->setProperty ("type", type);
    d->setProperty ("input", in);
    d->setProperty ("output", out);
    d->setProperty ("sampleRate", 48000.0);
    d->setProperty ("bufferSize", 0);
    d->setProperty ("autoBufferSize", true);
    d->setProperty ("muted", false);
    root->setProperty ("schemaVersion", 3);
    root->setProperty ("device", juce::var (d.get()));
    return juce::JSON::toString (juce::var (root.get()));
}

/** A current-schema preference. `rate` 0 = Auto. */
juce::String savedPreference (const juce::String& mode, const juce::String& in, const juce::String& out, double rate = 0.0)
{
    AppSettings a;
    a.device.mode = mode;
    a.device.inputDevice = in;
    a.device.outputDevice = out;
    a.device.sampleRate = rate;
    juce::TemporaryFile tmp (".json");
    SettingsStore (tmp.getFile()).save (a);
    return tmp.getFile().loadFileAsString();
}

} // namespace

EngineSelfTestResult runEngineSelfTest()
{
    Report r;
    r.section ("VoiceChanger engine self-test (simulated Windows devices, JUCE AudioDeviceManager)");

    // 0. Documents the JUCE behaviour behind the alpha.3 bug (informational).
    {
        Rig rig;
        juce::AudioDeviceManager& dm = rig.engine->getDeviceManager();
        dm.getAvailableDeviceTypes();
        juce::XmlElement xml ("DEVICESETUP");
        xml.setAttribute ("deviceType", DeviceModePolicy::shared);
        xml.setAttribute ("audioInputDeviceName", headsetMic);
        xml.setAttribute ("audioDeviceInChans", "0");
        const auto err = dm.initialise (2, 2, &xml, false);
        auto* d = dm.getCurrentAudioDevice();
        r.section (std::string ("  [info] JUCE with zero channels: error=\"") + err.toStdString() + "\", device object "
                   + (d != nullptr ? "exists" : "none") + ", open " + (d != nullptr && d->isOpen() ? "yes" : "no"));
        dm.closeAudioDevice();
    }

    // 1. The v0.1.0-alpha.3 field report.
    {
        r.section ("1. Saved: Low Latency Mode + headset mic + EMPTY output; Low Latency can't open the headset mic");
        Rig rig (savedV3 (DeviceModePolicy::lowLatency, headsetMic, {}));
        rig.world.openRule = [] (const juce::String& type, const juce::String& in, const juce::String&)
        {
            return type == DeviceModePolicy::lowLatency && in == headsetMic ? juce::String ("Couldn't open the input device!")
                                                                            : juce::String();
        };
        rig.engine->start();
        auto s = rig.engine->getStatus();
        r.check (s.deviceOpen, "device really runs (not just created)", rig.engine->getDiagnostics());
        r.check (s.deviceType == DeviceModePolicy::shared, "fell back to Windows Audio (shared)", s.deviceType);
        r.check (s.inputDevice == headsetMic, "kept the chosen microphone", s.inputDevice);
        r.check (s.outputDevice.isNotEmpty(), "an output was chosen instead of none", s.outputDevice);
        r.check (s.fallback && s.message.contains ("Couldn't open the input device!"),
                 "explains the fallback with JUCE's error", s.message);
        r.check (rig.savedFile().device.isAutoMode(), "the fallback was NOT saved as the preference",
                 rig.savedFile().device.mode);
        rig.run (3.6);
        s = rig.engine->getStatus();
        r.check (s.inputChannels == 1, "callback receives the mono mic", juce::String (s.inputChannels));
        r.check (s.inputHealth == InputHealth::State::ok, "input health: signal present", rig.engine->getDiagnostics());

        // 2. Re-selecting the same mic (did nothing in alpha.3).
        r.section ("2. Re-select the same microphone");
        rig.engine->setInputDevice (headsetMic);
        rig.run (0.5);
        r.check (rig.engine->getStatus().deviceOpen, "still running after re-selecting the same mic");

        // 3. Device-mode switch timing (alpha.3 slept 1.5 s inside JUCE).
        r.section ("3. Device mode switch");
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        rig.engine->setDeviceType (DeviceModePolicy::exclusive);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.deviceType == DeviceModePolicy::exclusive, "switched to Exclusive Mode", s.deviceType + " " + s.message);
        r.check (ms < 1000.0, "switch took " + std::to_string ((int) ms) + " ms of app overhead (< 1000 ms)");
    }

    // 4. Wireless headset goes to sleep, then comes back.
    {
        r.section ("4. Headset unplugged / asleep, then back");
        Rig rig (savedV3 (DeviceModePolicy::shared, headsetMic, sonarGaming));
        rig.engine->start();
        rig.run (0.5);
        r.check (rig.engine->getStatus().inputDevice == headsetMic, "starts on the headset mic");
        rig.setHeadsetPresent (false);
        rig.run (6.0);
        auto s = rig.engine->getStatus();
        r.check (s.deviceOpen, "keeps running while the headset is gone", rig.engine->getDiagnostics());
        r.check (rig.engine->getChosenDevices().inputDevice == headsetMic, "the saved choice is still the headset",
                 rig.engine->getChosenDevices().inputDevice);
        rig.setHeadsetPresent (true);
        rig.run (5.0);
        s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.inputDevice == headsetMic, "switched back to the headset when it returned",
                 rig.engine->getDiagnostics());
    }

    // 5. The chosen output can't be opened in any mode.
    {
        r.section ("5. Chosen output refuses to open");
        Rig rig (savedV3 (DeviceModePolicy::shared, headsetMic, headsetOut));
        rig.world.openRule = [] (const juce::String&, const juce::String&, const juce::String& out)
        {
            return out == headsetOut ? juce::String ("Couldn't open the output device!") : juce::String();
        };
        rig.engine->start();
        const auto s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.outputDevice == sonarGaming, "fell back to the default output", rig.engine->getDiagnostics());
        r.check (s.inputDevice == headsetMic, "kept the chosen microphone");
        r.check (s.message.contains ("output"), "explains the output fallback", s.message);
    }

    // 6. A fallback is never persisted; the next launch retries the preference.
    {
        r.section ("6. Preference Low Latency fails once: fallback is per-session, next launch retries");
        Rig rig (savedPreference (DeviceModePolicy::lowLatency, headsetMic, sonarGaming));
        bool failLowLatency = true;
        rig.world.openRule = [&failLowLatency] (const juce::String& type, const juce::String&, const juce::String&)
        {
            return failLowLatency && type == DeviceModePolicy::lowLatency ? juce::String ("Simulated: device in use") : juce::String();
        };
        rig.engine->start();
        auto s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.deviceType == DeviceModePolicy::shared && s.fallback, "runs in the shared fallback",
                 rig.engine->getDiagnostics());
        r.check (s.preferredMode == DeviceModePolicy::lowLatency, "preference still Low Latency", s.preferredMode);
        r.check (s.fallbackReason.contains ("Simulated: device in use"), "reason includes JUCE's error", s.fallbackReason);
        const auto file = rig.savedFile();
        r.check (file.device.mode == DeviceModePolicy::lowLatency, "settings.json keeps the preference", file.device.mode);
        r.check (file.lastOpened.fallback && file.lastOpened.mode == DeviceModePolicy::shared,
                 "settings.json records the fallback separately (lastOpened)", file.lastOpened.mode);
        failLowLatency = false;
        rig.relaunch();
        s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.deviceType == DeviceModePolicy::lowLatency && ! s.fallback,
                 "next launch opens the preference again", rig.engine->getDiagnostics());
    }

    // 7. Auto (device rate) from the probe: equal rates, differing rates, then the user fixes Windows.
    {
        r.section ("7. Auto rate: both devices 96 kHz -> Low Latency at 96 kHz");
        Rig rig (savedPreference (DeviceSettings::autoMode, headsetMic, sonarGaming));
        rig.world.setNativeRate (headsetMic, 96000.0);
        rig.world.setNativeRate (sonarGaming, 96000.0);
        rig.engine->start();
        auto s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.deviceType == DeviceModePolicy::lowLatency && s.sampleRate == 96000.0 && ! s.fallback,
                 "Low Latency Mode at 96 kHz", rig.engine->getDiagnostics());
        r.check (rig.savedFile().device.isAutoRate(), "the picked rate is not saved (preference stays Auto)");

        r.section ("7b. Mic 48 kHz, output 96 kHz -> no Low Latency, reason names the microphone");
        rig.world.setNativeRate (headsetMic, 48000.0);
        rig.engine->retryPreference();
        s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.deviceType == DeviceModePolicy::shared && s.sampleRate == 96000.0, "shared at the output's 96 kHz",
                 rig.engine->getDiagnostics());
        r.check (s.fallback && s.fallbackReason.contains ("microphone") && s.fallbackReason.contains ("Fix:"),
                 "explains which device is odd and how to fix it", s.fallbackReason);
        const auto report = latencyReportText (rig.engine->getLatencyReport());
        r.check (juce::String (report).contains ("How to fix"), "the latency report has the fix", report);

        r.section ("7c. The user sets the mic to 96 kHz in Windows -> picked up without restarting");
        rig.world.setNativeRate (headsetMic, 96000.0);
        rig.run (12.0);
        s = rig.engine->getStatus();
        r.check (s.deviceOpen && s.deviceType == DeviceModePolicy::lowLatency && ! s.fallback,
                 "back in Low Latency Mode after the background re-probe", rig.engine->getDiagnostics());
    }

    // 8. Monitor output: a second device on its own clock, safe on unplug.
    {
        r.section ("8. Monitor on the headset while the main output is Sonar; unplug and replug the headset");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        rig.engine->start();
        rig.engine->setMonitorSettings ({ true, headsetOut, -6.0f });
        rig.run (1.5);
        auto m = rig.engine->getMonitorStatus();
        r.check (m.state == MonitorOutput::State::running && m.bridge.consumerActive, "monitor opened on the headset",
                 rig.engine->monitorSummary());
        r.check (m.deviceType == DeviceModePolicy::lowLatency, "monitor uses a shared mode (Low Latency first), never Exclusive",
                 m.deviceType);
        r.check (m.bridge.running && m.bridge.fillMs > 0.0, "voice reaches the monitor through the drift buffer",
                 rig.engine->monitorSummary());
        r.check (m.totalMs > 0.0 && m.totalMs < 200.0, "mic-to-ears estimate shown: " + juce::String (m.totalMs, 1).toStdString() + " ms");
        r.check (rig.savedFile().monitor == (MonitorSettings { true, headsetOut, -6.0f }), "monitor preference saved");

        rig.setHeadsetPresent (false);   // JUCE now reopens its DEFAULT output (= the main output) for the monitor
        rig.run (1.0);
        auto s = rig.engine->getStatus();
        m = rig.engine->getMonitorStatus();
        r.check (s.deviceOpen && s.outputDevice == sonarGaming, "main output keeps running", rig.engine->getDiagnostics());
        r.check (m.state != MonitorOutput::State::running, "monitor reports the device as gone", rig.engine->monitorSummary());
        r.check (! m.bridge.consumerActive, "nothing is sent to JUCE's default-device fallback (no doubled voice)",
                 rig.engine->monitorSummary());
        r.check (rig.engine->getMonitorSettings().device == headsetOut && rig.engine->getMonitorSettings().enabled,
                 "the monitor choice is kept");

        rig.setHeadsetPresent (true);
        rig.run (12.0);
        m = rig.engine->getMonitorStatus();
        r.check (m.state == MonitorOutput::State::running && m.bridge.consumerActive, "monitor came back when the headset returned",
                 rig.engine->monitorSummary());

        r.section ("  [info] " + rig.engine->monitorSummary().toStdString());

        r.section ("8b. Monitor set to the main output is refused; off closes it");
        rig.engine->setMonitorSettings ({ true, sonarGaming, -6.0f });
        rig.run (0.5);
        m = rig.engine->getMonitorStatus();
        r.check (m.state == MonitorOutput::State::sameAsMain && ! m.bridge.consumerActive, "same device as the main output is refused",
                 rig.engine->monitorSummary());
        rig.engine->setMonitorSettings ({ false, headsetOut, -6.0f });
        rig.run (0.3);
        r.check (rig.engine->getMonitorStatus().state == MonitorOutput::State::off, "monitor off");
    }

    {
        r.section ("8c. Channels and outputs (D38): inputs, app channels and outputs around one main graph");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        const auto channelsFile = rig.graphFile.getFile().getSiblingFile (rig.graphFile.getFile().getFileNameWithoutExtension() + ".channels.json");
        rig.engine->start();
        rig.run (0.3);
        auto find = [&rig] (const std::string& id)
        {
            AudioEngine::ChannelInfo info;
            for (const auto& c : rig.engine->getChannels())
                if (c.id == id)
                    info = c;
            return info;
        };
        auto routes = [&find] (const std::string& from, const std::string& to)
        {
            const auto c = find (from);
            return std::any_of (c.routes.begin(), c.routes.end(), [&to] (const maingraph::Route& x) { return x.output == to; });
        };
        r.check (rig.engine->getChannels().size() == 3 && find ("in_1").main && find ("out_1").main && find (AudioEngine::masterId).master,
                 "a fresh install has the microphone, Master and the main output");
        r.check (routes ("in_1", "out_1") && ! find ("in_1").routes.front().direct, "the mic goes through the Voice subgraph to the main output");
        r.check (routes (AudioEngine::masterId, "out_1"), "Master plays on the main output (it isn't a virtual cable here)");
        const auto out2 = rig.engine->addChannel (AudioEngine::ChannelKind::output, "Headphones");
        const auto in2 = rig.engine->addChannel (AudioEngine::ChannelKind::input, "Headset mic");
        const auto media = rig.engine->addChannel (AudioEngine::ChannelKind::apps, "Media");
        r.check (out2 == "out_2" && in2 == "in_2" && media == "app_2", "channels added", juce::String (out2 + " " + in2 + " " + media));
        r.check (routes (media, "out_1") && ! routes (media, out2), "a new app channel is heard where Master is");
        rig.engine->setChannelDevice (out2, headsetOut);
        rig.engine->setChannelDevice (in2, headsetMic);
        rig.run (1.2);
        r.check (find (out2).running && find (out2).bridgeMs > 0.0, "the headphones output plays on the headset through its clock bridge", find (out2).status);
        r.check (find (in2).running && find (in2).bridgeMs > 0.0, "the second input records the headset mic through its clock bridge", find (in2).status);
        r.check (rig.engine->setRoute (in2, out2, true) && routes (in2, out2) && find (in2).routes.front().direct,
                 "an output toggle = a direct wire in the main graph");
        r.check (! rig.engine->setRoute (out2, in2, true) && ! rig.engine->setRoute (in2, AudioEngine::masterId, true),
                 "only sources can be routed, and only to outputs");
        r.check (rig.engine->setRoute (media, out2, true) && rig.engine->setRoute (media, "out_1", false) && routes (media, out2) && ! routes (media, "out_1"),
                 "Media moved from the main output to the headphones");
        rig.run (0.3);
        r.check (rig.engine->getStatus().mutedBlocks == 0, "no blocks muted");

        rig.relaunch();
        rig.run (1.2);
        juce::String why = "file " + juce::String (channelsFile.existsAsFile() ? "exists" : "MISSING") + ";";
        for (const auto& c : rig.engine->getChannels())
            why << " " << c.id << "=" << c.name << "/" << c.device;
        r.check (rig.engine->getChannels().size() == 6 && find (out2).device == headsetOut && find (in2).device == headsetMic
                     && find (out2).name == "Headphones" && find (media).name == "Media",
                 "channels and devices come back after a relaunch", why);
        r.check (routes (in2, out2) && routes (media, out2) && ! routes (media, "out_1"), "routes come back (they are the main graph's wires)");
        r.check (find (out2).running && find (in2).running, "both extra devices reopened after the relaunch");
        r.check (! rig.engine->removeChannel ("out_1") && ! rig.engine->removeChannel ("in_1") && ! rig.engine->removeChannel (AudioEngine::masterId)
                     && rig.engine->removeChannel (in2),
                 "the microphone, the main output and Master can't be removed; an extra input can");
        r.check (maingraph::nodesOf (rig.engine->getGraphSnapshot(), in2).empty(), "its nodes left the main graph");
        rig.engine->removeChannel (out2);
        rig.engine->removeChannel (media);
        r.check (rig.engine->getChannels().size() == 3 && rig.engine->getGraphProblem().isEmpty(), "back to three channels");
        rig.engine = nullptr;
        channelsFile.deleteFile();
    }

    {
        r.section ("8d. The main graph (D38): the Voice subgraph, My Library, migrating a v0.6 install");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        const auto stem = rig.graphFile.getFile().getFileNameWithoutExtension();
        const auto channelsFile = rig.graphFile.getFile().getSiblingFile (stem + ".channels.json");
        rig.engine->start();
        rig.run (0.3);
        auto& lib = rig.engine->getLibrary();
        auto flatHas = [&rig] (const char* type)
        {
            const auto& flat = rig.engine->getGraph().getFlatGraph();
            return std::any_of (flat.nodes.begin(), flat.nodes.end(), [type] (const NodeSpec& n) { return n.type == type; });
        };
        r.check (rig.engine->getVoiceName() == "Voice" && ! flatHas ("soundboard_source")
                     && maingraph::reachesAnOutput (rig.engine->getGraphSnapshot(), kSoundboardSourceId),
                 "the default Voice subgraph runs; the soundboard is the main graph's Soundboard input, wired to the virtual mic (D41)");
        const VoicePreset* starter = nullptr;
        for (const auto* v : lib.all())
            if (v->builtin && ! v->effects.empty() && starter == nullptr)
                starter = v;
        r.check (starter != nullptr && rig.engine->applyLibraryVoice (starter->id).isEmpty() && rig.engine->getVoiceName() == starter->name,
                 "a library voice becomes the Voice subgraph", starter != nullptr ? starter->name : juce::String ("no starter"));
        r.check (flatHas (starter != nullptr ? starter->effects.front().type.c_str() : "none"), "its effects run (inside the subgraph)");
        const auto snap = rig.engine->getGraphSnapshot();
        const auto* voiceNode = snap.findNode (maingraph::voiceNodeId);
        const auto defId = voiceNode != nullptr ? voiceNode->props.at ("def") : std::string();
        const auto savedId = rig.engine->saveSubgraphToLibrary (defId, "Saved from the main graph");
        const auto* saved = lib.find (savedId);
        r.check (saved != nullptr && saved->graph && ! GraphRules::hasErrors (GraphRules::check (*saved->graph)),
                 "a subgraph is saved to My Library as a standalone graph");
        rig.run (0.3);
        r.check (rig.engine->getStatus().mutedBlocks == 0, "no blocks muted during the swaps");
        lib.remove (savedId);
        rig.engine = nullptr;

        // A v0.6 install: graph.json = the main output's voice, channels.json
        // v1 with a headphones channel running its own echo graph.
        auto oldVoice = voice::buildGraph ({ { "pitch_shift_1", "pitch_shift", {} } });
        NodeGraph echo;
        echo.addNode (chain::mic, "input");
        echo.addNode ("echo_1", "delay");
        echo.addNode (chain::out, "output");
        echo.connect (chain::mic, 0, "echo_1", 0);
        echo.connect ("echo_1", 0, chain::out, 0);
        rig.graphFile.getFile().replaceWithText (oldVoice.toJson());
        auto* root = new juce::DynamicObject();
        root->setProperty ("edit", "out_1");
        juce::Array<juce::var> list;
        auto channel = [&list] (const char* id, const char* name, const juce::String& device, juce::var graph)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", id);
            o->setProperty ("name", name);
            o->setProperty ("device", device);
            if (graph.isObject())
                o->setProperty ("graph", graph);
            list.add (juce::var (o));
        };
        channel ("in_1", "Microphone", {}, {});
        channel ("out_1", "Main output", {}, {});
        channel ("out_2", "Headphones", headsetOut, echo.toVar());
        channel ("out_3", "Spare", {}, {});   // no device: played nowhere in v0.6
        channel ("master", "Master", {}, {});
        root->setProperty ("channels", list);
        root->setProperty ("apps", juce::Array<juce::var>());
        root->setProperty ("takeOver", false);
        channelsFile.replaceWithText (juce::JSON::toString (juce::var (root)));
        rig.create();
        rig.engine->start();
        rig.run (1.2);
        AudioEngine::ChannelInfo phones;
        for (const auto& c : rig.engine->getChannels())
            if (c.id == "out_2")
                phones = c;
        const auto main = rig.engine->getGraphSnapshot();
        const auto micRoutes = maingraph::routesFrom (main, "in_1");
        const bool micToPhones = std::any_of (micRoutes.begin(), micRoutes.end(), [] (const maingraph::Route& x) { return x.output == "out_2" && ! x.direct; });
        r.check (rig.graphFile.getFile().getSiblingFile (stem + ".v0.6.json").existsAsFile(), "the old graph.json is kept as *.v0.6.json");
        r.check (flatHas ("pitch_shift") && rig.engine->getVoiceName() == "Voice", "the old voice became the Voice subgraph");
        r.check (phones.name == "Headphones" && phones.device == headsetOut && micToPhones && flatHas ("delay"),
                 "the headphones channel became an output fed through its old graph (now a subgraph)", phones.status);
        const auto chans = rig.engine->getChannels();
        r.check (std::none_of (chans.begin(), chans.end(), [] (const AudioEngine::ChannelInfo& c) { return c.id == "out_3" || c.name == "Spare"; }),
                 "an old output without a device isn't migrated (no empty \"Choose a device\" row)");
        r.check (rig.engine->getGraphProblem().isEmpty() && juce::JSON::parse (channelsFile.loadFileAsString()).getProperty ("schemaVersion", 0).operator int() == 2,
                 "migrated without problems; channels.json is schema 2", rig.engine->getGraphProblem());
        rig.engine = nullptr;
        channelsFile.deleteFile();
        rig.graphFile.getFile().getSiblingFile (stem + ".v0.6.json").deleteFile();
    }

    {
        r.section ("8e. Apps (D38, D41): every app plays through its channel; moved between channels; VoiceChanger off = not touched");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        const auto stem = rig.graphFile.getFile().getFileNameWithoutExtension();
        const auto channelsFile = rig.graphFile.getFile().getSiblingFile (stem + ".channels.json");
        const auto mutedFile = rig.graphFile.getFile().getSiblingFile (stem + ".muted-apps.json");
        const juce::String tone ("vc-test-tone.exe"), other ("vc-test-tone-2.exe");   // both built-in test apps
        apps::setPreviewApps (std::vector<apps::AudioApp> { { tone, "Test tone", 1, true }, { other, "Second tone", 2, true } });
        rig.engine->start();
        rig.run (0.3);
        auto app = [&rig] (const juce::String& exe)
        {
            AudioEngine::AppInfo info;
            for (const auto& a : rig.engine->getApps())
                if (a.exe == exe)
                    info = a;
            return info;
        };
        auto level = [&rig] (const std::string& id)
        {
            auto* m = rig.engine->getChannelMeter (id);
            if (m == nullptr)
                return 0.0f;
            m->left.readHealthAndReset();
            rig.run (0.4);
            return m->left.readHealthAndReset();
        };
        rig.engine->rescanApps();
        rig.run (1.0);
        r.check (app (tone).playing && app (tone).channel.empty() && app (other).channel.empty(), "playing apps are listed and start in Master");
        r.check (rig.engine->isRunApps() && app (tone).captured && app (other).captured,
                 "apps run through VoiceChanger from the first start (Master is heard)", app (tone).status);
        const auto onMaster = level (AudioEngine::masterId);
        r.check (onMaster > 0.1f, "their sound arrives in Master (meter after its volume)", juce::String (onMaster));
        r.check (app (tone).sounding, "the app reports that its sound reaches VoiceChanger (the green light on its chip)");
        const auto media = rig.engine->addChannel (AudioEngine::ChannelKind::apps, "Media");
        r.check (rig.engine->assignApp (tone, media) && app (tone).channel == media, "the test app is dragged into Media");
        r.check (! rig.engine->assignApp (tone, "in_1") && ! rig.engine->assignApp (tone, "out_1"), "apps only go on app channels");
        rig.run (0.5);
        const auto onMedia = level (media);
        r.check (onMedia > 0.1f && app (tone).captured, "its sound now arrives in Media", juce::String (onMedia));
        r.check (rig.engine->getStatus().mutedBlocks == 0, "no blocks muted with apps on channels");
        r.check (mutedFile.existsAsFile() && mutedFile.loadFileAsString().contains (other),
                 "the apps turned down in Windows are remembered (given back after a crash)");

        // D41: Media wired to no output: its apps stay recorded, so they are silent while VoiceChanger is on.
        rig.engine->setRoute (media, "out_1", false);
        rig.run (0.3);
        r.check (app (tone).captured && app (other).captured, "VoiceChanger on: a channel wired nowhere still takes its apps (silent)");
        rig.engine->setRoute (media, "out_1", true);
        rig.run (0.3);
        r.check (app (tone).captured, "wired again: still recorded");

        rig.relaunch();
        rig.run (1.0);
        r.check (app (tone).channel == media && app (tone).captured, "the app's channel comes back after a relaunch", juce::String (app (tone).channel));
        rig.engine->setRunApps (false);
        rig.run (0.3);
        r.check (! app (tone).captured && ! app (other).captured, "VoiceChanger off: every app plays normally again");
        rig.engine->setRunApps (true);
        r.check (rig.engine->assignApp (tone, AudioEngine::masterId) && app (tone).channel.empty(), "back to Master");
        rig.engine->assignApp (tone, media);
        r.check (rig.engine->removeChannel (media) && app (tone).channel.empty(), "removing a channel gives its apps back to Master");
        rig.run (0.3);
        rig.engine = nullptr;
        r.check (! mutedFile.existsAsFile(), "quitting gives every app its volume back (the list is cleared)");
        apps::setPreviewApps (std::nullopt);
        channelsFile.deleteFile();
    }

    {
        r.section ("9. Graph voices on a running device: live swaps, alignment, persistence, fail-safe");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        rig.engine->start();
        rig.run (1.0);
        const auto* harmony = findGraphTemplate ("harmony");
        r.check (harmony != nullptr && rig.engine->setCustomGraph (harmony->graph).isEmpty(), "custom graph (Harmony template) applied");
        rig.run (1.0);
        auto st = rig.engine->getStatus();
        const int xrunsBefore = st.xruns;
        int aligned = 0;
        if (const auto* plan = rig.engine->getGraph().getPlan())
            for (const auto& e : plan->getAppliedAlignment())
                aligned += e.samples > 0 ? 1 : 0;
        r.check (aligned == 1, "dry path aligned with the pitch shift (one delayed connection)", rig.engine->getDiagnostics());
        r.check (rig.engine->getGraph().getLatencySamples() > 0, "graph latency reported: "
                 + std::to_string (rig.engine->getGraph().getLatencySamples()) + " samples");

        const int swapsBefore = rig.engine->getGraph().getEngine().getSwapCount();
        for (int i = 0; i < 10; ++i)
        {
            auto g = harmony->graph;
            if (i % 2 == 0)
            {
                g.addNode ("gain_9", "gain");
                g.disconnect ({ { chain::mixer, 0 }, { chain::limiter, 0 } });
                g.connect (chain::mixer, 0, "gain_9", 0);
                g.connect ("gain_9", 0, chain::limiter, 0);
            }
            rig.engine->setCustomGraph (g);
            rig.run (0.15);
        }
        st = rig.engine->getStatus();
        r.check (rig.engine->getGraph().getEngine().getSwapCount() >= swapsBefore + 10, "10 structural edits = 10 faded plan swaps",
                 "swaps " + juce::String (rig.engine->getGraph().getEngine().getSwapCount() - swapsBefore));
        r.check (st.deviceOpen && st.xruns == xrunsBefore, "device kept running, no dropouts during the swaps", rig.engine->getDiagnostics());
        r.check (st.mutedBlocks == 0, "no blocks muted by the NaN fail-safe");

        auto bad = harmony->graph;
        bad.connections.push_back ({ { chain::limiter, 0 }, { chain::mixer, 0 } });   // a feedback loop (connect() refuses it)
        r.check (rig.engine->setCustomGraph (bad).isNotEmpty() && NodeGraph::sameStructure (rig.engine->getGraphSnapshot(), harmony->graph),
                 "a graph with a feedback loop is refused; the running graph is unchanged");

        rig.engine->setBypassed (true);
        rig.run (0.2);
        r.check (rig.engine->getGraph().getLatencySamples() == 0, "Bypass on a graph voice: zero latency (every effect skipped)");
        rig.engine->setBypassed (false);

        rig.engine->setCustomGraph (harmony->graph);
        rig.run (1.2);   // saved within a second
        rig.relaunch();
        rig.run (0.5);
        auto expected = harmony->graph;
        maingraph::ensureSoundboardInput (expected);   // D41: loading adds the fixed Soundboard input
        r.check (NodeGraph::sameStructure (rig.engine->getGraphSnapshot(), expected),
                 "the main graph comes back after a relaunch (with its Soundboard input)");

        // A saved voice this version can't run -> fail-safe: mic disconnected, soundboard alive.
        rig.engine = nullptr;
        auto unknown = voice::buildGraph ({ { "pitch_shift_1", "pitch_shift", {} } });
        unknown.findNode ("pitch_shift_1")->type = "neural_voice";
        rig.graphFile.getFile().replaceWithText (unknown.toJson());
        rig.create();
        rig.engine->start();
        rig.run (0.5);
        const auto g = rig.engine->getGraphSnapshot();
        const auto mics = maingraph::nodesOf (g, "in_1");
        const bool micConnected = std::any_of (g.connections.begin(), g.connections.end(), [&mics] (const Connection& c)
                                               { return std::find (mics.begin(), mics.end(), c.from.node) != mics.end(); });
        r.check (rig.engine->getGraphProblem().isNotEmpty() && ! micConnected,
                 "unusable saved voice -> fail-safe graph, the raw mic is NOT sent", rig.engine->getGraphProblem());
        const auto& flat = rig.engine->getGraph().getFlatGraph();
        r.check (std::any_of (flat.nodes.begin(), flat.nodes.end(), [] (const NodeSpec& n)
                              { return n.type == "soundboard_source" || (n.type == "input" && maingraph::sourceOf (n) == kSoundboardSourceId); })
                     && rig.engine->getStatus().deviceOpen,
                 "soundboard path and device still work");
        r.check (rig.graphFile.getFile().getSiblingFile (rig.graphFile.getFile().getFileNameWithoutExtension() + ".unusable.json").existsAsFile(),
                 "the unusable file is kept as *.unusable.json");
        const auto pick = rig.engine->getLibrary().all().front()->id;
        const auto picked = rig.engine->applyLibraryVoice (pick);
        const auto after = rig.engine->getGraphSnapshot();
        r.check (picked.isEmpty() && rig.engine->getGraphProblem().isEmpty() && maingraph::reachesAnOutput (after, "in_1"),
                 "choosing a voice clears the fail-safe and connects the mic again", picked);
        rig.graphFile.getFile().getSiblingFile (rig.graphFile.getFile().getFileNameWithoutExtension() + ".unusable.json").deleteFile();
    }

    {
        r.section ("9b. Triggers on a running device: Timer -> Mute (app action), reaction via tick()");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        rig.engine->start();
        rig.run (0.5);
        auto g = voice::buildGraph ({});
        g.addNode ("trig_timer_1", "trig_timer");
        g.findNode ("trig_timer_1")->params["interval_s"] = 0.5f;
        g.addNode ("act_app_1", "act_app");
        g.findNode ("act_app_1")->params["action"] = 2.0f;   // "Mute mic"
        g.connect ("trig_timer_1", 0, "act_app_1", 0);
        int reported = 0;
        rig.engine->onTriggerAction = [&reported] (const juce::String&) { ++reported; };
        const auto error = rig.engine->setCustomGraph (g);
        r.check (error.isEmpty(), "graph with a Timer trigger and an App Action applied", error);
        r.check (! rig.engine->isMuted(), "mic not muted before the timer fires");
        rig.run (1.5);
        r.check (rig.engine->isMuted(), "the Timer's trigger muted the mic through the action queue", rig.engine->getDiagnostics());
        r.check (reported > 0, "the UI is told about the action (" + std::to_string (reported) + "x)");
        r.check (rig.engine->getDroppedTriggerActions() == 0, "no trigger actions dropped");
        r.check (rig.engine->getStatus().mutedBlocks == 0 && rig.engine->getStatus().deviceOpen, "device kept running, no NaN blocks");
        rig.engine->onTriggerAction = nullptr;
    }

    {
        r.section ("10. Global hotkeys (simulated keys): push-to-talk gate, toggles, voice switching");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        auto owned = std::make_unique<FakeHotkeyBackend>();
        auto* keys = owned.get();
        rig.engine->setHotkeyBackend (std::move (owned));
        rig.engine->start();
        using namespace hotkeys;
        Settings hk;
        hk.bindings = { { "push_to_talk", "", { 0, vk::xbutton1 }, true },
                        { "mute", "", { ctrl | shift, vk::f9 }, false },
                        { "next_voice", "", { ctrl | shift, vk::f8 }, false } };
        rig.engine->setHotkeySettings (hk);
        const auto status = rig.engine->getHotkeyStatus();
        r.check (status.size() == 3 && std::all_of (status.begin(), status.end(), [] (const auto& st) { return st.state == GlobalHotkeys::State::active; }),
                 "three hotkeys active (one polled, two registered)", juce::String (keys->registeredCount()) + " registered");
        rig.run (0.5);
        const auto level = [&] (StereoLevelMeter& meter)
        {
            meter.left.readAndReset();
            rig.run (0.3);
            return meter.left.readAndReset();
        };
        const float closedOut = level (rig.engine->getOutputMeter());
        const float micIn = level (rig.engine->getInputMeter());
        r.check (rig.engine->isPushToTalk() && closedOut < 1.0e-4f && micIn > 0.01f,
                 "push-to-talk released: the mic is NOT sent (the input meter still shows it)",
                 "out " + juce::String (closedOut) + ", in " + juce::String (micIn));
        keys->setKeyDown (vk::xbutton1, true);
        rig.run (0.1);
        const float openOut = level (rig.engine->getOutputMeter());
        r.check (openOut > 0.03f, "Mouse 4 held: the voice is sent", "out " + juce::String (openOut));
        keys->setKeyDown (vk::xbutton1, false);
        rig.run (0.4);
        const float releasedOut = level (rig.engine->getOutputMeter());
        r.check (releasedOut < 1.0e-4f, "released: closed again after the short tail", "out " + juce::String (releasedOut));
        r.check (rig.savedFile().hotkeys == hk, "hotkeys saved in settings.json");

        keys->pressRegistered ({ ctrl | shift, vk::f9 });
        const bool mutedNow = rig.engine->isMuted();
        keys->pressRegistered ({ ctrl | shift, vk::f9 });
        r.check (mutedNow && ! rig.engine->isMuted(), "Ctrl+Shift+F9 toggles Mute mic");

        // Next voice (D38): the Voice subgraph switches to the next library graph.
        auto& lib = rig.engine->getLibrary();
        const auto before = lib.all().size();
        const auto firstName = rig.engine->getVoiceName();
        keys->pressRegistered ({ ctrl | shift, vk::f8 });
        const auto* active = lib.find (lib.getActiveId());
        r.check (active != nullptr && rig.engine->getVoiceName() == active->name && active->name != firstName && lib.all().size() == before,
                 "Ctrl+Shift+F8 loads the next voice into the Voice subgraph", rig.engine->getVoiceName());
        const auto firstId = lib.getActiveId();
        keys->pressRegistered ({ ctrl | shift, vk::f8 });
        r.check (lib.getActiveId() != firstId && lib.all().size() == before, "next again: another voice, no library copies");

        // Paused while the Settings field captures keys: nothing fires, the mic stays closed.
        rig.engine->pauseHotkeys (true);
        r.check (! keys->pressRegistered ({ ctrl | shift, vk::f9 }) && ! rig.engine->isMuted() && ! rig.engine->isMicGateOpen(),
                 "paused for key capture: hotkeys released, push-to-talk mic stays closed");
        rig.engine->pauseHotkeys (false);
        rig.engine = nullptr;
        r.check (true, "engine shut down with the hotkey thread running");
    }

    r.out << "ENGINE SELFTEST -> " << (r.failures == 0 ? "PASS" : "FAIL (" + std::to_string (r.failures) + ")") << "\n";
    return { r.failures == 0, r.out.str() };
}

} // namespace vc
