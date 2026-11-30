#include "LatencyReport.h"

#include <cmath>
#include <iomanip>
#include <sstream>

namespace vc {

namespace {

std::string ms (int samples, double rate)
{
    if (samples < 0 || rate <= 0.0)
        return "n/a";
    std::ostringstream s;
    s << samples << " samples = " << std::fixed << std::setprecision (2) << samples * 1000.0 / rate << " ms";
    return s.str();
}

std::string framesMs (std::uint32_t frames, double rate)
{
    std::ostringstream s;
    s << frames;
    if (rate > 0.0)
        s << " (" << std::fixed << std::setprecision (2) << frames * 1000.0 / rate << " ms)";
    return s.str();
}

std::string rateOrAuto (double r) { return r <= 0.0 ? std::string ("Auto (device rate)") : formatRate (r); }
std::string modeOrAuto (const std::string& m) { return m.empty() || m == "auto" ? std::string ("Auto (lowest latency)") : m; }

void deviceText (std::ostringstream& o, const ProbedDevice& d)
{
    o << "  " << (d.isInput ? "[in]  " : "[out] ") << d.name << "\n";
    if (! d.adapterName.empty())
        o << "        adapter: " << d.adapterName << "\n";
    o << "        endpoint: " << (d.endpointId.empty() ? "n/a" : d.endpointId) << "\n";
    if (d.mix.valid)
        o << "        Windows mix format: " << formatRate (d.mix.sampleRate) << ", " << d.mix.channels << " ch, "
          << d.mix.bitsPerSample << "-bit" << (d.mix.validBits != d.mix.bitsPerSample && d.mix.validBits > 0 ? " (" + std::to_string (d.mix.validBits) + " valid)" : "")
          << (d.mix.isFloat ? " float" : " PCM") << "\n";
    else
        o << "        Windows mix format: unavailable (" << d.mix.error << ")\n";
    if (d.shared.valid)
        o << "        shared engine period (IAudioClient3): default " << framesMs (d.shared.defaultFrames, d.mix.sampleRate)
          << ", fundamental " << framesMs (d.shared.fundamentalFrames, d.mix.sampleRate) << ", min "
          << framesMs (d.shared.minFrames, d.mix.sampleRate) << ", max " << framesMs (d.shared.maxFrames, d.mix.sampleRate) << "\n";
    else
        o << "        shared engine period (IAudioClient3): unavailable (" << d.shared.error << ")\n";
    if (d.exclusive.periodsValid)
        o << "        device period (GetDevicePeriod): default " << std::fixed << std::setprecision (2) << d.exclusive.defaultPeriodMs
          << " ms, exclusive minimum " << d.exclusive.minimumPeriodMs << " ms\n";
    else
        o << "        device period (GetDevicePeriod): unavailable (" << d.exclusive.periodsError << ")\n";
    o << "        exclusive mode permitted: " << triName (d.exclusive.permitted)
      << (d.exclusive.permittedDetail.empty() ? "" : " (" + d.exclusive.permittedDetail + ")") << "\n";
    if (! d.exclusive.supportedRates.empty())
    {
        o << "        exclusive-mode rates the driver accepts:";
        for (auto r : d.exclusive.supportedRates)
            o << " " << formatRate (r);
        o << "\n";
    }
    o << "        looks virtual: " << triName (d.looksVirtual) << (d.virtualReason.empty() ? "" : " (" + d.virtualReason + ")") << "\n";
}

juce::var deviceJson (const ProbedDevice& d)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("flow", d.isInput ? "input" : "output");
    o->setProperty ("name", juce::String (d.name));
    o->setProperty ("endpointId", juce::String (d.endpointId));
    o->setProperty ("adapter", juce::String (d.adapterName));
    auto* mix = new juce::DynamicObject();
    mix->setProperty ("valid", d.mix.valid);
    mix->setProperty ("sampleRate", d.mix.sampleRate);
    mix->setProperty ("channels", d.mix.channels);
    mix->setProperty ("bitsPerSample", d.mix.bitsPerSample);
    mix->setProperty ("validBits", d.mix.validBits);
    mix->setProperty ("float", d.mix.isFloat);
    mix->setProperty ("error", juce::String (d.mix.error));
    o->setProperty ("mixFormat", juce::var (mix));
    auto* sh = new juce::DynamicObject();
    sh->setProperty ("valid", d.shared.valid);
    sh->setProperty ("defaultFrames", (int) d.shared.defaultFrames);
    sh->setProperty ("fundamentalFrames", (int) d.shared.fundamentalFrames);
    sh->setProperty ("minFrames", (int) d.shared.minFrames);
    sh->setProperty ("maxFrames", (int) d.shared.maxFrames);
    sh->setProperty ("error", juce::String (d.shared.error));
    o->setProperty ("sharedEnginePeriod", juce::var (sh));
    auto* ex = new juce::DynamicObject();
    ex->setProperty ("periodsValid", d.exclusive.periodsValid);
    ex->setProperty ("defaultPeriodMs", d.exclusive.defaultPeriodMs);
    ex->setProperty ("minimumPeriodMs", d.exclusive.minimumPeriodMs);
    ex->setProperty ("periodsError", juce::String (d.exclusive.periodsError));
    ex->setProperty ("permitted", triName (d.exclusive.permitted));
    ex->setProperty ("permittedDetail", juce::String (d.exclusive.permittedDetail));
    juce::Array<juce::var> rates;
    for (auto r : d.exclusive.supportedRates)
        rates.add (r);
    ex->setProperty ("supportedRates", rates);
    o->setProperty ("exclusive", juce::var (ex));
    o->setProperty ("looksVirtual", triName (d.looksVirtual));
    o->setProperty ("virtualReason", juce::String (d.virtualReason));
    return juce::var (o);
}

bool anyVirtual (const LatencyReportData& r)
{
    for (const auto* d : { r.probe.find (r.input, true), r.probe.find (r.output, false) })
        if (d != nullptr && d->looksVirtual == Tri::yes)
            return true;
    return false;
}

} // namespace

std::string latencyReportText (const LatencyReportData& r)
{
    std::ostringstream o;
    o << "VoiceChanger latency report" << (r.appVersion.empty() ? "" : " (v" + r.appVersion + ")") << " - " << r.context << "\n\n";

    o << "PREFERENCE (what you chose; retried on every launch and device change)\n"
      << "  mode: " << modeOrAuto (r.preferredMode) << "\n"
      << "  sample rate: " << rateOrAuto (r.preferredRate) << (r.preferredRate <= 0.0 ? ", max " + formatRate (r.maxAutoRate) : "") << "\n"
      << "  buffer: " << (r.preferredBuffer > 0 ? std::to_string (r.preferredBuffer) + " samples" : std::string ("auto")) << "\n"
      << "  microphone: " << (r.input.empty() ? "(none)" : r.input) << "\n"
      << "  output: " << (r.output.empty() ? "(none)" : r.output) << "\n\n";

    o << "AUTO RATE DECISION\n  " << r.plan.rate.explanation << "\n";
    if (! r.plan.rate.fix.empty())
        o << "  How to fix: " << r.plan.rate.fix << "\n";
    for (const auto& n : r.plan.notes)
        o << "  Note: " << n << "\n";
    o << "\nOPEN PLAN (in order)\n";
    for (size_t i = 0; i < r.plan.attempts.size(); ++i)
    {
        const auto& a = r.plan.attempts[i];
        o << "  " << i + 1 << ". " << a.type << " @ " << formatRate (a.rate) << " | in: " << (a.input.empty() ? "-" : a.input)
          << " | out: " << (a.output.empty() ? "-" : a.output) << " [" << a.why << "]\n";
    }
    if (r.plan.attempts.empty())
        o << "  (nothing to try: no devices)\n";

    o << "\nACTUAL\n";
    if (! r.streamOpen)
    {
        o << "  no stream open" << (r.context.find ("diagnostics") != std::string::npos ? " (diagnostics never opens one)" : "") << "\n";
    }
    else
    {
        o << "  mode: " << r.actualMode << (r.fallback ? "  <- FALLBACK" : "") << "\n"
          << "  microphone: " << r.actualInput << "\n  output: " << r.actualOutput << "\n"
          << "  rate: requested " << formatRate (r.requestedRate) << ", actual " << formatRate (r.actualRate) << "\n"
          << "  buffer: requested " << (r.requestedBuffer > 0 ? std::to_string (r.requestedBuffer) : std::string ("default"))
          << ", actual " << ms (r.actualBuffer, r.actualRate) << "\n"
          << "  input latency (reported by the driver): " << ms (r.driverInputLatency, r.actualRate) << "\n"
          << "  output latency (reported by the driver): " << ms (r.driverOutputLatency, r.actualRate) << "\n"
          << "  app latency (effects, measured in CI): " << ms (r.appLatency, r.actualRate) << "\n";
        if (r.driverInputLatency >= 0 && r.driverOutputLatency >= 0)
            o << "  total (driver-reported + app): "
              << ms (r.driverInputLatency + r.driverOutputLatency + r.appLatency, r.actualRate) << "\n";
    }
    if (! r.outcomeSummary.empty())
        o << "  " << r.outcomeSummary << "\n";
    for (const auto& f : r.failures)
        o << "  failed attempt: " << f << "\n";

    o << "\nMONITOR (second output, hear yourself)\n";
    if (! r.monitor.enabled)
        o << "  off\n";
    else
    {
        o << "  device: " << (r.monitor.device.empty() ? std::string ("(not chosen)") : r.monitor.device) << "\n"
          << "  state: " << r.monitor.state << "\n";
        if (r.monitor.running)
        {
            o << std::fixed << std::setprecision (1)
              << "  rate " << formatRate (r.monitor.rate) << ", buffer " << r.monitor.buffer
              << (r.monitor.resampling ? " (resampled, monitor only)" : "") << "\n"
              << "  output latency (reported by the driver): " << r.monitor.outputLatencyMs << " ms\n"
              << "  drift buffer (app): " << r.monitor.bridgeMs << " ms, clock difference "
              << std::setprecision (0) << r.monitor.correctionPpm << " ppm\n" << std::setprecision (1)
              << "  mic-to-ears estimate: " << r.monitor.totalMs << " ms\n"
              << "  monitor dropouts " << r.monitor.underruns << ", skips " << r.monitor.resyncs << "\n";
        }
    }

    o << "\nDEVICES (read-only probe, no stream opened) - " << r.probe.platform;
    if (r.probe.durationMs >= 0.0)
        o << ", took " << std::fixed << std::setprecision (0) << r.probe.durationMs << " ms (measured)";
    o << "\n";
    if (! r.probe.ok)
        o << "  probe unavailable: " << r.probe.error << "\n";
    for (const auto& d : r.probe.devices)
        deviceText (o, d);

    o << "\nNOTES\n"
      << "  - Driver-reported latencies are what Windows/the driver claims. They are not measured by this app.\n"
      << "  - Virtual devices (SteelSeries Sonar, VB-Cable, Voicemeeter) add their own buffering, which the\n"
         "    driver does NOT report." << (anyVirtual (r) ? " One of your selected devices looks virtual." : "") << "\n"
      << "  - Low Latency Mode (IAudioClient3) only opens at each device's own Windows rate; JUCE runs mic and\n"
         "    output at one rate, so both devices must share it.\n"
      << "  - Mic and output on different devices run on different clocks; drivers may add drift buffering.\n";
    return o.str();
}

juce::var latencyReportJson (const LatencyReportData& r)
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", 1);
    root->setProperty ("context", juce::String (r.context));
    root->setProperty ("appVersion", juce::String (r.appVersion));

    auto* pref = new juce::DynamicObject();
    pref->setProperty ("mode", juce::String (r.preferredMode.empty() ? "auto" : r.preferredMode));
    pref->setProperty ("sampleRate", r.preferredRate);
    pref->setProperty ("maxAutoRate", r.maxAutoRate);
    pref->setProperty ("bufferSize", r.preferredBuffer);
    pref->setProperty ("input", juce::String (r.input));
    pref->setProperty ("output", juce::String (r.output));
    root->setProperty ("preference", juce::var (pref));

    auto* dec = new juce::DynamicObject();
    dec->setProperty ("rate", r.plan.rate.rate);
    dec->setProperty ("automatic", r.plan.rate.automatic);
    dec->setProperty ("probeUsable", r.plan.rate.probeUsable);
    dec->setProperty ("nativeMatch", r.plan.rate.nativeMatch);
    dec->setProperty ("tryLowLatency", r.plan.rate.tryLowLatency);
    dec->setProperty ("inputNativeRate", r.plan.rate.inputNative);
    dec->setProperty ("outputNativeRate", r.plan.rate.outputNative);
    dec->setProperty ("oddDevice", juce::String (r.plan.rate.oddDevice));
    dec->setProperty ("explanation", juce::String (r.plan.rate.explanation));
    dec->setProperty ("fix", juce::String (r.plan.rate.fix));
    root->setProperty ("rateDecision", juce::var (dec));

    juce::Array<juce::var> attempts;
    for (const auto& a : r.plan.attempts)
    {
        auto* x = new juce::DynamicObject();
        x->setProperty ("type", juce::String (a.type));
        x->setProperty ("input", juce::String (a.input));
        x->setProperty ("output", juce::String (a.output));
        x->setProperty ("rate", a.rate);
        x->setProperty ("why", juce::String (a.why));
        attempts.add (juce::var (x));
    }
    root->setProperty ("plan", attempts);
    juce::Array<juce::var> notes;
    for (const auto& n : r.plan.notes)
        notes.add (juce::String (n));
    root->setProperty ("planNotes", notes);

    auto* act = new juce::DynamicObject();
    act->setProperty ("streamOpen", r.streamOpen);
    act->setProperty ("mode", juce::String (r.actualMode));
    act->setProperty ("input", juce::String (r.actualInput));
    act->setProperty ("output", juce::String (r.actualOutput));
    act->setProperty ("requestedRate", r.requestedRate);
    act->setProperty ("actualRate", r.actualRate);
    act->setProperty ("requestedBuffer", r.requestedBuffer);
    act->setProperty ("actualBuffer", r.actualBuffer);
    act->setProperty ("driverInputLatencySamples", r.driverInputLatency);
    act->setProperty ("driverOutputLatencySamples", r.driverOutputLatency);
    act->setProperty ("appLatencySamples", r.appLatency);
    act->setProperty ("fallback", r.fallback);
    act->setProperty ("summary", juce::String (r.outcomeSummary));
    juce::Array<juce::var> failures;
    for (const auto& f : r.failures)
        failures.add (juce::String (f));
    act->setProperty ("failures", failures);
    root->setProperty ("actual", juce::var (act));

    auto* probe = new juce::DynamicObject();
    probe->setProperty ("ok", r.probe.ok);
    probe->setProperty ("error", juce::String (r.probe.error));
    probe->setProperty ("platform", juce::String (r.probe.platform));
    probe->setProperty ("durationMs", r.probe.durationMs);
    juce::Array<juce::var> devices;
    for (const auto& d : r.probe.devices)
        devices.add (deviceJson (d));
    probe->setProperty ("devices", devices);
    root->setProperty ("probe", juce::var (probe));
    auto* mon = new juce::DynamicObject();
    mon->setProperty ("enabled", r.monitor.enabled);
    mon->setProperty ("device", juce::String (r.monitor.device));
    mon->setProperty ("state", juce::String (r.monitor.state));
    mon->setProperty ("running", r.monitor.running);
    mon->setProperty ("rate", r.monitor.rate);
    mon->setProperty ("buffer", r.monitor.buffer);
    mon->setProperty ("outputLatencyMs", r.monitor.outputLatencyMs);
    mon->setProperty ("bridgeMs", r.monitor.bridgeMs);
    mon->setProperty ("totalMs", r.monitor.totalMs);
    mon->setProperty ("correctionPpm", r.monitor.correctionPpm);
    mon->setProperty ("resampling", r.monitor.resampling);
    mon->setProperty ("underruns", r.monitor.underruns);
    mon->setProperty ("resyncs", r.monitor.resyncs);
    root->setProperty ("monitor", juce::var (mon));
    root->setProperty ("virtualDeviceNote",
                       "Virtual devices (Sonar, VB-Cable) add latency the driver doesn't report.");
    return juce::var (root);
}

} // namespace vc
