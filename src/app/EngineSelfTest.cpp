#include "EngineSelfTest.h"

#include "app/AppAudio.h"
#include "app/AudioEngine.h"
#include "graph/VoiceChain.h"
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
        r.section ("8c. Channels: an output channel on the headset, an input channel from the headset mic (D30)");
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
        r.check (rig.engine->getChannels().size() == 3 && find ("in_1").main && find ("out_1").main && find (AudioEngine::masterId).master,
                 "a fresh install has the main input and output channels and Master");
        const auto out2 = rig.engine->addChannel (false, "Headphones");
        const auto in2 = rig.engine->addChannel (true, "Headset mic");
        r.check (out2 == "out_2" && in2 == "in_2", "channels added", juce::String (out2 + " " + in2));
        rig.engine->setChannelDevice (out2, headsetOut);
        rig.engine->setChannelDevice (in2, headsetMic);
        rig.run (1.2);
        r.check (find (out2).running && find (out2).bridgeMs > 0.0, "output channel plays on the headset through its clock bridge", find (out2).status);
        r.check (find (in2).running && find (in2).bridgeMs > 0.0, "input channel records the headset mic through its clock bridge", find (in2).status);

        // Its own graph: the output channel hears the second input.
        r.check (rig.engine->setEditChannel (out2), "editing the output channel's graph");
        NodeGraph g;
        g.addNode (chain::mic, "input").props["channel"] = in2;
        g.addNode (chain::out, "output");
        g.connect (chain::mic, 0, chain::out, 0);
        r.check (rig.engine->setCustomGraph (g).isEmpty(), "output channel graph set (Microphone node on input channel 2)");
        r.check (rig.engine->getMainGraph().getGraph().findNode (chain::soundboard) != nullptr, "the main output's graph is untouched");
        rig.run (0.3);
        r.check (rig.engine->getStatus().mutedBlocks == 0, "no blocks muted");

        rig.relaunch();
        rig.run (1.2);
        bool restored = rig.engine->getChannels().size() == 5 && find (out2).device == headsetOut && find (in2).device == headsetMic
                        && find (out2).name == "Headphones";
        rig.engine->setEditChannel (out2);
        const auto restoredGraph = rig.engine->getGraphSnapshot();   // keep it: findNode points into it
        const auto* mic = restoredGraph.findNode (chain::mic);
        restored = restored && mic != nullptr && mic->props.count ("channel") != 0 && mic->props.at ("channel") == in2;
        juce::String why = "file " + juce::String (channelsFile.existsAsFile() ? "exists" : "MISSING") + ";";
        for (const auto& c : rig.engine->getChannels())
            why << " " << c.id << "=" << c.name << "/" << c.device;
        why << "; mic channel=" << (mic != nullptr && mic->props.count ("channel") != 0 ? juce::String (mic->props.at ("channel")) : juce::String ("none"));
        r.check (restored, "channels, devices and graphs come back after a relaunch", why);
        r.check (find (out2).running && find (in2).running, "both channel devices reopened after the relaunch");
        r.check (! rig.engine->removeChannel ("out_1") && ! rig.engine->removeChannel (AudioEngine::masterId) && rig.engine->removeChannel (in2)
                     && rig.engine->getEditChannel() == out2,
                 "main channels and Master can't be removed; an extra one can");
        rig.engine->removeChannel (out2);
        r.check (rig.engine->getEditChannel() == "out_1" && rig.engine->getChannels().size() == 3, "back to the main output after removing");
        rig.engine = nullptr;
        channelsFile.deleteFile();
    }

    {
        r.section ("8d. Standalone graphs (D31): autosave, one graph on two channels, offline editing; input sends (D32)");
        Rig rig (savedPreference (DeviceModePolicy::shared, sonarMic, sonarGaming));
        const auto channelsFile = rig.graphFile.getFile().getSiblingFile (rig.graphFile.getFile().getFileNameWithoutExtension() + ".channels.json");
        rig.engine->start();
        rig.run (0.3);
        auto& lib = rig.engine->getLibrary();
        auto hasNode = [] (const NodeGraph& g, const char* type)
        {
            return std::any_of (g.nodes.begin(), g.nodes.end(), [type] (const NodeSpec& n) { return n.type == type; });
        };
        const auto out2 = rig.engine->addChannel (false, "Headphones");
        const auto in2 = rig.engine->addChannel (true, "Headset mic");
        rig.engine->setChannelDevice (out2, headsetOut);
        rig.engine->setChannelDevice (in2, headsetMic);
        rig.engine->setEditChannel ("out_1");
        rig.engine->setVoiceEffects ({ { "pitch_shift_1", "pitch_shift", {} } });
        rig.run (1.3);
        const auto mine = rig.engine->getEditGraph();
        const auto* saved = lib.find (mine);
        r.check (saved != nullptr && ! saved->builtin && ! rig.engine->isVoiceModified(),
                 "an edit is saved into My Library within a second (a starter becomes a copy)",
                 saved != nullptr ? saved->name : juce::String ("nothing saved"));
        r.check (rig.engine->assignGraph (out2, mine).isEmpty() && rig.engine->getChannelsUsing (mine).size() == 2,
                 "the same graph runs on the headphones channel too");
        rig.engine->setVoiceEffects ({ { "pitch_shift_1", "pitch_shift", {} }, { "reverb_1", "reverb", {} } });
        rig.run (1.3);
        rig.engine->setEditChannel (out2);
        r.check (hasNode (rig.engine->getGraphSnapshot(), "reverb"), "editing it on one channel changes it on the other");
        NodeGraph offline;
        offline.addNode (chain::mic, "input");
        offline.addNode ("echo_1", "delay");
        offline.addNode (chain::out, "output");
        offline.connect (chain::mic, 0, "echo_1", 0);
        offline.connect ("echo_1", 0, chain::out, 0);
        const auto fresh = rig.engine->createGraph ("Offline test", offline);
        r.check (! fresh.empty() && rig.engine->isEditingOffline() && rig.engine->getChannelsUsing (fresh).empty(),
                 "a new graph is edited offline (no channel runs it)");
        offline.addNode ("reverb_1", "reverb");
        offline.connections.clear();
        offline.connect (chain::mic, 0, "echo_1", 0);
        offline.connect ("echo_1", 0, "reverb_1", 0);
        offline.connect ("reverb_1", 0, chain::out, 0);
        r.check (rig.engine->setCustomGraph (offline).isEmpty(), "an offline edit is accepted");
        rig.run (1.3);
        const auto* f = lib.find (fresh);
        r.check (f != nullptr && f->graph && hasNode (*f->graph, "reverb"), "offline edits are autosaved too");
        r.check (rig.engine->assignGraph (out2, fresh).isEmpty() && ! rig.engine->isEditingOffline() && rig.engine->getEditChannel() == out2,
                 "Use on: the offline graph runs on a channel and is then edited live there");
        r.check (rig.engine->setChannelSend (in2, "out_1", true) && ! rig.engine->setChannelSend ("out_1", in2, true),
                 "an input channel can be sent to an output channel (not the other way round)");
        rig.run (0.5);
        r.check (rig.engine->getStatus().mutedBlocks == 0, "no blocks muted with a send");
        rig.relaunch();
        rig.run (1.2);
        bool sent = false;
        std::string runs;
        for (const auto& c : rig.engine->getChannels())
        {
            if (c.id == in2)
                sent = std::find (c.sends.begin(), c.sends.end(), std::string ("out_1")) != c.sends.end();
            if (c.id == out2)
                runs = c.graphId;
        }
        r.check (sent && runs == fresh, "sends and each channel's graph come back after a relaunch", juce::String (runs));
        rig.engine->removeChannel (in2);
        rig.engine->removeChannel (out2);
        rig.engine = nullptr;
        channelsFile.deleteFile();
    }

    {
        r.section ("8e. Apps on channels (D35): the built-in test app recorded into a channel, moved, Master and take over");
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
        r.check (app (tone).playing && app (tone).channel.empty() && app (other).channel.empty(),
                 "playing apps are listed and start on Master");
        const auto in2 = rig.engine->addChannel (true, "Apps in");   // no device: only its apps
        const auto out2 = rig.engine->addChannel (false, "Headphones");
        rig.engine->setChannelDevice (out2, headsetOut);
        r.check (rig.engine->assignApp (tone, in2), "the test app is put on an input channel");
        rig.run (1.0);
        const auto onIn = level (in2);
        r.check (app (tone).captured && app (tone).status.isEmpty() && app (tone).channel == in2,
                 "it is recorded into that channel", app (tone).status);
        r.check (onIn > 0.1f, "its sound arrives in the channel's graph (meter after the graph)", juce::String (onIn));
        r.check (rig.engine->assignApp (tone, out2) && app (tone).channel == out2, "dragged onto the headphones channel");
        rig.run (0.5);
        const auto inAfter = level (in2);
        r.check (inAfter < 0.01f && app (tone).captured, "moved: no longer on the input channel, still recorded", juce::String (inAfter));
        r.check (rig.engine->getStatus().mutedBlocks == 0, "no blocks muted with an app on a channel");
        r.check (! app (other).captured, "an app on Master plays normally (not recorded) while take over is off");

        rig.engine->setTakeOver (true);
        rig.run (0.8);
        AudioEngine::ChannelInfo master;
        for (const auto& c : rig.engine->getChannels())
            if (c.master)
                master = c;
        r.check (app (other).captured && master.device.isNotEmpty(), "take over: the apps on Master are recorded and Master plays on a real device",
                 master.device + " / " + app (other).status);
        r.check (mutedFile.existsAsFile() && mutedFile.loadFileAsString().contains (other),
                 "the apps muted in Windows are remembered (unmuted after a crash)");

        rig.relaunch();
        rig.run (1.0);
        r.check (rig.engine->isTakeOver() && app (tone).channel == out2 && app (tone).captured,
                 "take over and the app's channel come back after a relaunch", app (tone).channel);
        rig.engine->setTakeOver (false);
        rig.run (0.3);
        r.check (! app (other).captured && ! rig.engine->isTakeOver(), "take over off: the other apps play normally again");
        r.check (rig.engine->assignApp (tone, AudioEngine::masterId) && app (tone).channel.empty() && ! app (tone).captured,
                 "back to Master: the app plays normally");
        r.check (! rig.engine->removeChannel (AudioEngine::masterId), "Master can't be removed");
        rig.engine->assignApp (tone, out2);
        rig.run (0.3);
        rig.engine = nullptr;
        r.check (! mutedFile.existsAsFile(), "quitting unmutes every app (the list is cleared)");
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
        r.check (rig.engine->isCustomGraph(), "engine is in graph mode");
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
        bad.removeNode (chain::out);
        r.check (rig.engine->setCustomGraph (bad).isNotEmpty() && rig.engine->getGraphSnapshot().findNode (chain::out) != nullptr,
                 "a graph without an Output is refused; the running voice is unchanged");

        rig.engine->setBypassed (true);
        rig.run (0.2);
        r.check (rig.engine->getGraph().getLatencySamples() == 0, "Bypass on a graph voice: zero latency (every effect skipped)");
        rig.engine->setBypassed (false);

        rig.engine->setCustomGraph (harmony->graph);
        rig.run (1.2);   // saved within a second
        rig.relaunch();
        rig.run (0.5);
        r.check (rig.engine->isCustomGraph() && NodeGraph::sameStructure (rig.engine->getGraphSnapshot(), harmony->graph),
                 "the custom graph comes back after a relaunch (not flattened to a chain)");

        // A saved voice this version can't run -> fail-safe: mic disconnected, soundboard alive.
        rig.engine = nullptr;
        auto unknown = voice::buildGraph ({ { "pitch_shift_1", "pitch_shift", {} } });
        unknown.findNode ("pitch_shift_1")->type = "neural_voice";
        rig.graphFile.getFile().replaceWithText (unknown.toJson());
        rig.create();
        rig.engine->start();
        rig.run (0.5);
        const auto g = rig.engine->getGraphSnapshot();
        const bool micConnected = std::any_of (g.connections.begin(), g.connections.end(),
                                               [] (const Connection& c) { return c.from.node == chain::mic; });
        r.check (rig.engine->getGraphProblem().isNotEmpty() && ! micConnected,
                 "unusable saved voice -> fail-safe graph, the raw mic is NOT sent", rig.engine->getGraphProblem());
        r.check (g.findNode (chain::soundboard) != nullptr && rig.engine->getStatus().deviceOpen, "soundboard path and device still work");
        r.check (rig.graphFile.getFile().getSiblingFile (rig.graphFile.getFile().getFileNameWithoutExtension() + ".unusable.json").existsAsFile(),
                 "the unusable file is kept as *.unusable.json");
        rig.engine->setVoiceEffects ({});
        r.check (rig.engine->getGraphProblem().isEmpty(), "choosing a voice clears the fail-safe");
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

        // Next voice after an edit (D31): the edit was autosaved as a user
        // graph ("My <starter>" / "My voice"), never lost, then out_1 runs the next one.
        auto& lib = rig.engine->getLibrary();
        rig.engine->setVoiceEffects ({ { "pitch_shift_1", "pitch_shift", {} } });
        const auto before = lib.all().size();
        keys->pressRegistered ({ ctrl | shift, vk::f8 });
        const auto* active = lib.find (lib.getActiveId());
        bool kept = false;
        juce::String names;
        for (const auto* v : lib.all())
        {
            names << v->name << (v->builtin ? "" : "*") << ", ";
            const bool hasPitch = v->effects.size() == 1
                                  || (v->graph && std::any_of (v->graph->nodes.begin(), v->graph->nodes.end(),
                                                               [] (const NodeSpec& n) { return n.type == "pitch_shift"; }));
            kept = kept || (! v->builtin && hasPitch);
        }
        // A user graph is updated in place; a starter's edit becomes one new entry.
        const auto after = lib.all().size();
        r.check (active != nullptr && (after == before || after == before + 1) && kept && ! rig.engine->isVoiceModified()
                     && ! active->name.startsWith ("My "),
                 "Ctrl+Shift+F8 loads the next voice; the edited one was autosaved to My Library",
                 (active != nullptr ? active->name : juce::String ("no active voice")) + " | " + names
                     + juce::String ((int) before) + " -> " + juce::String ((int) lib.all().size()));
        const auto firstId = lib.getActiveId();
        keys->pressRegistered ({ ctrl | shift, vk::f8 });
        r.check (lib.getActiveId() != firstId && lib.all().size() == after, "next again: no extra copy for an unchanged voice");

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
