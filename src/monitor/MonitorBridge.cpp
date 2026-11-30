#include "MonitorBridge.h"

#include <algorithm>
#include <cmath>

namespace vc {

namespace {
constexpr double kEmaSeconds = 0.25;   // fill smoothing (block-size sawtooth averages out)
constexpr double kKp = 0.6;            // 1/s: a 1 ms fill error -> 600 ppm
constexpr double kKi = 0.08;           // 1/s^2: cancels steady drift
constexpr double kFadeSeconds = 0.005;

inline float hermite (float xm1, float x0, float x1, float x2, float t) noexcept
{
    // Catmull-Rom cubic.
    return x0 + 0.5f * t * (x1 - xm1 + t * (2.0f * xm1 - 5.0f * x0 + 4.0f * x1 - x2 + t * (3.0f * (x0 - x1) + x2 - xm1)));
}
} // namespace

MonitorBridge::MonitorBridge() : ring ((size_t) kCapacityFrames * 2, 0.0f) {}

void MonitorBridge::setProducerFormat (double sampleRate, int blockSize) noexcept
{
    producerRate.store (sampleRate, std::memory_order_relaxed);
    producerBlock.store (std::max (1, blockSize), std::memory_order_relaxed);
    producerGeneration.fetch_add (1, std::memory_order_release);
}

void MonitorBridge::push (const float* const* channels, int numChannels, int numSamples) noexcept
{
    if (! consumerActive.load (std::memory_order_acquire) || numSamples <= 0)
        return;
    const auto w = writeIndex.load (std::memory_order_relaxed);
    const auto r = readIndex.load (std::memory_order_acquire);
    const auto space = (std::uint64_t) kCapacityFrames - (w - r);
    const int n = (int) std::min<std::uint64_t> ((std::uint64_t) numSamples, space);
    if (n < numSamples)
        overruns.fetch_add (1, std::memory_order_relaxed);

    const float* left = (channels != nullptr && numChannels > 0) ? channels[0] : nullptr;
    const float* right = (channels != nullptr && numChannels > 1) ? channels[1] : left;
    for (int i = 0; i < n; ++i)
    {
        const auto idx = (size_t) (((w + (std::uint64_t) i) & mask) * 2);
        ring[idx] = left != nullptr ? left[i] : 0.0f;
        ring[idx + 1] = right != nullptr ? right[i] : 0.0f;
    }
    writeIndex.store (w + (std::uint64_t) n, std::memory_order_release);
}

void MonitorBridge::prepareConsumer (double sampleRate, int blockSize) noexcept
{
    consumerRate = sampleRate;
    consumerBlock = std::max (1, blockSize);
    statConsumerRate.store (sampleRate, std::memory_order_relaxed);
    extraTarget = 0.0;
    needsReset = true;
    consumerActive.store (true, std::memory_order_release);
}

void MonitorBridge::stopConsumer() noexcept
{
    consumerActive.store (false, std::memory_order_release);
    statRunning.store (false, std::memory_order_relaxed);
    statConsumerRate.store (0.0, std::memory_order_relaxed);
}

void MonitorBridge::setGainDb (float db) noexcept
{
    gainTarget.store (db <= -60.0f ? 0.0f : std::pow (10.0f, db / 20.0f), std::memory_order_relaxed);
}

void MonitorBridge::computeTarget() noexcept
{
    const double src = producerRate.load (std::memory_order_relaxed);
    const double step = consumerRate > 0.0 ? src / consumerRate : 1.0;
    // Enough for one producer block arriving late, one consumer block's worth
    // of source frames, the interpolator's 4-frame window and 1 ms of jitter.
    const double base = producerBlock.load (std::memory_order_relaxed) + consumerBlock * step + 4.0 + src * 0.001;
    targetFrames = std::min (base + extraTarget, src * kMaxTargetSeconds);
    statTarget.store (src > 0.0 ? targetFrames / src : 0.0, std::memory_order_relaxed);
}

void MonitorBridge::resetConsumer (std::uint64_t w) noexcept
{
    // The consumer owns readIndex: jump to "now" and wait for the target fill.
    readIndex.store (w, std::memory_order_release);
    frac = 0.0;
    integral = 0.0;
    correction = 0.0;
    correctionAverage = 0.0;
    primed = false;
    fade = 0.0f;
    computeTarget();
    fillEma = targetFrames;
    statRunning.store (false, std::memory_order_relaxed);
}

double MonitorBridge::getTargetLatencySeconds() const noexcept
{
    return statTarget.load (std::memory_order_relaxed);
}

void MonitorBridge::pull (float* const* out, int numChannels, int numSamples) noexcept
{
    if (out == nullptr || numChannels <= 0 || numSamples <= 0)
        return;
    const auto silence = [&] (int from)
    {
        for (int ch = 0; ch < numChannels; ++ch)
            if (out[ch] != nullptr)
                std::fill (out[ch] + from, out[ch] + numSamples, 0.0f);
    };

    const double src = producerRate.load (std::memory_order_relaxed);
    if (! consumerActive.load (std::memory_order_relaxed) || src <= 0.0 || consumerRate <= 0.0
        || src / consumerRate > kMaxStep)
    {
        silence (0);
        return;
    }

    const auto gen = producerGeneration.load (std::memory_order_acquire);
    auto w = writeIndex.load (std::memory_order_acquire);
    if (needsReset || gen != seenGeneration)
    {
        seenGeneration = gen;
        needsReset = false;
        resetConsumer (w);
    }

    auto r = readIndex.load (std::memory_order_relaxed);
    double avail = (double) (w - r);
    const double nominal = src / consumerRate;

    if (! primed)
    {
        if (avail < targetFrames)
        {
            silence (0);
            return;
        }
        // Start exactly at the target fill.
        r = w - (std::uint64_t) targetFrames;
        avail = (double) (w - r);
        fillEma = avail;
        primed = true;
        fade = 0.0f;
        statRunning.store (true, std::memory_order_relaxed);
    }

    // Far too full (the monitor stalled, or a long main block burst): skip
    // ahead to the target instead of correcting slowly over many seconds.
    if (avail > targetFrames * 3.0 + src * 0.02)
    {
        r = w - (std::uint64_t) targetFrames;
        avail = (double) (w - r);
        fillEma = avail;
        integral = 0.0;
        fade = 0.0f;
        resyncs.fetch_add (1, std::memory_order_relaxed);
    }

    // PI drift controller on the smoothed fill.
    const double dt = numSamples / consumerRate;
    const double a = 1.0 - std::exp (-dt / kEmaSeconds);
    fillEma += a * (avail - fillEma);
    const double errorSeconds = (fillEma - targetFrames) / src;
    integral = std::clamp (integral + errorSeconds * dt, -kMaxCorrection / kKi, kMaxCorrection / kKi);
    correction = std::clamp (kKp * errorSeconds + kKi * integral, -kMaxCorrection, kMaxCorrection);
    const double step = nominal * (1.0 + correction);

    // Frames needed: positions frac + j*step for j < n use frames up to
    // floor(frac + (n-1)*step) + 3 (relative to r = the "x[-1]" frame).
    const double lastPos = frac + (numSamples - 1) * step;
    const auto needed = (std::uint64_t) std::floor (lastPos) + 4;
    if ((std::uint64_t) avail < needed)
    {
        // Underrun: short fade from the last output to silence, re-prime with
        // a bigger target (reported as extra latency).
        underruns.fetch_add (1, std::memory_order_relaxed);
        const int rampLen = std::min (numSamples, 64);
        for (int ch = 0; ch < numChannels; ++ch)
            if (auto* o = out[ch])
            {
                const float last = lastOut[ch & 1];
                for (int i = 0; i < rampLen; ++i)
                    o[i] = last * (1.0f - (float) (i + 1) / (float) rampLen);
            }
        silence (rampLen);
        lastOut[0] = lastOut[1] = 0.0f;
        extraTarget = std::min (extraTarget + std::max (producerBlock.load (std::memory_order_relaxed) * 0.5, src * 0.002),
                                src * kMaxTargetSeconds);
        resetConsumer (w);
        statFill.store (avail / src, std::memory_order_relaxed);
        return;
    }

    const float gTarget = gainTarget.load (std::memory_order_relaxed);
    const float gStep = (gTarget - gain) / (float) numSamples;
    const float fadeStep = (float) (1.0 / (kFadeSeconds * consumerRate));
    float* const l = out[0];
    float* const rr = numChannels > 1 ? out[1] : nullptr;
    double pos = frac;
    for (int j = 0; j < numSamples; ++j)
    {
        const auto k = (std::uint64_t) pos;   // pos >= 0
        const float t = (float) (pos - (double) k);
        const auto base = r + k;
        gain += gStep;
        fade = std::min (1.0f, fade + fadeStep);
        const float g = gain * fade;
        const float yl = hermite (frameAt (base, 0), frameAt (base + 1, 0), frameAt (base + 2, 0), frameAt (base + 3, 0), t) * g;
        const float yr = hermite (frameAt (base, 1), frameAt (base + 1, 1), frameAt (base + 2, 1), frameAt (base + 3, 1), t) * g;
        if (l != nullptr) l[j] = yl;
        if (rr != nullptr) rr[j] = yr;
        lastOut[0] = yl;
        lastOut[1] = yr;
        pos += step;
    }
    gain = gTarget;
    for (int ch = 2; ch < numChannels; ++ch)
        if (out[ch] != nullptr && out[ch & 1] != nullptr)
            std::copy (out[ch & 1], out[ch & 1] + numSamples, out[ch]);

    const auto advance = (std::uint64_t) std::floor (pos);
    frac = pos - (double) advance;
    readIndex.store (r + advance, std::memory_order_release);

    statFill.store (fillEma / src, std::memory_order_relaxed);
    correctionAverage += (1.0 - std::exp (-dt / 2.0)) * (correction - correctionAverage);
    statCorrection.store (correctionAverage * 1e6, std::memory_order_relaxed);
}

MonitorBridgeStats MonitorBridge::getStats() const noexcept
{
    MonitorBridgeStats s;
    s.consumerActive = consumerActive.load (std::memory_order_relaxed);
    s.running = s.consumerActive && statRunning.load (std::memory_order_relaxed);
    s.sourceRate = producerRate.load (std::memory_order_relaxed);
    s.monitorRate = statConsumerRate.load (std::memory_order_relaxed);
    s.fillMs = statFill.load (std::memory_order_relaxed) * 1000.0;
    s.targetMs = statTarget.load (std::memory_order_relaxed) * 1000.0;
    s.correctionPpm = statCorrection.load (std::memory_order_relaxed);
    s.underruns = underruns.load (std::memory_order_relaxed);
    s.overruns = overruns.load (std::memory_order_relaxed);
    s.resyncs = resyncs.load (std::memory_order_relaxed);
    return s;
}

} // namespace vc
