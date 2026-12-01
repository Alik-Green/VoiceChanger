#pragma once

#include "EffectNode.h"
#include "dsp/DelayLine.h"
#include "dsp/Oversampler.h"

#include <array>
#include <vector>

namespace vc {

/** Every effect here has ZERO algorithmic latency (no lookahead, no block
    processing). Delay / chorus report their echo time as creative delay. */

class GainEffect final : public EffectNode
{
public:
    GainEffect();
    const char* getTypeId() const noexcept override { return "gain"; }
    static constexpr float minGainDb = -60.0f, maxGainDb = 36.0f;
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { current = -1.0f; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    float current = -1.0f;
};

/** Noise gate: no lookahead (opens within the attack time), hold, range. */
class GateEffect final : public EffectNode
{
public:
    GateEffect();
    const char* getTypeId() const noexcept override { return "gate"; }
    enum Param { threshold, attack, hold, release, range };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { env = 0.0f; gain = 0.0f; holdLeft = 0; open = false; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    float env = 0.0f, gain = 0.0f;
    int holdLeft = 0;
    bool open = false;   // hysteresis: opens at the threshold, closes 6 dB below it
};

/** Feed-forward compressor, stereo-linked peak detector, soft knee, no lookahead. */
class CompressorEffect final : public EffectNode
{
public:
    CompressorEffect();
    const char* getTypeId() const noexcept override { return "compressor"; }
    enum Param { threshold, ratio, attack, release, knee, makeup };
    /** Gain computer (dB in -> dB of gain change), exposed for tests. */
    static float gainChangeDb (float inDb, float thresholdDb, float ratio, float kneeDb) noexcept;
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { reductionDb = 0.0f; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    float reductionDb = 0.0f;
};

/** Echo with feedback (soft-clipped in the loop: can't run away), tone, ping-pong. */
class DelayEffect final : public EffectNode
{
public:
    DelayEffect();
    const char* getTypeId() const noexcept override { return "delay"; }
    int getCreativeDelaySamples() const noexcept override;
    enum Param { time, feedback, tone, pingPong, mix };
    /** Up to 10 s. The line is allocated in prepare() (~2 MB per channel at
        48 kHz) and cleared in O(1) (DelayLine::clearFast). */
    static constexpr float maxTimeMs = 10000.0f;
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
    bool hasTail() const noexcept override { return true; }
    float dryLevel() const noexcept override;
    int tailHoldSamples() const noexcept override { return getCreativeDelaySamples() + (int) (0.01 * sampleRate); }
private:
    std::array<dsp::DelayLine, 2> lines;
    std::array<dsp::OnePoleLP, 2> tones;
    float smoothedDelay = -1.0f;
};

/** Freeverb-style reverb (8 combs + 4 allpasses per channel) with pre-delay. */
class ReverbEffect final : public EffectNode
{
public:
    ReverbEffect();
    const char* getTypeId() const noexcept override { return "reverb"; }
    enum Param { size, damping, predelay, width, mix };
    static constexpr float maxPredelayMs = 500.0f;
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
    bool hasTail() const noexcept override { return true; }
    float dryLevel() const noexcept override;
    int tailHoldSamples() const noexcept override { return (int) ((param (predelay) * 0.001 + 0.1) * sampleRate); }
private:
    struct Comb { std::vector<float> buf; int pos = 0; float store = 0.0f; };
    struct Allpass { std::vector<float> buf; int pos = 0; };
    std::array<std::array<Comb, 8>, 2> combs;
    std::array<std::array<Allpass, 4>, 2> allpasses;
    std::array<dsp::DelayLine, 2> pre;
};

/** Chorus / flanger: LFO-modulated short delay, stereo phase offset. */
class ChorusEffect final : public EffectNode
{
public:
    ChorusEffect();
    const char* getTypeId() const noexcept override { return "chorus"; }
    int getCreativeDelaySamples() const noexcept override;
    enum Param { mode, rate, depth, feedback, mix };
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::DelayLine, 2> lines;
    std::array<float, 2> fb {};
    double phase = 0.0;
    double baseNow = -1.0, depthNow = -1.0;   // glide (~20 ms): mode / depth changes don't click
};

/** Waveshaping distortion (soft / hard / fuzz) with tone and output level.
    No oversampling (that would add latency): some aliasing at high drive. */
class DistortionEffect final : public EffectNode
{
public:
    DistortionEffect();
    const char* getTypeId() const noexcept override { return "distortion"; }
    /** "Anti-alias" (4x oversampling) adds a fixed 32 samples (D27). */
    int getLatencySamples() const noexcept override { return param (antiAlias) >= 0.5f ? dsp::Oversampler4x::kLatency : 0; }
    enum Param { type, drive, tone, output, mix, antiAlias };
protected:
    void prepareEffect (double, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::OnePoleLP, 2> tones;
    std::array<dsp::DcBlocker, 2> dc;
    std::array<dsp::Oversampler4x, 2> os;
    std::array<dsp::DelayLine, 2> dryDelay;
    std::vector<float> wet;
    bool wasOversampling = false;
};

/** Bit depth reduction + sample-rate reduction (sample and hold). */
class BitcrusherEffect final : public EffectNode
{
public:
    BitcrusherEffect();
    const char* getTypeId() const noexcept override { return "bitcrusher"; }
    int getLatencySamples() const noexcept override { return param (antiAlias) >= 0.5f ? dsp::Oversampler4x::kLatency : 0; }
    enum Param { bits, downsample, mix, antiAlias };
protected:
    void prepareEffect (double, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<float, 2> held {};
    double phase = 1.0;   // >= 1 -> take a new sample
    std::array<dsp::Oversampler4x, 2> os;
    std::array<dsp::DelayLine, 2> dryDelay;
    std::vector<float> wet;
    bool wasOversampling = false;
};

/** Robot: resonant comb at a fixed pitch (monotone, metallic) + ring modulation. */
class RobotEffect final : public EffectNode
{
public:
    RobotEffect();
    const char* getTypeId() const noexcept override { return "robot"; }
    enum Param { pitch, resonance, ring, mix };
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::DelayLine, 2> lines;
    double phase = 0.0;
    float periodNow = -1.0f;   // glide (~20 ms): pitch changes don't click
};

} // namespace vc
