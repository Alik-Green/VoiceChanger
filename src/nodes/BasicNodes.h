#pragma once

#include "dsp/GainSmoother.h"
#include "graph/DeviceIONodes.h"
#include "graph/IAudioNode.h"
#include "graph/SharedBlock.h"

#include <atomic>
#include <string>

#include <vector>

namespace vc {

/** Channel input ("Microphone" by default). 0 inputs, 1 output. Copies the
    device input (mono duplicated to stereo). Zero latency. Text property
    "channel": "" / "in_1" = the graph's own input (the main microphone);
    any other source id (sourceSlotOf: "in_2", "master", "app_3") = that
    channel's audio this block (D38), silence while it isn't running;
    "soundboard" = the soundboard mix (D41). */
class SoundboardEngine;

class InputNode final : public IAudioNode, public IDeviceInputNode
{
public:
    explicit InputNode (const InputChannelTable* table = nullptr, const SoundboardMix* soundboardMix = nullptr,
                        SoundboardEngine* soundboardEngine = nullptr)
        : inputs (table), sbMix (soundboardMix), sbEngine (soundboardEngine) {}
    const char* getTypeId() const noexcept override { return "input"; }
    std::vector<std::string> getTextPropertyIds() const override { return { "channel" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;
    std::string getReadout() const override;
    /** "in_3" -> 2; "soundboard" -> kSoundboard; "" / anything else -> 0 (the graph's own input). */
    static int channelIndexOf (const std::string& id) noexcept;
    static constexpr int kSoundboard = -2;
    int getNumInputPorts() const noexcept override { return 0; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double, int) override {}
    void setDeviceInput (const float* const* ch, int n) noexcept override { device = ch; numDevice = n; }
    void process (const std::vector<AudioView>&, std::vector<AudioView>& outputs, int n) noexcept override;

private:
    const InputChannelTable* inputs;
    const SoundboardMix* sbMix;
    SoundboardEngine* sbEngine;
    std::atomic<int> channel { 0 };
    const float* const* device = nullptr;
    int numDevice = 0;
};

/** Output. 1 input, 0 outputs. Text property "output": "" / "out_1" = the
    main output, "out_2".."out_8" = another output (D38). With the engine's
    output table it writes (or adds) into that output's buffer; without one
    (tests, standalone graphs) it copies to the device output, unless the plan
    already aliased its input buffer to the device output (then no-op). */
class OutputNode final : public IAudioNode, public IDeviceOutputNode
{
public:
    explicit OutputNode (OutputTable* table = nullptr) : outputs (table) {}
    const char* getTypeId() const noexcept override { return "output"; }
    std::vector<std::string> getTextPropertyIds() const override { return { "output" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 0; }
    void prepare (double, int) override {}
    void setDeviceOutput (float* const* ch, int n) noexcept override { device = ch; numDevice = n; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>&, int n) noexcept override;

private:
    OutputTable* outputs;
    std::atomic<int> target { 0 };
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
    Subtract: out = A - (B gain) x B. Zero latency, in place on A. Typical
    use: the same signal through effects on A and dry on B (the graph aligns
    the branches' latency), so only what the effects changed is heard - a
    "difference" listen. B gain 0 % passes A untouched (bit-exact).
*/
class SubtractNode final : public IAudioNode
{
public:
    SubtractNode();
    const char* getTypeId() const noexcept override { return "subtract"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;

    enum Param { amount };

private:
    dsp::GainSmoother gainB;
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
