#pragma once

#include "EffectNode.h"
#include "dsp/Biquad.h"
#include "dsp/DelayLine.h"
#include "dsp/Fft.h"
#include "dsp/Hrtf.h"

#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace vc {

/**
    Stereo and 3D sound nodes (D40).

    Directions are the listener's view everywhere: azimuth in degrees,
    0 = in front, +90 = right, -90 = left, +-180 = behind; elevation -40
    (below) .. 90 (overhead). Control inputs (square ports) override the
    matching setting while they are wired.
*/

/** Pan a sound left / right (or balance a stereo one); a control value can move it. */
class PanNode final : public IAudioNode
{
public:
    PanNode();
    const char* getTypeId() const noexcept override { return "pan"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 1 ? PortKind::control : PortKind::audio; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : "Pan"; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double sr, int) override { rate = sr; }
    void reset() noexcept override { now = -2.0f; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Mode { panMono, balance };
    enum Law { equalPower, linear };
    enum Param { pan, mode, law };
    /** Gains for a position -1..1 (tests). */
    static void gains (float position, int law, float& left, float& right) noexcept;

private:
    double rate = 48000.0;
    float now = -2.0f;
};

/** Left / right channel tools: only the left ear, swap, mono, phase. */
class ChannelRouterEffect final : public EffectNode
{
public:
    ChannelRouterEffect();
    const char* getTypeId() const noexcept override { return "channels"; }
    enum Mode { onlyLeftEar, onlyRightEar, keepLeft, keepRight, swap, mono, leftToBoth, rightToBoth, invertLeft, invertRight };
    enum Param { mode };

protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override {}
    void processEffect (float* const* ch, int nc, int n) noexcept override;
};

/** One stereo signal -> two mono ones (left and right, or mid and side). */
class StereoSplitNode final : public IAudioNode
{
public:
    StereoSplitNode();
    const char* getTypeId() const noexcept override { return "stereo_split"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 2; }
    std::string getOutputPortName (int p) const override;
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Mode { leftRight, midSide };
    enum Param { mode };
};

/** Two signals -> one stereo signal (each input's mono mix becomes a side). */
class StereoJoinNode final : public IAudioNode
{
public:
    StereoJoinNode();
    const char* getTypeId() const noexcept override { return "stereo_join"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    std::string getInputPortName (int p) const override;
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double, int) override {}
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    enum Mode { leftRight, midSide };
    enum Param { mode };
};

/** Headphone crossfeed: a little of each side, low-passed and 0.3 ms late,
    goes to the other ear, like speakers in a room (less tiring "super stereo"). */
class CrossfeedEffect final : public EffectNode
{
public:
    CrossfeedEffect();
    const char* getTypeId() const noexcept override { return "crossfeed"; }
    enum Param { strength, cutoff };

protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    dsp::DelayLine line[2];
    float lp[2] {};
};

/**
    3D Panner: places a sound around your head on headphones with HRTFs
    (the measured MIT KEMAR responses, D40). Azimuth, elevation and distance
    can each come from a control value (LFO = circling, Pitch Follower =
    direction from pitch). Direction changes glide and crossfade between
    responses, so moving sounds don't click.
*/
class Panner3DNode final : public IAudioNode
{
public:
    Panner3DNode();
    const char* getTypeId() const noexcept override { return "panner_3d"; }
    int getNumInputPorts() const noexcept override { return 4; }
    int getNumOutputPorts() const noexcept override { return 1; }
    PortKind getInputPortKind (int p) const noexcept override { return p == 0 ? PortKind::audio : PortKind::control; }
    std::string getInputPortName (int p) const override;
    bool isBypassable() const noexcept override { return true; }
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    std::string getReadout() const override;
    enum Source { monoMix, leftOnly, rightOnly };
    enum Param { azimuth, elevation, distance, distanceLoudness, glideMs, mix, source };
    static constexpr int kSubBlock = 32;

private:
    std::shared_ptr<const dsp::HrtfSet> hrtf;
    double rate = 48000.0;
    int taps = 0;
    std::vector<float> hCur[2], hNext[2], hist[2];
    float dCur[2] {}, dNext[2] {};
    int histPos[2] {};
    dsp::DelayLine ear[2];
    float azNow = 0.0f, elNow = 0.0f, distNow = 1.0f, airLp = 0.0f, gainNow = 1.0f;
    float lastAz = 1.0e9f, lastEl = 1.0e9f;
    bool primed = false;
    std::atomic<float> azShown { 0.0f }, elShown { 0.0f }, distShown { 1.0f };
};

/**
    Direction Detector: where is a sound coming from? Works on a stereo
    input: binaural sound (headphone game audio, a dummy-head recording) is
    matched against the HRTF table's time and level differences between the
    ears (GCC-PHAT for the time difference); a stereo mix by its left/right
    level balance. Outputs the azimuth and a confidence (0..1) as control
    values, and passes the audio through. Front and back sound alike to two
    ears, so by default the answer stays in front (-90..90).
*/
class DirectionDetectorNode final : public IAudioNode
{
public:
    DirectionDetectorNode();
    const char* getTypeId() const noexcept override { return "direction_detect"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 3; }
    PortKind getOutputPortKind (int p) const noexcept override { return p == 0 ? PortKind::audio : PortKind::control; }
    std::string getOutputPortName (int p) const override { return p == 0 ? "Audio" : p == 1 ? "Azimuth" : "Confidence"; }
    bool supportsInPlace() const noexcept override { return false; }
    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    std::string getReadout() const override;
    enum Method { hrtfMatch, levelBalance };
    enum Range { frontOnly, guessFrontBack };
    enum Param { method, range, smoothMs, gateDb };

    /** Test hooks: the latest raw estimate. */
    float getRawAzimuth() const noexcept { return rawAz.load(); }

private:
    void analyse() noexcept;
    double rate = 48000.0;
    int size = 1024, hop = 512, writePos = 0, sinceHop = 0, maxLag = 40;
    dsp::Fft fft;
    std::vector<float> ringL, ringR, window;
    std::vector<dsp::Fft::Complex> spec, corr;
    std::vector<float> bandEdges;          // Hz
    std::vector<int> bandLo, bandHi;       // FFT bins
    std::vector<float> ildNow;
    struct Template { float az = 0.0f, itd = 0.0f; std::vector<float> ild; };
    std::vector<Template> templates;
    float azSmooth = 0.0f, confSmooth = 0.0f;
    std::atomic<float> rawAz { 0.0f }, azShown { 0.0f }, confShown { 0.0f };
};

/**
    Direction Enhancer: makes directions easier to hear in stereo / binaural
    sound (footsteps in games). In four bands it exaggerates the level
    difference between the ears (Amount x), optionally widens the side
    signal and keeps the bass centred. Amount 100 % and width 100 % give the
    input back unchanged (the bands add up exactly). Zero latency.
*/
class DirectionEnhancerEffect final : public EffectNode
{
public:
    DirectionEnhancerEffect();
    const char* getTypeId() const noexcept override { return "direction_enhance"; }
    enum Param { amount, maxBoost, width, keepBass };
    static constexpr int kBands = 4;

protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    struct Lr4 { dsp::BiquadCoeffs c; dsp::BiquadState a, b; float process (float x) noexcept { return b.process (c, a.process (c, x)); } };
    Lr4 split[kBands - 1][2];
    float envL[kBands] {}, envR[kBands] {}, gL[kBands] {}, gR[kBands] {};
    float envK = 0.0f, gainK = 0.0f;
};

/** Ducker: turns one signal (music, game) down while another (your voice)
    is active. */
class DuckerNode final : public IAudioNode
{
public:
    DuckerNode();
    const char* getTypeId() const noexcept override { return "ducker"; }
    int getNumInputPorts() const noexcept override { return 2; }
    int getNumOutputPorts() const noexcept override { return 1; }
    std::string getInputPortName (int p) const override { return p == 0 ? "Audio" : "Sidechain"; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double sr, int) override { rate = sr; reset(); }
    void reset() noexcept override { env = 0.0f; holdLeft = 0; reductionDb = 0.0f; }
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;
    std::string getReadout() const override;
    enum Param { thresholdDb, depthDb, attackMs, holdMs, releaseMs };

private:
    double rate = 48000.0;
    float env = 0.0f, reductionDb = 0.0f;
    int holdLeft = 0;
    std::atomic<float> shown { 0.0f };
};

/** Auto Level: keeps a source at an even loudness (quiet videos up, loud
    ones down). Slow gain riding without lookahead; zero latency. */
class AutoLevelEffect final : public EffectNode
{
public:
    AutoLevelEffect();
    const char* getTypeId() const noexcept override { return "auto_level"; }
    std::string getReadout() const override;
    enum Param { targetDb, maxBoostDb, maxCutDb, speed, gateDb };

protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { power = 0.0f; gainDb = 0.0f; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;

private:
    float power = 0.0f, gainDb = 0.0f;
    std::atomic<float> shown { 0.0f };
};

} // namespace vc
