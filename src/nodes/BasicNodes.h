#pragma once

#include "dsp/GainSmoother.h"
#include "graph/DeviceIONodes.h"
#include "graph/IAudioNode.h"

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
