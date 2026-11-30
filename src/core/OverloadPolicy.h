#pragma once

#include <algorithm>
#include <cmath>

namespace vc {

/**
    CPU overload policy (pure, message thread, fed ~10-30 times a second with
    the audio callback's CPU load from JUCE and the dropout counter).

    The policy NEVER bypasses or simplifies effects by itself: dropping a pitch
    shifter under load would send the user's real voice. It only classifies the
    situation so the UI can explain it and offer a larger buffer (the
    auto-buffer tuner already steps up on dropouts when it's enabled).

      ok          average load below `highLoad`
      high        average >= highLoad (80 %): shown in the status bar
      overloaded  average >= overloadLoad (95 %) for overloadSeconds, or
                  3+ new dropouts within 5 s while the average is >= 70 %
      recovery    back to ok/high after the average stays below
                  recoverLoad (75 %) for recoverSeconds (hysteresis)

    The average is an exponential moving average with a 1 s time constant.
*/
class OverloadPolicy
{
public:
    enum class State { ok, high, overloaded };

    static constexpr double highLoad = 0.80, overloadLoad = 0.95, recoverLoad = 0.75, dropoutLoad = 0.70;
    static constexpr double overloadSeconds = 1.5, recoverSeconds = 3.0, dropoutWindow = 5.0, tau = 1.0;
    static constexpr int dropoutsToOverload = 3;

    State update (double now, double cpuLoad, int xruns)
    {
        if (! std::isfinite (cpuLoad) || cpuLoad < 0.0)
            cpuLoad = 0.0;
        if (lastTime < 0.0)
        {
            average = cpuLoad;
            windowStart = now;
            windowXruns = xruns;
        }
        else
        {
            const double dt = std::clamp (now - lastTime, 0.0, 5.0);
            average += (1.0 - std::exp (-dt / tau)) * (cpuLoad - average);
        }
        lastTime = now;

        if (now - windowStart > dropoutWindow)
        {
            windowStart = now;
            windowXruns = xruns;
        }
        const int recentDropouts = xruns - windowXruns;

        if (average >= overloadLoad)
        {
            if (aboveSince < 0.0)
                aboveSince = now;
        }
        else
        {
            aboveSince = -1.0;
        }

        if (state != State::overloaded)
        {
            const bool sustained = aboveSince >= 0.0 && now - aboveSince >= overloadSeconds;
            const bool dropping = recentDropouts >= dropoutsToOverload && average >= dropoutLoad;
            if (sustained || dropping)
            {
                state = State::overloaded;
                belowSince = -1.0;
                ++overloadEvents;
            }
            else
            {
                state = average >= highLoad ? State::high : State::ok;
            }
        }
        else
        {
            if (average < recoverLoad)
            {
                if (belowSince < 0.0)
                    belowSince = now;
                if (now - belowSince >= recoverSeconds)
                {
                    state = average >= highLoad ? State::high : State::ok;
                    windowStart = now;
                    windowXruns = xruns;
                }
            }
            else
            {
                belowSince = -1.0;
            }
        }
        return state;
    }

    State getState() const noexcept { return state; }
    double getAverage() const noexcept { return average; }
    int getOverloadEvents() const noexcept { return overloadEvents; }

private:
    State state = State::ok;
    double average = 0.0, lastTime = -1.0;
    double aboveSince = -1.0, belowSince = -1.0;
    double windowStart = 0.0;
    int windowXruns = 0, overloadEvents = 0;
};

} // namespace vc
