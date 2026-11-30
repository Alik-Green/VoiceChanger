// Auto (device rate) selection, open planning, fallback reporting and the
// "a fallback is never persisted as the preference" contract - with a mock probe.

#include "TestHarness.h"

#include "core/DeviceModePolicy.h"
#include "core/DeviceOpenPlanner.h"
#include "core/DevicePreferenceIO.h"
#include "core/LatencyReport.h"
#include "core/SettingsStore.h"

using namespace vc;

namespace {

const std::string mic = "Headset Microphone (CORSAIR HS80 RGB Wireless Gaming Headset)";
const std::string sonar = "SteelSeries Sonar - Gaming (SteelSeries Sonar Virtual Audio Device)";

const std::vector<std::string> wasapiTypes { DeviceModePolicy::shared, DeviceModePolicy::exclusive,
                                             DeviceModePolicy::lowLatency, "DirectSound" };

ProbedDevice dev (const std::string& name, bool isInput, double rate, std::vector<double> exclusiveRates = {})
{
    ProbedDevice d;
    d.name = name;
    d.isInput = isInput;
    d.mix.valid = rate > 0.0;
    d.mix.sampleRate = rate;
    d.mix.channels = isInput ? 1 : 2;
    d.mix.bitsPerSample = 32;
    d.mix.isFloat = true;
    d.exclusive.supportedRates = std::move (exclusiveRates);
    if (rate <= 0.0)
        d.mix.error = "GetMixFormat failed (0x88890004)";
    return d;
}

/** Mock probe = a fixed report (the planner consumes ProbeReport directly). */
struct MockProbe final : IDeviceProbe
{
    ProbeReport report;
    int calls = 0;
    ProbeReport probe() override { ++calls; return report; }
};

ProbeReport machine (double micRate, double outRate, std::vector<double> micRates = {}, std::vector<double> outRates = {})
{
    ProbeReport r;
    r.ok = true;
    r.platform = "mock";
    r.devices.push_back (dev (mic, true, micRate, std::move (micRates)));
    r.devices.push_back (dev (sonar, false, outRate, std::move (outRates)));
    return r;
}

DevicePreference autoPref()
{
    DevicePreference p;
    p.input = mic;
    p.output = sonar;
    return p;
}

bool contains (const std::string& s, const std::string& what) { return s.find (what) != std::string::npos; }

} // namespace

TEST (auto_rate_equal_native_rates_open_low_latency_at_that_rate)
{
    MockProbe probe;
    probe.report = machine (96000.0, 96000.0);
    const auto plan = planOpen (autoPref(), probe.probe(), wasapiTypes, sonar);
    CHECK_EQ (probe.calls, 1);
    CHECK_NEAR (plan.rate.rate, 96000.0, 0.0);
    CHECK (plan.rate.nativeMatch && plan.rate.tryLowLatency && plan.rate.fix.empty());
    CHECK (plan.preferredType == DeviceModePolicy::lowLatency);
    CHECK (! plan.attempts.empty());
    CHECK (plan.attempts[0].type == DeviceModePolicy::lowLatency);
    CHECK_NEAR (plan.attempts[0].rate, 96000.0, 0.0);
    CHECK (plan.attempts[0].why == "preferred");
    // Auto never picks Exclusive (it locks the device away from other apps).
    for (const auto& a : plan.attempts)
        CHECK (a.type != DeviceModePolicy::exclusive);

    const auto o = describeOutcome (plan, 0, {});
    CHECK (o.opened && ! o.fallback);
    CHECK (contains (o.summary, "as preferred"));
}

TEST (auto_rate_differing_rates_name_the_odd_device_and_skip_low_latency)
{
    const auto plan = planOpen (autoPref(), machine (48000.0, 96000.0), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 96000.0, 0.0);   // the output's native rate
    CHECK (! plan.rate.tryLowLatency && ! plan.rate.nativeMatch);
    CHECK (contains (plan.rate.oddDevice, "microphone"));
    CHECK (contains (plan.rate.explanation, "48 kHz") && contains (plan.rate.explanation, "96 kHz"));
    CHECK (contains (plan.rate.fix, "Set the microphone") && contains (plan.rate.fix, "96 kHz"));
    CHECK (contains (plan.rate.fix, "Default Format"));
    for (const auto& a : plan.attempts)
        CHECK (a.type != DeviceModePolicy::lowLatency);
    CHECK (plan.attempts[0].type == DeviceModePolicy::shared);
    CHECK (! plan.notes.empty() && contains (plan.notes[0], "Low Latency Mode skipped"));

    const auto o = describeOutcome (plan, 0, {});
    CHECK (o.opened && o.fallback);   // running in plain shared instead of the preferred mode
    CHECK (contains (o.summary, "preferred: " + std::string (DeviceModePolicy::lowLatency)));
    CHECK (contains (o.summary, "Fix:"));
}

TEST (auto_rate_above_the_cap_is_treated_like_a_mismatch)
{
    auto pref = autoPref();
    pref.maxAutoRate = 96000.0;
    auto plan = planOpen (pref, machine (192000.0, 192000.0), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 96000.0, 0.0);
    CHECK (! plan.rate.tryLowLatency);
    CHECK (plan.rate.oddDevice == "both devices");
    CHECK (contains (plan.rate.fix, "Max auto rate"));

    // One device above the cap: the other device's rate wins.
    plan = planOpen (pref, machine (48000.0, 192000.0), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 48000.0, 0.0);
    CHECK (contains (plan.rate.oddDevice, "output"));
    CHECK (contains (plan.rate.fix, "Max auto rate"));

    // Raising the cap makes 192 kHz acceptable again.
    pref.maxAutoRate = 192000.0;
    plan = planOpen (pref, machine (192000.0, 192000.0), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 192000.0, 0.0);
    CHECK (plan.rate.tryLowLatency);
}

TEST (auto_rate_probe_failure_uses_48k_and_still_tries_low_latency)
{
    ProbeReport failed;
    failed.ok = false;
    failed.error = "CoCreateInstance(MMDeviceEnumerator) failed: 0x800401F0";
    auto plan = planOpen (autoPref(), failed, wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 48000.0, 0.0);
    CHECK (plan.rate.tryLowLatency && ! plan.rate.probeUsable);
    CHECK (contains (plan.rate.explanation, "0x800401F0"));
    CHECK (plan.attempts[0].type == DeviceModePolicy::lowLatency);

    // One endpoint's format unreadable: same, and the device is named.
    plan = planOpen (autoPref(), machine (0.0, 48000.0), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 48000.0, 0.0);
    CHECK (contains (plan.rate.explanation, "microphone"));
    CHECK (contains (plan.rate.explanation, "GetMixFormat failed"));

    // Device missing from the probe entirely.
    auto pref = autoPref();
    pref.input = "Some USB Mic";
    plan = planOpen (pref, machine (48000.0, 48000.0), wasapiTypes, sonar);
    CHECK (contains (plan.rate.explanation, "not found"));
}

TEST (auto_rate_prefers_a_rate_the_other_device_supports)
{
    // Output runs at 96 kHz but the mic's driver only offers 44.1/48 kHz: the
    // achievable fix is "set the output to 48 kHz", so 48 kHz is chosen.
    auto plan = planOpen (autoPref(), machine (48000.0, 96000.0, { 44100.0, 48000.0 }, { 48000.0, 96000.0 }), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 48000.0, 0.0);
    CHECK (contains (plan.rate.oddDevice, "output"));
    CHECK (contains (plan.rate.fix, "Set the output") && contains (plan.rate.fix, "48 kHz"));
    CHECK (! contains (plan.rate.fix, "doesn't list"));

    // Neither side supports the other's rate: falls back to the output's rate
    // and says the driver doesn't list it.
    plan = planOpen (autoPref(), machine (48000.0, 96000.0, { 48000.0 }, { 96000.0 }), wasapiTypes, sonar);
    CHECK_NEAR (plan.rate.rate, 96000.0, 0.0);
    CHECK (contains (plan.rate.fix, "doesn't list"));
}

TEST (explicit_rate_and_mode_are_respected_and_mismatch_is_explained)
{
    auto pref = autoPref();
    pref.sampleRate = 48000.0;
    auto plan = planOpen (pref, machine (96000.0, 96000.0), wasapiTypes, sonar);
    CHECK (! plan.rate.automatic);
    CHECK_NEAR (plan.rate.rate, 48000.0, 0.0);
    CHECK (! plan.rate.tryLowLatency);
    CHECK (contains (plan.rate.explanation, "You chose 48 kHz"));
    CHECK (contains (plan.rate.fix, "Auto"));

    pref.sampleRate = 96000.0;
    pref.mode = DeviceModePolicy::exclusive;
    plan = planOpen (pref, machine (96000.0, 96000.0), wasapiTypes, sonar);
    CHECK (plan.preferredType == DeviceModePolicy::exclusive);
    CHECK (plan.attempts[0].type == DeviceModePolicy::exclusive);
    CHECK (plan.attempts[1].type == DeviceModePolicy::shared);   // fallback
    CHECK (plan.rate.nativeMatch);

    // A mode that doesn't exist in this build -> Auto, with a note.
    pref.mode = "ASIO";
    plan = planOpen (pref, machine (96000.0, 96000.0), wasapiTypes, sonar);
    CHECK (plan.preferredType == DeviceModePolicy::lowLatency);
    CHECK (! plan.notes.empty());
}

TEST (failed_low_latency_open_is_reported_with_the_juce_error)
{
    const auto plan = planOpen (autoPref(), machine (48000.0, 48000.0), wasapiTypes, sonar);
    const std::vector<std::string> failures { "Windows Audio (Low Latency Mode) @ 48 kHz: Couldn't open the input device!" };
    const auto o = describeOutcome (plan, 1, failures);
    CHECK (o.opened && o.fallback);
    CHECK (o.openedAttempt.type == DeviceModePolicy::shared);
    CHECK (contains (o.summary, "Couldn't open the input device!"));

    const auto none = describeOutcome (plan, -1, failures);
    CHECK (! none.opened);
    CHECK (contains (none.summary, "Couldn't open the audio devices"));
}

TEST (a_fallback_is_never_persisted_as_the_preference)
{
    juce::TemporaryFile tmp (".json");
    SettingsStore store (tmp.getFile());
    DeviceSettings pref;   // Auto mode, Auto rate
    pref.inputDevice = mic;
    pref.outputDevice = sonar;
    CHECK (store.saveDeviceSettings (pref));

    // Low Latency fails, plain shared opens at a different rate.
    const auto plan = planOpen (toPreference (pref, pref.inputDevice, pref.outputDevice), machine (48000.0, 96000.0),
                                wasapiTypes, sonar);
    const auto outcome = describeOutcome (plan, 0, {});
    CHECK (outcome.fallback);
    CHECK (store.saveLastOpened (toLastOpened (outcome, 960)));   // what the engine writes after an open

    const auto loaded = store.load();
    CHECK (loaded.device == pref);                       // preference untouched
    CHECK (loaded.device.isAutoMode() && loaded.device.isAutoRate());
    CHECK (loaded.lastOpened.fallback);
    CHECK (loaded.lastOpened.mode == DeviceModePolicy::shared);
    CHECK_NEAR (loaded.lastOpened.sampleRate, 96000.0, 0.0);
    CHECK (loaded.lastOpened.reason.contains ("Fix:"));

    // Next launch plans from the preference again: Low Latency is retried
    // as soon as the Windows rates match.
    const auto next = planOpen (toPreference (loaded.device, loaded.device.inputDevice, loaded.device.outputDevice),
                                machine (96000.0, 96000.0), wasapiTypes, sonar);
    CHECK (next.attempts[0].type == DeviceModePolicy::lowLatency);
}

TEST (latency_report_text_and_json_cover_preference_actual_and_probe)
{
    LatencyReportData d;
    d.context = "diagnostics (no stream opened)";
    d.preferredMode = "auto";
    d.input = mic;
    d.output = sonar;
    d.probe = machine (48000.0, 96000.0);
    d.probe.devices[1].looksVirtual = Tri::yes;
    d.probe.devices[1].virtualReason = "software-enumerated device (ROOT)";
    d.probe.devices[0].shared.error = "IAudioClient3 not available";
    d.plan = planOpen (toPreference (DeviceSettings {}, mic, sonar), d.probe, wasapiTypes, sonar);
    const auto text = latencyReportText (d);
    CHECK (contains (text, "PREFERENCE") && contains (text, "Auto (lowest latency)"));
    CHECK (contains (text, "How to fix"));
    CHECK (contains (text, "no stream open"));
    CHECK (contains (text, "IAudioClient3 not available"));
    CHECK (contains (text, "looks virtual: yes"));
    CHECK (contains (text, "driver does NOT report"));

    const auto json = juce::JSON::toString (latencyReportJson (d));
    juce::var parsed;
    CHECK (juce::JSON::parse (json, parsed).wasOk());
    CHECK_EQ ((int) parsed.getProperty ("schemaVersion", 0), 1);
    CHECK (parsed.getProperty ("probe", {}).getProperty ("devices", {}).size() == 2);
    CHECK ((double) parsed.getProperty ("rateDecision", {}).getProperty ("rate", 0.0) == 96000.0);
}

#include "core/EventLog.h"
#include "core/Redact.h"

TEST (feedback_report_redacts_personal_paths_and_names)
{
    const PersonalInfo p { "C:\\Users\\alikg", "alikg", "DESKTOP-AB12", "" };
    const auto out = redactPersonal ("Settings file: C:\\Users\\AlikG\\AppData\\Roaming\\VoiceChanger\\settings.json\n"
                                     "graph c:/users/alikg/x.json, user alikg on DESKTOP-AB12, mic Headset Microphone (HS80)",
                                     p);
    CHECK (out.find ("alikg") == std::string::npos);
    CHECK (out.find ("AlikG") == std::string::npos);
    CHECK (out.find ("DESKTOP-AB12") == std::string::npos);
    CHECK (out.find ("%USERPROFILE%\\AppData") != std::string::npos);
    CHECK (out.find ("%USERPROFILE%/x.json") != std::string::npos);
    CHECK (out.find ("Headset Microphone (HS80)") != std::string::npos);   // device names are kept
    CHECK (redactPersonal ("a b c", { "", "a", "b", "" }) == "a b c");      // too short to redact safely
    CHECK (redactPersonal ("Output: Headphones (Alex's AirPods) by Alex Smith", { "", "", "", "Alex Smith" })
           == "Output: Headphones (<name>'s AirPods) by <name>");
    CHECK (redactPersonal ("It's fine, there's a fix", {}) == "It's fine, there's a fix");

    EventLog log (3);
    log.add (EventLog::Level::warning, "fallback", "t1");
    log.add (EventLog::Level::warning, "fallback", "t2");
    log.add (EventLog::Level::info, "opened", "t3");
    log.add (EventLog::Level::error, "no device", "t4");
    log.add (EventLog::Level::error, "x", "t5");
    const auto warn = log.recent();
    CHECK_EQ ((int) warn.size(), 2);   // capacity 3 dropped the oldest; info filtered out
    CHECK (warn.back().text == "x");
}
