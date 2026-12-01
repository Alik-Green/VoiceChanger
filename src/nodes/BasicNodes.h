#pragma once

#include "dsp/GainSmoother.h"
#include "graph/DeviceIONodes.h"
#include "graph/IAudioNode.h"

#include <vector>

namespace vc {

/** Mic input. 0 inputs, 1 output. Copies the device input (mono duplicated to
    stereo). Zero latency. */
class InputNode final : public IAudioNode, public IDeviceInputNode
{
public:
    const char* getTypeId() const noexcept override { return "input"; }
    int getNumInputPorts() const noexcept override { return 0; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double, int) override {}
    void setDeviceInput (const float* const* ch, int n) noexcept override { device = ch; numDevice = n; }
    void process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept override;

private:
    const float* const* device = nullptr;
    int numDevice = 0;
};

/** Device output. 1 input, 0 outputs. Copies to the device output unless the
    plan already aliased its input buffer to the device output (then no-op). */
class OutputNode final : public IAudioNode, public IDeviceOutputNode
{
public:
    const char* getTypeId() const noexcept override { return "output"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 0; }
    void prepare (double, int) override {}
    void setDeviceOutput (float* const* ch, int n) noexcept override { device = ch; numDevice = n; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>&, int n) noexcept override;

private:
    float* const* device = nullptr;
    int numDevice = 0;
};

/**
    Mixer: in0 = mic, in1 = soundboard. Applies mic / soundboard / master
    gains (smoothed, zero latency) and sums. In place on the mic buffer.
    At unity gains with a silent soundboard it does nothing (bit-exact).
*/
class MixerNode final : public IAudioNode
{
public:
    MixerNode();
    const char* getTypeId() const noexcept override { return "mixer"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;

    enum Param { micDb, micMute, sbDb, masterDb };

private:
    float micTarget() const noexcept;
    float sbTarget() const noexcept;
    dsp::GainSmoother micGain, sbGain;
};

/** Sums its two inputs (graph branching / merging). Zero latency. In place on in0. */
class AddNode final : public IAudioNode
{
public:
    const char* getTypeId() const noexcept override { return "add"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
};

/**
    Blend: A/B crossfade of two inputs, out = (1 - mix) * A + mix * B (smoothed,
    zero latency). In place on A. Mix 0 % passes A untouched (bit-exact).
    Typical use: dry voice on A, processed branch on B (wet/dry in a graph).
*/
class BlendNode final : public IAudioNode
{
public:
    BlendNode();
    const char* getTypeId() const noexcept override { return "blend"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;

    enum Param { mix };

private:
    float target (bool b) const noexcept;
    dsp::GainSmoother gainA, gainB;
};

/**
    Time offset: a plain delay of 0-2000 ms with no feedback (doubling, slapback,
    manual alignment). The delay is CREATIVE (getCreativeDelaySamples), so it is
    never counted as latency and never compensated. Changing the time crossfades
    between the old and new read positions (no clicks, also to and from 0 ms).
    Bypassable; after a bypass the delay line starts empty (no stale audio):
    "empty" is O(1) - samples older than the restart read as silence - because
    zeroing a 2 s line on the audio thread would cost MBs of writes.
*/
class OffsetNode final : public IAudioNode
{
public:
    OffsetNode();
    const char* getTypeId() const noexcept override { return "offset"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    bool isBypassable() const noexcept override { return true; }
    bool canSkip() const noexcept override
    {
        const bool skip = isBypassActive();
        if (skip)
            skipped.store (true, std::memory_order_relaxed);
        return skip;
    }
    int getCreativeDelaySamples() const noexcept override { return canSkip() ? 0 : targetSamples(); }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;

    enum Param { timeMs };
    static constexpr float kMaxMs = 2000.0f;

private:
    int targetSamples() const noexcept;
    double sr = 48000.0;
    std::vector<float> line;    // kGraphChannels * capacity
    int capacity = 0, writePos = 0;
    int valid = 0;              // samples written since the last (O(1)) clear, <= capacity
    int delay = 0, prevDelay = 0, fadePos = 0;
    long long silentAge = 1LL << 40;
    mutable std::atomic<bool> skipped { false };
    static constexpr int fadeLen = 256;
};

/**
    Zero-latency peak limiter (no lookahead): instant attack, smooth release.
    Output never exceeds the ceiling. Trade-off: with no lookahead, fast
    transients are reduced abruptly, which can distort slightly on hard peaks;
    a lookahead limiter would add latency. Below the ceiling with gain at 1.0
    it leaves samples untouched (bit-exact). Skipped entirely when disabled.
*/
class LimiterNode final : public IAudioNode
{
public:
    LimiterNode();
    const char* getTypeId() const noexcept override { return "limiter"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override { gain = 1.0f; }
    bool canSkip() const noexcept override { return param (enabled) < 0.5f; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;

    enum Param { enabled, ceilingDb, releaseMs };
    float getGainReductionDb() const noexcept;

private:
    double sr = 48000.0;
    float gain = 1.0f;
    std::atomic<float> minGainSeen { 1.0f };
};

} // namespace vc
