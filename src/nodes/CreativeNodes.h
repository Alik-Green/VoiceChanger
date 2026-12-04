#pragma once

#include "EffectNode.h"
#include "dsp/Biquad.h"
#include "dsp/DelayLine.h"
#include "dsp/Fft.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace vc {

/**
    More creative and mixing nodes (D40). All REAL-TIME SAFE: buffers are
    allocated in prepare().
*/

/** Linkwitz-Riley-style 4th-order low-pass (two Butterworth sections) used for
    complementary band splits: band = LP(rest), rest -= band, so the bands
    always add back up to the input exactly. */
struct SplitLowPass
{
    dsp::BiquadCoeffs c;
    dsp::BiquadState a, b;
    void set (double hz, double sr) noexcept { c = dsp::BiquadDesign::lowPass (hz, sr); }
    void reset() noexcept { a.reset(); b.reset(); }
    float process (float x) noexcept { return b.process (c, a.process (c, x)); }
};

/** Splits one signal into low, mid and high bands (they add back up exactly). */
class CrossoverNode final : public IAudioNode
{
public:
    CrossoverNode();
    const char* getTypeId() const noexcept override { return "crossover"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 3; }
    std::string getOutputPortName (int p) const override { return p == 0 ? "Low" : p == 1 ? "Mid" : "High"; }
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double sr, int) override { rate = sr; reset(); }
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Param { lowHz, highHz };

private:
    double rate = 48000.0;
    SplitLowPass lo[kGraphChannels], hi[kGraphChannels];
    float setLo = -1.0f, setHi = -1.0f;
};

/** Punchier or softer attacks and longer or shorter tails, independent of level. */
class TransientShaperEffect final : public EffectNode
{
public:
    TransientShaperEffect();
    const char* getTypeId() const noexcept override { return "transient"; }
    enum Param { attack, sustain, output };

protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { fast = slow = 0.0f; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    float fast = 0.0f, slow = 0.0f;
};

/** Adds bright harmonics (presence, "air") from the highs of the signal. */
class ExciterEffect final : public EffectNode
{
public:
    ExciterEffect();
    const char* getTypeId() const noexcept override { return "exciter"; }
    enum Param { frequency, drive, amount };

protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { for (auto& s : hp) s.reset(); for (auto& s : post) s.reset(); }
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    dsp::BiquadState hp[kGraphChannels], post[kGraphChannels];
};

/** Downward expander: quiet sound (room, breathing) gets quieter, gently. */
class ExpanderEffect final : public EffectNode
{
public:
    ExpanderEffect();
    const char* getTypeId() const noexcept override { return "expander"; }
    enum Param { threshold, ratio, attack, release, range };

protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { env = 0.0f; gainDb = 0.0f; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    float env = 0.0f, gainDb = 0.0f;
};

/** Three-band compressor (bass, mids, highs each compressed on their own). */
class MultibandCompressorEffect final : public EffectNode
{
public:
    MultibandCompressorEffect();
    const char* getTypeId() const noexcept override { return "multiband"; }
    std::string getReadout() const override;
    enum Param { lowHz, highHz, threshold, ratio, attack, release, makeup, lowAmount, midAmount, highAmount };

protected:
    void prepareEffect (double sr, int) override { rate = sr; }
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    double rate = 48000.0;
    SplitLowPass lo[kGraphChannels], hi[kGraphChannels];
    float env[3] {}, red[3] {};
    std::atomic<float> shown[3] {};
};

/** Classic octave pedal: a sub-octave (one and two below) and an octave up. Zero latency. */
class OctaverEffect final : public EffectNode
{
public:
    OctaverEffect();
    const char* getTypeId() const noexcept override { return "octaver"; }
    enum Param { dry, down1, down2, up1, tone };

protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    dsp::BiquadState track[2], smooth[2], outLp[2];
    float env = 0.0f, last = 0.0f;
    bool flip1 = false, flip2 = false;
};

/** Plays the sound backwards in short slices (reverse speech, alien language). */
class ReverseEffect final : public EffectNode
{
public:
    ReverseEffect();
    const char* getTypeId() const noexcept override { return "reverse"; }
    int getCreativeDelaySamples() const noexcept override;
    enum Param { sliceMs, mix };
    static constexpr float maxSliceMs = 1000.0f;

protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    std::vector<float> rec[kGraphChannels], play[kGraphChannels];
    int len = 0, pos = 0, sliceLen = 0;
};

/** Grain cloud: tiny pieces of the last second, scattered and re-pitched. */
class GranularEffect final : public EffectNode
{
public:
    GranularEffect();
    const char* getTypeId() const noexcept override { return "granular"; }
    enum Param { grainMs, density, spread, pitch, pitchJitter, mix };
    static constexpr int kMaxGrains = 32;

protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
    bool hasTail() const noexcept override { return true; }
    float dryLevel() const noexcept override { return 1.0f - param (mix) * 0.01f; }

private:
    struct Grain { double pos = 0.0, step = 1.0; int age = 0, length = 0; float pan = 0.5f; bool on = false; };
    float nextRandom() noexcept;
    std::vector<float> buf[kGraphChannels];
    int size = 0, write = 0;
    double untilNext = 0.0;
    Grain grains[kMaxGrains];
    std::uint32_t seed = 0x7F4A7C15u;
};

/** Records a loop while triggered and plays it back over and over. */
class LooperNode final : public IAudioNode
{
public:
    LooperNode();
    const char* getTypeId() const noexcept override { return "looper"; }
    int getNumInputPorts() const noexcept override { return 3; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 0 ? PortKind::audio : PortKind::event; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : p == 1 ? "Record" : "Stop"; }
    bool supportsInPlace() const noexcept override { return false; }
    bool canSkip() const noexcept override { return false; }
    void prepare (double sr, int) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    std::string getReadout() const override;
    enum Param { mode, loopLevel, passInput, overdubFeedback };
    enum Mode { recordWhileOn, toggleEachTrigger, overdub };
    static constexpr double maxSeconds = 30.0;

private:
    std::vector<float> loop[kGraphChannels];
    int capacity = 0, length = 0, playPos = 0, recPos = 0;
    double rate = 48000.0;
    bool recording = false, playing = false;
    float fade = 0.0f;
    std::atomic<int> state { 0 };   // 0 empty, 1 recording, 2 playing, 3 stopped
    std::atomic<float> seconds { 0.0f };
};

/** Doppler: a sound moving towards / away from you changes pitch (siren
    fly-by). Distance comes from a control value (an LFO = passing by). */
class DopplerNode final : public IAudioNode
{
public:
    DopplerNode();
    const char* getTypeId() const noexcept override { return "doppler"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 1 ? PortKind::control : PortKind::audio; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : "Distance"; }
    bool supportsInPlace() const noexcept override { return false; }
    bool isBypassable() const noexcept override { return true; }
    int getCreativeDelaySamples() const noexcept override;
    void prepare (double sr, int) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Param { distance, maxDistance, loudness };
    static constexpr float speedOfSound = 343.0f;

private:
    double rate = 48000.0;
    dsp::DelayLine line[kGraphChannels];
    float delayNow = -1.0f;
};

/** Holds the sound's spectrum while triggered (or always): an endless drone of
    one moment of your voice. */
class SpectralFreezeNode final : public IAudioNode
{
public:
    SpectralFreezeNode();
    const char* getTypeId() const noexcept override { return "freeze"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 1 ? PortKind::event : PortKind::audio; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : "Freeze"; }
    bool supportsInPlace() const noexcept override { return false; }
    bool canSkip() const noexcept override { return false; }
    void prepare (double sr, int) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    std::string getReadout() const override { return frozenShown.load() ? "Frozen" : "Listening"; }
    enum Param { always, mix, level };
    static constexpr int kSize = 2048, kHop = 512;

private:
    void frame() noexcept;
    dsp::Fft fft;
    std::vector<float> window, inRing, outAcc, mag;
    std::vector<dsp::Fft::Complex> spec;
    int ringPos = 0, sinceHop = 0, outPos = 0;
    bool frozen = false, captured = false, frozenByTrigger = false;
    float wet = 0.0f;
    std::uint32_t seed = 0x51ED27u;
    std::atomic<bool> frozenShown { false };
};

} // namespace vc
