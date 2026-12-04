#pragma once

#include <memory>
#include <vector>

namespace vc::dsp {

/**
    Head-related transfer functions (D40): how a sound from one direction
    reaches each ear. Built from the bundled MIT KEMAR table (HrtfData.h),
    resampled once to the device rate.

    Directions use the listener's view: azimuth in degrees, 0 = straight
    ahead, +90 = right, -90 = left, +-180 = behind; elevation -40 (below) to
    +90 (overhead). The data is measured from -40 degrees up; lower
    elevations use the -40 ring.

    Each ear's response comes as an onset delay (fractional samples: the
    interaural time difference) plus an aligned impulse response. Responses
    of the 2 x 2 nearest measured directions are blended bilinearly; because
    they are aligned, blending doesn't comb-filter.
*/
class HrtfSet
{
public:
    /** Shared set for a device rate (built on first use; allocates, so call
        it from prepare(), never from the audio thread). */
    static std::shared_ptr<const HrtfSet> forRate (double sampleRate);

    int getNumTaps() const noexcept { return taps; }
    double getSampleRate() const noexcept { return rate; }
    /** Largest onset delay in samples at this rate (~0.85 ms). */
    float getMaxDelay() const noexcept { return maxDelay; }

    struct Pair
    {
        float* left = nullptr;    // getNumTaps() samples each
        float* right = nullptr;
        float delayLeft = 0.0f;   // samples
        float delayRight = 0.0f;
    };
    /** REAL-TIME SAFE. Fills `out` for a direction. */
    void lookup (float azimuthDeg, float elevationDeg, Pair& out) const noexcept;

    /** REAL-TIME SAFE. The left ear only, for a direction in SOFA convention
        (azimuth counter-clockwise, 90 = left). The right ear at azimuth a is
        the left ear at -a. */
    void leftEar (float sofaAzimuthDeg, float elevationDeg, float* taps, float& delay) const noexcept;

    /** Interaural differences of a horizontal direction (listener view), for
        direction detection: time difference (left onset - right onset, in
        seconds; positive = the sound reaches the right ear first) and level
        difference (dB, right - left) in `bands` bands with the given edges
        (Hz, bands + 1 values). Message thread (allocates). */
    void interauralCues (float azimuthDeg, const std::vector<float>& bandEdges, float& itdSeconds, std::vector<float>& ildDb) const;

    explicit HrtfSet (double sampleRate);   // use forRate()

private:
    double rate = 44100.0;
    int taps = 0;
    float maxDelay = 0.0f;
    std::vector<float> data;     // kNumDirections * taps
    std::vector<float> onset;    // kNumDirections, samples at `rate`
};

} // namespace vc::dsp
