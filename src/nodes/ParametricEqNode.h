#pragma once

#include "dsp/Biquad.h"
#include "graph/IAudioNode.h"

#include <array>

namespace vc {

/**
    Six-band parametric EQ: HPF, low shelf, 3 peaks, high shelf. Each band has
    its own enable.

    Latency: zero (minimum-phase IIR, no lookahead, no block processing).

    Smoothing: frequency, gain and Q glide (~20 ms). Turning a band on or off,
    or bypassing the EQ, glides the band to/from identity (gain 0 dB, or HPF at
    5 Hz) before it stops processing, so toggles don't click.

    Bit-exact off: when every band is idle (disabled or bypassed, and its glide
    has finished), canSkip() is true and the executor skips the node entirely.
    A peak/shelf with |gain| < 0.05 dB also counts as idle.
*/
class ParametricEqNode final : public IAudioNode
{
public:
    enum BandType { hpf, lowShelf, peak1, peak2, peak3, highShelf, numBands };

    ParametricEqNode();

    const char* getTypeId() const noexcept override { return "eq"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    bool isBypassable() const noexcept override { return true; }

    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    bool canSkip() const noexcept override;
    void process (const std::vector<AudioView>& inputs, std::vector<AudioView>& outputs, int n) noexcept override;

    /** Parameter indices for a band field ("on", "freq", "gain", "q"); -1 if the band lacks it. */
    int paramIndex (int band, const char* field) const noexcept;

    /** Response (dB) of the TARGET settings at f. Message thread (UI curve). */
    double responseDb (double f) const noexcept;

    static const char* bandPrefix (int band) noexcept;
    static const char* bandName (int band) noexcept;

private:
    struct Band
    {
        int onIdx = -1, freqIdx = -1, gainIdx = -1, qIdx = -1;
        double freq = 1000, gain = 0, q = 0.707;     // smoothed (current) values
        bool active = false;                          // processing (enabled or gliding)
        dsp::BiquadCoeffs k;
        std::array<dsp::BiquadState, kGraphChannels> state;
    };

    void targetFor (int b, double& f, double& g, double& q, bool& wantsOn) const noexcept;
    bool bandWantsOn (int b) const noexcept;
    dsp::BiquadCoeffs design (int b, double f, double g, double q) const noexcept;
    void updateBand (int b, double coeff, bool snap) noexcept;

    std::array<Band, numBands> bands;
    double sr = 48000.0;
    std::atomic<bool> anyActive { false };
};

} // namespace vc
