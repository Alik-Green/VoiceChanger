#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace vc {

/** Pure decisions for the optional monitor output (unit-tested, no devices). */
struct MonitorPolicy
{
    /** Above this the UI warns that hearing yourself this late is distracting. */
    static constexpr double warnLatencyMs = 30.0;

    enum class Eligibility { ok, notChosen, sameAsMain, missing };

    /** Monitor device type: shared modes only (never exclusive: it would lock
        the user's headphones away from Discord/games). Low Latency Mode first. */
    static std::string chooseType (const std::vector<std::string>& available)
    {
        for (const char* t : { "Windows Audio (Low Latency Mode)", "Windows Audio" })
            if (std::find (available.begin(), available.end(), t) != available.end())
                return t;
        for (const auto& t : available)
            if (t.find ("Exclusive") == std::string::npos && t != "ASIO")
                return t;
        return {};
    }

    /** The main output already carries the voice: monitoring it again on the
        same endpoint would double it (and the device is busy in exclusive mode). */
    static Eligibility check (const std::string& monitor, const std::string& mainOutput,
                              const std::vector<std::string>& outputs)
    {
        if (monitor.empty())
            return Eligibility::notChosen;
        if (monitor == mainOutput)
            return Eligibility::sameAsMain;
        if (std::find (outputs.begin(), outputs.end(), monitor) == outputs.end())
            return Eligibility::missing;
        return Eligibility::ok;
    }

    /** Seconds to wait before retrying after the n-th consecutive failure (n >= 1). */
    static double retryDelaySeconds (int failures)
    {
        return std::min (10.0, 2.0 * (double) (1 << std::min (std::max (failures, 1) - 1, 3)));
    }

    /** Monitor rate: the main rate when the device supports it (no
        resampling), else the device's own rate closest above, else highest. */
    static double chooseRate (double mainRate, const std::vector<double>& supported, double deviceCurrent)
    {
        if (std::find (supported.begin(), supported.end(), mainRate) != supported.end())
            return mainRate;
        if (deviceCurrent > 0.0)
            return deviceCurrent;
        double best = 0.0;
        for (double r : supported)
            if (r >= mainRate && (best == 0.0 || r < best))
                best = r;
        if (best == 0.0)
            for (double r : supported)
                best = std::max (best, r);
        return best;
    }

    /** Mic-to-ears latency of the monitor: the voice path up to the main
        output (input + app), then the bridge fill, the monitor buffer and the
        monitor device's reported output latency. */
    struct Latency
    {
        double totalMs = 0.0;
        bool warn = false;
    };
    static Latency total (double mainInputMs, double appMs, double bridgeMs, double monitorBufferMs, double monitorOutputMs)
    {
        Latency l;
        l.totalMs = mainInputMs + appMs + bridgeMs + monitorBufferMs + monitorOutputMs;
        l.warn = l.totalMs > warnLatencyMs;
        return l;
    }
};

} // namespace vc
