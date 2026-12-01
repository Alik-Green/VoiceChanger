#pragma once

#include "graph/IAudioNode.h"

#include <array>
#include <atomic>
#include <vector>

namespace vc {

/**
    Base class for voice effects (1 stereo input, 1 output, in place).

    It owns the parts every effect needs to behave well live:
      - Crossfaded on/off: switching an effect (or the global Bypass) ramps
        over ~20 ms instead of clicking. Fully off + no tail = skipped by the
        executor (bit-exact, costs nothing, latency 0).
      - Activation pre-roll: an effect with latency runs for `latency` samples
        before it is faded in, so it fades in with real output, not silence.
      - Tails: "tail" effects (delay, reverb) fade their INPUT out when
        switched off and keep ringing until the tail is below -100 dB.
      - Safety: a non-finite sample from the effect resets it and the block is
        replaced by the dry signal (never NaN/inf on the output).

    Subclasses implement prepareEffect / clearState / processEffect.
    Non-tail effects process the full signal in place (including their own
    dry/wet). Tail effects receive the (faded) input and must write WET ONLY;
    the base adds the dry signal at dryLevel().
*/
class EffectNode : public IAudioNode
{
public:
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    bool isBypassable() const noexcept override { return true; }
    bool canSkip() const noexcept override;

    void prepare (double sampleRate, int maxBlockSize) final;
    void reset() noexcept final;
    /** REAL-TIME CRITICAL */
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int numSamples) noexcept final;

    /** Test hook: true while a switched-off tail effect is still ringing. */
    bool isTailRinging() const noexcept { return tailRinging.load (std::memory_order_relaxed); }

    static constexpr double fadeMs = 20.0;

protected:
    virtual void prepareEffect (double sampleRate, int maxBlockSize) = 0;
    /** REAL-TIME SAFE: zero all internal state (no allocation). */
    virtual void clearState() noexcept = 0;
    /** REAL-TIME CRITICAL: process `ch` in place. */
    virtual void processEffect (float* const* ch, int numChannels, int n) noexcept = 0;
    virtual bool hasTail() const noexcept { return false; }
    /** Tail effects: dry level while fully on (e.g. 1 - mix). */
    virtual float dryLevel() const noexcept { return 1.0f; }
    /** Tail effects: the longest stretch of silent output while energy is
        still stored (e.g. the delay time before the next echo). */
    virtual int tailHoldSamples() const noexcept { return 0; }

    double sampleRate = 48000.0;
    int maxBlock = 0;

private:
    float nextGain() noexcept;
    std::array<std::vector<float>, kGraphChannels> scratch;
    std::vector<float> gainBuffer;
    float mix = 0.0f;           // 0 = off, 1 = on (audio thread)
    float mixStep = 0.0f;
    int preRoll = 0;
    bool restartPending = true;   // audio thread: next 'on' block restarts (clear + pre-roll)
    int silentRun = 0;            // audio thread: samples of silent tail output
    std::atomic<bool> fullyOff { true };
    std::atomic<bool> tailRinging { false };
};

} // namespace vc
