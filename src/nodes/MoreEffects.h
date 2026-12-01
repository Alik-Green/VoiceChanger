#pragma once

#include "EffectNode.h"
#include "dsp/Biquad.h"
#include "dsp/DelayLine.h"
#include "dsp/Svf.h"

#include <array>
#include <atomic>
#include <vector>

namespace vc {

/**
    Stage 3 effects (v0.3.0). Every one of them has ZERO algorithmic latency
    (IIR filters, oscillators, short modulated delays: no lookahead, no
    block processing). Vibrato, Stereo (Haas) and Stutter report their delay
    as creative delay, like Delay / Chorus. All buffers are allocated in
    prepare(); processing is allocation- and lock-free.
*/

/** Resonant low / high / band-pass or notch (state variable filter). */
class FilterEffect final : public EffectNode
{
public:
    FilterEffect();
    const char* getTypeId() const noexcept override { return "filter"; }
    enum Param { mode, cutoff, resonance, mix };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::Svf, 2> svf;
    float smoothedCutoff = -1.0f;
};

/** Volume wobble (tremolo) or left-right movement (auto-pan). */
class TremoloEffect final : public EffectNode
{
public:
    TremoloEffect();
    const char* getTypeId() const noexcept override { return "tremolo"; }
    enum Param { rate, depth, shape, mode };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { phase = 0.0; depthNow = -1.0f; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    double phase = 0.0;
    float depthNow = -1.0f;
};

/** Pitch wobble from a modulated short delay (singer's vibrato, warped tape). */
class VibratoEffect final : public EffectNode
{
public:
    VibratoEffect();
    const char* getTypeId() const noexcept override { return "vibrato"; }
    int getCreativeDelaySamples() const noexcept override;
    enum Param { rate, depth };
    static constexpr float maxSwingMs = 12.0f;
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    float swingSamples() const noexcept;
    std::array<dsp::DelayLine, 2> lines;
    double phase = 0.0;
    float swingNow = -1.0f;
};

/** Classic phaser: a sweeping chain of all-pass filters mixed with the dry voice. */
class PhaserEffect final : public EffectNode
{
public:
    PhaserEffect();
    const char* getTypeId() const noexcept override { return "phaser"; }
    enum Param { rate, depth, stages, feedback, mix };
    static constexpr int maxStages = 12;
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<std::array<dsp::Allpass1, maxStages>, 2> ap;
    std::array<float, 2> fbState { 0.0f, 0.0f };
    double phase = 0.0;
};

/** Ring modulator: multiplies the voice with a tone (Dalek: sine, 30 Hz). */
class RingModEffect final : public EffectNode
{
public:
    RingModEffect();
    const char* getTypeId() const noexcept override { return "ring_mod"; }
    enum Param { frequency, shape, mix };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override { phase = 0.0; }
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    double phase = 0.0;
};

/** Envelope-following band-pass ("wah" that opens when you get louder). */
class AutoWahEffect final : public EffectNode
{
public:
    AutoWahEffect();
    const char* getTypeId() const noexcept override { return "auto_wah"; }
    enum Param { sensitivity, low, high, resonance, release, mix };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::Svf, 2> svf;
    float env = 0.0f;
};

/** Frequency shifter (single-sideband): moves every partial by the same Hz,
    which breaks the harmonic relation - metallic, alien, "inharmonic". */
class FrequencyShifterEffect final : public EffectNode
{
public:
    FrequencyShifterEffect();
    const char* getTypeId() const noexcept override { return "freq_shift"; }
    enum Param { shift, mix };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::Hilbert, 2> hilbert;
    double phase = 0.0;
};

/**
    Channel vocoder with a built-in carrier: the voice's spectral envelope
    (band levels) is imposed on a synth tone. 8-32 bands, zero latency (IIR
    band-pass banks). Whisper is the same engine with a noise carrier.
*/
class VocoderEffect : public EffectNode
{
public:
    VocoderEffect();
    const char* getTypeId() const noexcept override { return "vocoder"; }
    enum Param { carrier, note, bands, formant, release, noiseMix, mix };
    static constexpr int maxBands = 32;
    static constexpr float minNoteHz = 30.0f, maxNoteHz = 1000.0f;
protected:
    explicit VocoderEffect (bool whisperPreset);
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    void design (int numBands, float formantSt) noexcept;
    float carrierSample() noexcept;

    struct Band
    {
        dsp::Svf analysis[2], synthesis[2];   // 4th order: two cascaded SVF band-passes
        float env = 0.0f, carrierEnv = 0.0f;
    };
    std::array<Band, maxBands> bandState;
    int designedBands = -1;
    float designedFormant = 1.0e9f;
    double phases[3] = { 0.0, 0.0, 0.0 };
    dsp::NoiseSource noise;
    float noiseLp = 0.0f;
    float outGain = 1.0f;
};

class WhisperEffect final : public VocoderEffect
{
public:
    WhisperEffect() : VocoderEffect (true) {}
    const char* getTypeId() const noexcept override { return "whisper"; }
};

/** Telephone, AM radio, walkie-talkie (with a squelch "kssht" after you
    stop), megaphone, old record (crackle). */
class RadioEffect final : public EffectNode
{
public:
    RadioEffect();
    const char* getTypeId() const noexcept override { return "radio"; }
    enum Param { preset, drive, noise, mix };
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    void designFor (int presetIndex) noexcept;
    int designed = -1;
    dsp::BiquadCoeffs hp1, hp2, lp1, lp2, mid;
    std::array<std::array<dsp::BiquadState, 5>, 2> st;
    dsp::NoiseSource rng;
    float env = 0.0f, crackle = 0.0f;
    int squelchLeft = 0;
    bool talking = false;
    int quietFor = 0;
};

/**
    Stutter / beat repeat: captures the last slice and loops it. Auto mode
    repeats a slice by chance; when a trigger is wired to its Trigger input,
    it stutters exactly while the trigger is on ("if I shout, glitch").
*/
class StutterEffect final : public EffectNode
{
public:
    StutterEffect();
    const char* getTypeId() const noexcept override { return "stutter"; }
    int getNumInputPorts() const noexcept override { return 2; }
    PortKind getInputPortKind (int port) const noexcept override { return port == 1 ? PortKind::event : PortKind::audio; }
    std::string getInputPortName (int port) const override { return port == 1 ? "Trigger" : ""; }
    enum Param { slice, chance, repeats, mix };
    static constexpr float maxSliceMs = 500.0f;
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<std::vector<float>, 2> history;   // ring of the recent input
    std::array<std::vector<float>, 2> loop;      // captured slice
    int histPos = 0, sliceLen = 0, loopPos = 0, repeatsLeft = 0, sinceSlice = 0;
    bool looping = false, triggerHeld = false;
    float fade = 0.0f;
    dsp::NoiseSource rng;
};

/** De-esser: turns down harsh "s" / "sh" sounds only when they are loud. */
class DeEsserEffect final : public EffectNode
{
public:
    DeEsserEffect();
    const char* getTypeId() const noexcept override { return "de_esser"; }
    enum Param { frequency, threshold, range };
    /** Test hook: current reduction of the sibilant band (dB, <= 0). */
    float currentReductionDb() const noexcept { return reductionDb.load (std::memory_order_relaxed); }
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    std::array<dsp::Svf, 2> split;
    float env = 0.0f, gain = 1.0f;
    std::atomic<float> reductionDb { 0.0f };
};

/** Hum remover: narrow notches at the mains frequency and its harmonics. */
class HumRemoverEffect final : public EffectNode
{
public:
    HumRemoverEffect();
    const char* getTypeId() const noexcept override { return "hum_remover"; }
    enum Param { mains, harmonics, width, rumble };
    static constexpr int maxHarmonics = 8;
protected:
    void prepareEffect (double, int) override {}
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    void design() noexcept;
    float designedKey = -1.0f;
    std::array<dsp::BiquadCoeffs, maxHarmonics> notch;
    dsp::BiquadCoeffs rumbleHp;
    std::array<std::array<dsp::BiquadState, maxHarmonics + 2>, 2> st;
};

/** Width, pan and Haas widening for a mono mic. */
class StereoEffect final : public EffectNode
{
public:
    StereoEffect();
    const char* getTypeId() const noexcept override { return "stereo"; }
    int getCreativeDelaySamples() const noexcept override;
    enum Param { width, pan, haas };
    static constexpr float maxHaasMs = 30.0f;
protected:
    void prepareEffect (double sr, int) override;
    void clearState() noexcept override;
    void processEffect (float* const* ch, int nc, int n) noexcept override;
private:
    dsp::DelayLine haasLine;
    float haasNow = -1.0f, panNow = -2.0f, widthNow = -1.0f;
};

} // namespace vc
