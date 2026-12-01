#include "BasicNodes.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vc {

//==============================================================================
void InputNode::process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    auto& out = outputs[0];
    bool any = false;
    for (int c = 0; c < out.numChannels; ++c)
    {
        const float* src = nullptr;
        if (device != nullptr && numDevice > 0)
            src = device[numDevice == 1 ? 0 : std::min (c, numDevice - 1)];
        if (src != nullptr)
        {
            if (src != out.channels[c])
                std::memcpy (out.channels[c], src, sizeof (float) * (size_t) n);
            any = true;
        }
        else
        {
            std::memset (out.channels[c], 0, sizeof (float) * (size_t) n);
        }
    }
    out.silent = ! any;
}

//==============================================================================
void OutputNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>&, int n) noexcept
{
    // REAL-TIME CRITICAL
    if (device == nullptr || numDevice <= 0)
        return;
    const auto& in = inputs[0];

    if (numDevice == 1)
    {
        if (float* dst = device[0])
            for (int i = 0; i < n; ++i)
                dst[i] = 0.5f * (in.channels[0][i] + in.channels[1][i]);
        return;
    }

    for (int c = 0; c < numDevice; ++c)
    {
        float* dst = device[c];
        if (dst == nullptr)
            continue;
        if (c < in.numChannels)
        {
            if (dst != in.channels[c]) // aliased: already in place
                std::memcpy (dst, in.channels[c], sizeof (float) * (size_t) n);
        }
        else
        {
            std::memset (dst, 0, sizeof (float) * (size_t) n);
        }
    }
}

//==============================================================================
MixerNode::MixerNode()
{
    addParameter (ParamDescriptor::number ("mic_db", "Mic level", -60.0f, 24.0f, 0.0f, 0.1f, "dB"));
    addParameter (ParamDescriptor::toggle ("mic_mute", "Mute mic", false));
    addParameter (ParamDescriptor::number ("sb_db", "Soundboard level", -60.0f, 24.0f, 0.0f, 0.1f, "dB"));
    addParameter (ParamDescriptor::number ("master_db", "Master level", -60.0f, 24.0f, 0.0f, 0.1f, "dB"));
}

float MixerNode::micTarget() const noexcept
{
    if (param (micMute) >= 0.5f)
        return 0.0f;
    const float db = param (micDb), master = param (masterDb);
    return (db <= -60.0f || master <= -60.0f) ? 0.0f : dsp::dbToGain (db + master);
}

float MixerNode::sbTarget() const noexcept
{
    const float db = param (sbDb), master = param (masterDb);
    return (db <= -60.0f || master <= -60.0f) ? 0.0f : dsp::dbToGain (db + master);
}

void MixerNode::prepare (double sampleRate, int)
{
    micGain.prepare (sampleRate, 10.0);
    sbGain.prepare (sampleRate, 10.0);
    reset();
}

void MixerNode::reset() noexcept
{
    micGain.reset (micTarget());
    sbGain.reset (sbTarget());
}

void MixerNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    const auto& mic = inputs[0];
    const auto& sb = inputs[1];
    auto& out = outputs[0];

    micGain.setTarget (micTarget());
    sbGain.setTarget (sbTarget());

    out.copyFrom (mic, n); // no-op when in place
    micGain.apply (out.channels, out.numChannels, n);
    bool silent = mic.silent || micGain.isZero();

    if (! sb.silent)
    {
        sbGain.addScaled (out.channels, sb.channels, out.numChannels, n);
        silent = silent && sbGain.isZero();
    }
    else
    {
        sbGain.advance (n);
    }
    out.silent = silent;
}

//==============================================================================
void AddNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    auto& out = outputs[0];
    const auto& b = inputs[1];
    out.copyFrom (inputs[0], n);
    if (b.silent)
        return;
    for (int c = 0; c < out.numChannels; ++c)
        for (int i = 0; i < n; ++i)
            out.channels[c][i] += b.channels[c][i];
    out.silent = false;
}

//==============================================================================
BlendNode::BlendNode()
{
    addParameter (ParamDescriptor::number ("mix", "Mix (A to B)", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
}

float BlendNode::target (bool b) const noexcept
{
    const float m = param (mix) * 0.01f;
    return b ? m : 1.0f - m;
}

void BlendNode::prepare (double sampleRate, int)
{
    gainA.prepare (sampleRate, 10.0);
    gainB.prepare (sampleRate, 10.0);
    reset();
}

void BlendNode::reset() noexcept
{
    gainA.reset (target (false));
    gainB.reset (target (true));
}

void BlendNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    const auto& a = inputs[0];
    const auto& b = inputs[1];
    auto& out = outputs[0];
    gainA.setTarget (target (false));
    gainB.setTarget (target (true));

    out.copyFrom (a, n);   // no-op when in place
    gainA.apply (out.channels, out.numChannels, n);
    bool silent = a.silent || gainA.isZero();
    if (! b.silent)
    {
        gainB.addScaled (out.channels, b.channels, out.numChannels, n);
        silent = silent && gainB.isZero();
    }
    else
    {
        gainB.advance (n);
    }
    out.silent = silent;
}

//==============================================================================
OffsetNode::OffsetNode()
{
    addParameter (ParamDescriptor::number ("time_ms", "Time", 0.0f, kMaxMs, 30.0f, 0.1f, "ms").withCentre (150.0f));
}

int OffsetNode::targetSamples() const noexcept
{
    return (int) std::lround (param (timeMs) * 0.001 * sr);
}

void OffsetNode::prepare (double sampleRate, int maxBlockSize)
{
    sr = sampleRate;
    int cap = 1;
    while (cap < (int) std::ceil (kMaxMs * 0.001 * sr) + maxBlockSize + 1)
        cap <<= 1;
    capacity = cap;
    line.assign ((size_t) kGraphChannels * (size_t) capacity, 0.0f);
    reset();
}

void OffsetNode::reset() noexcept
{
    writePos = 0;
    valid = 0;
    delay = prevDelay = targetSamples();
    fadePos = fadeLen;
    silentAge = 1LL << 40;
}

void OffsetNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    auto& out = outputs[0];
    out.copyFrom (inputs[0], n);   // no-op when in place
    if (capacity == 0)
        return;
    const int mask = capacity - 1;
    if (skipped.exchange (false, std::memory_order_relaxed))
    {
        valid = 0;   // resuming after a bypass: start empty (O(1), see the header)
        fadePos = fadeLen;
        delay = prevDelay = std::min (targetSamples(), capacity - n - 1);
    }
    const int want = std::min (targetSamples(), capacity - n - 1);
    if (want != delay)
    {
        prevDelay = delay;
        delay = want;
        fadePos = 0;
    }
    const bool inSilent = out.silent;
    silentAge = inSilent ? silentAge + n : 0;
    const bool fading = fadePos < fadeLen;
    for (int c = 0; c < out.numChannels && c < kGraphChannels; ++c)
    {
        float* ch = out.channels[c];
        float* buf = line.data() + (size_t) c * (size_t) capacity;
        for (int i = 0; i < n; ++i)
            buf[(writePos + i) & mask] = ch[i];
        // Sample i of this block reads the one written d samples earlier; it
        // exists only if valid + i - d >= 0 (older = before the last clear).
        auto tap = [&] (int i, int d) { return valid + i - d >= 0 ? buf[(writePos + i - d) & mask] : 0.0f; };
        for (int i = 0; i < n; ++i)
        {
            float v = tap (i, delay);
            if (fading && fadePos + i < fadeLen)
            {
                const float g = (float) (fadePos + i + 1) / (float) fadeLen;
                v = g * v + (1.0f - g) * tap (i, prevDelay);
            }
            ch[i] = v;
        }
    }
    writePos = (writePos + n) & mask;
    valid = std::min (capacity, valid + n);
    if (fading)
        fadePos = std::min (fadeLen, fadePos + n);
    out.silent = inSilent && silentAge >= (long long) std::max (delay, prevDelay) + n;
}

//==============================================================================
LimiterNode::LimiterNode()
{
    addParameter (ParamDescriptor::toggle ("enabled", "Limiter", true));
    addParameter (ParamDescriptor::number ("ceiling_db", "Ceiling", -12.0f, 0.0f, -1.0f, 0.1f, "dB"));
    addParameter (ParamDescriptor::number ("release_ms", "Release", 5.0f, 500.0f, 50.0f, 1.0f, "ms"));
}

void LimiterNode::prepare (double sampleRate, int)
{
    sr = sampleRate;
    reset();
}

float LimiterNode::getGainReductionDb() const noexcept
{
    auto* self = const_cast<LimiterNode*> (this);
    const float g = self->minGainSeen.exchange (1.0f, std::memory_order_relaxed);
    return 20.0f * std::log10 (std::max (g, 1e-6f));
}

void LimiterNode::process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept
{
    // REAL-TIME CRITICAL
    auto& out = outputs[0];
    out.copyFrom (inputs[0], n);
    if (out.silent && gain == 1.0f)
        return;

    const float ceiling = dsp::dbToGain (param (ceilingDb));
    const float releaseCoeff = 1.0f - std::exp (-1.0f / (float) (sr * param (releaseMs) * 0.001));
    float* l = out.channels[0];
    float* r = out.channels[1];
    float g = gain, minG = 1.0f;

    for (int i = 0; i < n; ++i)
    {
        const float peak = std::max (std::abs (l[i]), std::abs (r[i]));
        const float needed = peak > ceiling ? ceiling / peak : 1.0f;
        if (g < 1.0f)
        {
            g += (1.0f - g) * releaseCoeff;
            if (g > 0.99999f)
                g = 1.0f;
        }
        if (needed < g)
            g = needed; // instant attack: never exceeds the ceiling
        if (g != 1.0f)
        {
            l[i] *= g;
            r[i] *= g;
            minG = std::min (minG, g);
        }
    }
    gain = g;

    float prev = minGainSeen.load (std::memory_order_relaxed);
    while (minG < prev && ! minGainSeen.compare_exchange_weak (prev, minG, std::memory_order_relaxed))
    {
    }
}

} // namespace vc
