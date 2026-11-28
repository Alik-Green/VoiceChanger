#pragma once

#include <vector>

namespace vc {

/**
    Finds the smallest buffer size that runs without xruns on this machine.

    Pure logic, no device access, so it is unit-tested in vc_core.

    Usage (message thread, e.g. from a 30 fps timer):
      1. start(availableSizes, currentSize, now, xruns) after the device opens.
      2. update(now, xruns) each tick. If it returns StepUp, reopen the device
         with getRecommendedSize(), then call start() again.
      3. Settled means the current size ran a full observation window without
         new xruns; persist it.

    Caveat: JUCE's WASAPI backend only counts input-side discontinuities as
    xruns (and reports -1 when there is no input). Output underruns that the
    driver does not flag cannot be seen here.
*/
class BufferSizeTuner
{
public:
    enum class Action { None, StepUp, Settled, GaveUp };

    static constexpr int minimumBufferSize = 32;

    explicit BufferSizeTuner (double observationSeconds = 4.0) : windowSeconds (observationSeconds) {}

    /** Smallest available size >= minimumBufferSize, or 0 if the list is empty. */
    static int smallestUsable (const std::vector<int>& sizes) noexcept
    {
        int best = 0;
        for (int s : sizes)
            if (s >= minimumBufferSize && (best == 0 || s < best))
                best = s;
        return best;
    }

    void start (std::vector<int> availableSizes, int currentSize, double nowSeconds, int xrunCount)
    {
        sizes = std::move (availableSizes);
        current = currentSize;
        windowStart = nowSeconds;
        baselineXruns = xrunCount;
        active = true;
        settled = false;
    }

    void stop() noexcept { active = false; }
    bool isActive() const noexcept { return active; }
    bool isSettled() const noexcept { return settled; }
    int getCurrentSize() const noexcept { return current; }
    int getRecommendedSize() const noexcept { return recommended; }

    Action update (double nowSeconds, int xrunCount)
    {
        if (! active)
            return Action::None;

        if (xrunCount < 0)
        {
            // Device can't report xruns: accept the current size.
            active = false;
            settled = true;
            return Action::Settled;
        }

        if (xrunCount > baselineXruns)
        {
            const int next = nextLargerThan (current);
            active = false;

            if (next == 0)
                return Action::GaveUp;

            recommended = next;
            return Action::StepUp;
        }

        if (nowSeconds - windowStart >= windowSeconds)
        {
            active = false;
            settled = true;
            return Action::Settled;
        }

        return Action::None;
    }

private:
    int nextLargerThan (int size) const noexcept
    {
        int best = 0;
        for (int s : sizes)
            if (s > size && (best == 0 || s < best))
                best = s;
        return best;
    }

    double windowSeconds;
    std::vector<int> sizes;
    int current = 0;
    int recommended = 0;
    double windowStart = 0.0;
    int baselineXruns = 0;
    bool active = false;
    bool settled = false;
};

} // namespace vc
