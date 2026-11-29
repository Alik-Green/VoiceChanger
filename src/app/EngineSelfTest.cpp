#include "EngineSelfTest.h"

#include "app/AudioEngine.h"
#include "core/DeviceModePolicy.h"

#include <cmath>
#include <functional>
#include <memory>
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
    juce::Array<double> getAvailableSampleRates() override { return { 44100.0, 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 128, 256, 480 }; }
    int getDefaultBufferSize() override { return 480; }

    juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double rate, int buffer) override
    {
        close();
        lastError = world.openRule ? world.openRule (getTypeName(), inName, outName) : juce::String();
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
                                                });
    }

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
        r.check (s.message.contains ("because"), "explains the fallback", s.message);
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

    r.out << "ENGINE SELFTEST -> " << (r.failures == 0 ? "PASS" : "FAIL (" + std::to_string (r.failures) + ")") << "\n";
    return { r.failures == 0, r.out.str() };
}

} // namespace vc
