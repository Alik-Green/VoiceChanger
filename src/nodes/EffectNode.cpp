#include "EffectNode.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vc {

bool EffectNode::canSkip() const noexcept
{
    // REAL-TIME SAFE
    return isBypassActive() && fullyOff.load (std::memory_order_relaxed)
           && ! tailRinging.load (std::memory_order_relaxed);
}

void EffectNode::prepare (double sr, int maxBlockSize)
{
    sampleRate = sr;
    maxBlock = maxBlockSize;
    for (auto& s : scratch)
        s.assign ((size_t) maxBlockSize, 0.0f);
    gainBuffer.assign ((size_t) maxBlockSize, 0.0f);
    mixStep = (float) (1.0 / std::max (1.0, sr * fadeMs / 1000.0));
    prepareEffect (sr, maxBlockSize);
    reset();
}

void EffectNode::reset() noexcept
{
    clearState();
    mix = 0.0f;   // a new or reset effect fades in (after its pre-roll)
    preRoll = 0;
    restartPending = true;
    silentRun = 1 << 30;
    fullyOff.store (true, std::memory_order_relaxed);
    tailRinging.store (false, std::memory_order_relaxed);
}

float EffectNode::nextGain() noexcept
{
    const bool on = ! isBypassActive();
    if (on)
    {
        if (preRoll > 0)
        {
            --preRoll;
            return mix;
        }
        mix = std::min (1.0f, mix + mixStep);
    }
    else
    {
        mix = std::max (0.0f, mix - mixStep);
    }
    return mix;
}

void EffectNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL: no allocation, no locks.
    auto& out = outputs[0];
    out.copyFrom (inputs[0], n);   // no-op when in place
    out.silent = false;
    const int nc = std::min (out.numChannels, kGraphChannels);
    float* const* ch = out.channels;
    const bool on = ! isBypassActive();

    if (restartPending && on)
    {
        // Coming back from fully off: start clean, pre-roll, then fade in.
        if (! hasTail())
            clearState();
        preRoll = getLatencySamples();
        restartPending = false;
    }

    bool finite = true;
    if (hasTail())
    {
        // Send = input faded by the on/off ramp; out = dry * level + wet.
        float* s[kGraphChannels] = { scratch[0].data(), scratch[1].data() };
        float* gains = gainBuffer.data();
        for (int i = 0; i < n; ++i)
        {
            gains[i] = nextGain();
            for (int c = 0; c < nc; ++c)
                s[c][i] = ch[c][i] * gains[i];
        }
        const float dryOn = dryLevel();
        processEffect (s, nc, n);
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float dry = 1.0f + (dryOn - 1.0f) * gains[i];
            for (int c = 0; c < nc; ++c)
            {
                const float w = s[c][i];
                peak = std::max (peak, std::abs (w));
                ch[c][i] = ch[c][i] * dry + w;
            }
        }
        // A delay line can hold energy while the output is silent (the gap
        // before the next echo), so "ringing" = audible output OR still
        // within tailHoldSamples() of the last audible / fed sample.
        if (peak > 1.0e-5f || gains[n - 1] > 0.0f || gains[0] > 0.0f)
            silentRun = 0;
        else
            silentRun = std::min (silentRun + n, 1 << 30);
        tailRinging.store (! on && silentRun <= tailHoldSamples(), std::memory_order_relaxed);
    }
    else if (mix == 1.0f && on && preRoll == 0)
    {
        processEffect (ch, nc, n);   // steady: fully wet, no dry copy
    }
    else
    {
        // Crossfade dry <-> wet.
        for (int c = 0; c < nc; ++c)
            std::memcpy (scratch[(size_t) c].data(), ch[c], sizeof (float) * (size_t) n);
        processEffect (ch, nc, n);
        for (int i = 0; i < n; ++i)
        {
            const float g = nextGain();
            for (int c = 0; c < nc; ++c)
            {
                const float d = scratch[(size_t) c][(size_t) i];
                ch[c][i] = d + g * (ch[c][i] - d);
            }
        }
        tailRinging.store (false, std::memory_order_relaxed);
    }

    // Safety net: never pass NaN / inf on (cheap: one pass, no branches taken normally).
    for (int c = 0; c < nc; ++c)
        for (int i = 0; i < n; ++i)
            finite = finite && std::isfinite (ch[c][i]);
    if (! finite)
    {
        for (int c = 0; c < nc; ++c)
            for (int i = 0; i < n; ++i)
                if (! std::isfinite (ch[c][i]))
                    ch[c][i] = 0.0f;
        clearState();   // never pass NaN / inf on; start the effect clean
        tailRinging.store (false, std::memory_order_relaxed);
    }
    fullyOff.store (mix == 0.0f, std::memory_order_relaxed);
    if (mix == 0.0f && ! on)
        restartPending = true;
}

} // namespace vc
