#include "DeviceOpenPlanner.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace vc {

std::string formatRate (double hz)
{
    if (hz <= 0.0)
        return "unknown";
    std::ostringstream s;
    if (std::fmod (hz, 1000.0) == 0.0)
        s << (int) (hz / 1000.0) << " kHz";
    else
        s << hz / 1000.0 << " kHz";
    return s.str();
}

namespace {

const char* windowsFormatPath (bool isInput)
{
    return isInput ? "Windows Settings > System > Sound > Input > (device) > Format, or Control Panel > Sound > "
                     "Recording > (device) > Properties > Advanced > Default Format"
                   : "Windows Settings > System > Sound > Output > (device) > Format, or Control Panel > Sound > "
                     "Playback > (device) > Properties > Advanced > Default Format";
}

Tri supports (const ProbedDevice* d, double rate)
{
    if (d == nullptr || d->exclusive.supportedRates.empty())
        return Tri::unknown;
    const auto& r = d->exclusive.supportedRates;
    return std::find (r.begin(), r.end(), rate) != r.end() ? Tri::yes : Tri::no;
}

struct Side
{
    bool needed = false;
    const ProbedDevice* dev = nullptr;
    double native = 0.0;
    std::string label;   // "microphone \"X\"" / "output \"Y\""
    bool isInput = false;
};

std::string fixFor (const std::vector<const Side*>& odd, double rate, double cap, bool aboveCap)
{
    std::ostringstream f;
    for (size_t i = 0; i < odd.size(); ++i)
    {
        f << (i > 0 ? " Also set the " : "Set the ") << odd[i]->label << " to " << formatRate (rate) << " ("
          << windowsFormatPath (odd[i]->isInput) << ").";
        if (supports (odd[i]->dev, rate) == Tri::no)
            f << " Note: its driver doesn't list " << formatRate (rate) << " as supported.";
    }
    if (aboveCap)
        f << " Or raise \"Max auto rate\" above " << formatRate (cap) << ".";
    f << " Then Low Latency Mode can open.";
    return f.str();
}

} // namespace

RateDecision decideRate (const DevicePreference& pref, const ProbeReport& probe)
{
    RateDecision d;
    d.automatic = pref.isAutoRate();

    Side in, out;
    in.needed = ! pref.input.empty();
    in.isInput = true;
    in.label = "microphone \"" + pref.input + "\"";
    out.needed = ! pref.output.empty();
    out.label = "output \"" + pref.output + "\"";
    if (probe.ok)
    {
        in.dev = probe.find (pref.input, true);
        out.dev = probe.find (pref.output, false);
    }
    in.native = in.dev != nullptr && in.dev->mix.valid ? in.dev->mix.sampleRate : 0.0;
    out.native = out.dev != nullptr && out.dev->mix.valid ? out.dev->mix.sampleRate : 0.0;
    d.inputNative = in.native;
    d.outputNative = out.native;
    d.probeUsable = (in.needed || out.needed) && (! in.needed || in.native > 0.0) && (! out.needed || out.native > 0.0);

    std::vector<const Side*> sides;
    for (const Side* s : { &in, &out })
        if (s->needed)
            sides.push_back (s);

    auto unreadable = [&]
    {
        std::string why = ! probe.ok ? probe.error : std::string();
        std::ostringstream s;
        for (const Side* side : sides)
            if (side->native <= 0.0)
            {
                s << (s.tellp() > 0 ? ", " : "") << side->label;
                if (why.empty())
                    why = side->dev == nullptr ? "not found in the Windows device list"
                                               : (side->dev->mix.error.empty() ? "format unreadable" : side->dev->mix.error);
            }
        return s.str() + (why.empty() ? std::string() : " (" + why + ")");
    };

    // ---- Explicit rate ------------------------------------------------------
    if (! d.automatic)
    {
        d.rate = pref.sampleRate;
        if (! d.probeUsable)
        {
            d.tryLowLatency = true;
            d.explanation = "You chose " + formatRate (d.rate) + ". The Windows format of " + unreadable()
                            + " couldn't be read, so Low Latency Mode is tried and may fall back.";
            return d;
        }
        std::vector<const Side*> odd;
        for (const Side* s : sides)
            if (s->native != d.rate)
                odd.push_back (s);
        d.nativeMatch = odd.empty();
        d.tryLowLatency = d.nativeMatch;
        if (d.nativeMatch)
        {
            d.explanation = "You chose " + formatRate (d.rate) + ", which is the Windows rate of "
                            + (sides.size() > 1 ? std::string ("both devices") : sides[0]->label) + ".";
            return d;
        }
        std::ostringstream e;
        e << "You chose " << formatRate (d.rate) << ", but ";
        for (size_t i = 0; i < odd.size(); ++i)
            e << (i > 0 ? " and the " : "the ") << odd[i]->label << " runs at " << formatRate (odd[i]->native);
        e << " in Windows. Low Latency Mode only opens at a device's own Windows rate, so Windows Audio is used and "
             "Windows converts the rate.";
        d.explanation = e.str();
        d.oddDevice = odd[0]->label;
        d.fix = fixFor (odd, d.rate, pref.maxAutoRate, false) + " Or set the sample rate to Auto.";
        return d;
    }

    // ---- Auto -----------------------------------------------------------------
    const double cap = pref.maxAutoRate > 0.0 ? pref.maxAutoRate : 96000.0;
    if (! d.probeUsable)
    {
        d.rate = 48000.0;
        d.tryLowLatency = true;
        d.explanation = sides.empty() ? std::string ("No devices selected; Auto uses 48 kHz.")
                                      : "Couldn't read the Windows format of " + unreadable()
                                            + ", so Auto uses 48 kHz and tries Low Latency Mode.";
        return d;
    }

    const bool allEqual = std::all_of (sides.begin(), sides.end(), [&] (const Side* s) { return s->native == sides[0]->native; });
    const std::string both = sides.size() > 1 ? "Both devices run" : "The " + sides[0]->label + " runs";

    if (allEqual && sides[0]->native <= cap)
    {
        d.rate = sides[0]->native;
        d.nativeMatch = true;
        d.tryLowLatency = true;
        d.explanation = both + " at " + formatRate (d.rate) + " in Windows, so Auto uses " + formatRate (d.rate)
                        + " (Low Latency Mode can open, no rate conversion).";
        return d;
    }

    if (allEqual)   // the same rate, but above the cap
    {
        d.rate = cap;
        d.tryLowLatency = false;
        d.oddDevice = sides.size() > 1 ? "both devices" : sides[0]->label;
        d.explanation = both + " at " + formatRate (sides[0]->native) + " in Windows, above your Max auto rate ("
                        + formatRate (cap) + "). Auto uses " + formatRate (cap)
                        + "; Windows converts the rate, so Low Latency Mode can't be used.";
        d.fix = fixFor (sides, cap, cap, true);
        return d;
    }

    // Rates differ: run at one side's native rate (output first: the output
    // endpoint's period usually dominates), preferring a rate the other side's
    // driver lists as supported so the suggested fix is achievable.
    std::vector<const Side*> order;
    if (out.needed) order.push_back (&out);
    if (in.needed) order.push_back (&in);
    const Side* chosen = nullptr;
    for (int pass = 0; pass < 2 && chosen == nullptr; ++pass)
        for (const Side* s : order)
        {
            if (s->native > cap)
                continue;
            const Side* other = s == &out ? &in : &out;
            if (pass == 0 && other->needed && supports (other->dev, s->native) == Tri::no)
                continue;
            chosen = s;
            break;
        }
    d.rate = chosen != nullptr ? chosen->native : cap;
    d.tryLowLatency = false;

    std::vector<const Side*> odd;
    bool aboveCap = false;
    for (const Side* s : sides)
        if (s->native != d.rate)
        {
            odd.push_back (s);
            aboveCap = aboveCap || s->native > cap;
        }
    d.oddDevice = odd.size() == 1 ? odd[0]->label : "both devices";

    std::ostringstream e;
    e << "The microphone runs at " << formatRate (in.native) << " and the output at " << formatRate (out.native)
      << " in Windows";
    if (aboveCap)
        e << " (Max auto rate is " << formatRate (cap) << ")";
    e << ". One rate is needed for both, so Auto uses " << formatRate (d.rate) << ": Windows converts the "
      << d.oddDevice << ", and Low Latency Mode can't open.";
    d.explanation = e.str();
    d.fix = fixFor (odd, d.rate, cap, aboveCap);
    return d;
}

OpenPlan planOpen (const DevicePreference& pref, const ProbeReport& probe,
                   const std::vector<std::string>& availableTypes, const std::string& defaultOutput)
{
    OpenPlan plan;
    plan.rate = decideRate (pref, probe);

    auto has = [&] (const std::string& t) { return std::find (availableTypes.begin(), availableTypes.end(), t) != availableTypes.end(); };

    std::vector<std::string> modes;
    if (pref.isAutoMode() || ! has (pref.mode))
    {
        // Auto = lowest-latency shared mode first. Exclusive locks the device
        // away from Discord/Sonar/games, so it is never picked automatically.
        for (const auto& t : DeviceModePolicy::candidates (availableTypes))
            if (t != DeviceModePolicy::exclusive)
                modes.push_back (t);
        if (! pref.isAutoMode())
            plan.notes.push_back ("The saved mode \"" + pref.mode + "\" isn't available in this build; using Auto.");
    }
    else
    {
        modes.push_back (pref.mode);
    }
    plan.preferredType = modes.empty() ? std::string() : modes.front();

    bool skippedLowLatency = false;
    for (const auto& type : modes)
        for (const auto& a : DeviceModePolicy::openAttempts (type, pref.input, pref.output, defaultOutput, availableTypes))
        {
            if (a.type == DeviceModePolicy::lowLatency && ! plan.rate.tryLowLatency)
            {
                skippedLowLatency = true;
                continue;
            }
            const bool dup = std::any_of (plan.attempts.begin(), plan.attempts.end(), [&] (const PlannedAttempt& p)
                                          { return p.type == a.type && p.input == a.input && p.output == a.output; });
            if (dup)
                continue;
            PlannedAttempt p { a.type, a.input, a.output, plan.rate.rate, pref.bufferSize, {} };
            if (plan.attempts.empty() && a.type == plan.preferredType && a.output == pref.output)
                p.why = "preferred";
            else if (a.output != pref.output)
                p.why = "fallback: default output instead of \"" + pref.output + "\"";
            else
                p.why = "fallback: " + a.type;
            plan.attempts.push_back (std::move (p));
        }
    if (skippedLowLatency)
        plan.notes.push_back ("Low Latency Mode skipped: " + plan.rate.explanation);
    return plan;
}

OpenOutcome describeOutcome (const OpenPlan& plan, int openedIndex, const std::vector<std::string>& failures)
{
    OpenOutcome o;
    o.failures = failures;
    o.opened = openedIndex >= 0 && openedIndex < (int) plan.attempts.size();
    if (! o.opened)
    {
        std::ostringstream s;
        s << "Couldn't open the audio devices";
        for (size_t i = 0; i < failures.size(); ++i)
            s << (i == 0 ? ": " : "; ") << failures[i];
        o.summary = s.str();
        return o;
    }
    o.openedAttempt = plan.attempts[(size_t) openedIndex];
    const bool modeDiffers = o.openedAttempt.type != plan.preferredType;
    const bool outputDiffers = o.openedAttempt.why.rfind ("fallback: default output", 0) == 0;
    o.fallback = modeDiffers || outputDiffers || ! plan.rate.fix.empty();

    std::ostringstream s;
    s << o.openedAttempt.type << " at " << formatRate (o.openedAttempt.rate);
    if (! o.fallback)
    {
        s << " (as preferred)";
        o.summary = s.str();
        return o;
    }
    s << " - fallback";
    if (modeDiffers)
        s << " (preferred: " << plan.preferredType << ")";
    s << ". Why: ";
    std::vector<std::string> why;
    if (! plan.rate.tryLowLatency && plan.preferredType == DeviceModePolicy::lowLatency)
        why.push_back (plan.rate.explanation);
    for (const auto& f : failures)
        why.push_back (f);
    if (why.empty() && ! plan.rate.fix.empty())
        why.push_back (plan.rate.explanation);
    for (size_t i = 0; i < why.size(); ++i)
        s << (i > 0 ? " " : "") << why[i] << (why[i].empty() || why[i].back() == '.' ? "" : ".");
    if (! plan.rate.fix.empty())
        s << " Fix: " << plan.rate.fix;
    o.summary = s.str();
    return o;
}

} // namespace vc
