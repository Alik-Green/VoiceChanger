#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vc::speech {

/**
    Second opinion on a keyword detection (D29). PocketSphinx keyword spotting
    compares the keyword against a free phone loop; short words like "hello"
    also "match" breaths, rustle, keyboard clicks and hum unless the threshold
    is strict. A detection is only accepted when all of these hold for the
    detected stretch of audio:

      1. Score: log10 (keyword / phone loop) >= the threshold from Sensitivity
         (checked by the decoder).
      2. Length: at least kMinFramesPerPhone 10 ms frames per phone of the
         keyword. Spurious matches are almost always the decoder's minimum
         length (3 frames per phone); real words take 6-10.
      3. Voicing: at least kMinVoicedFraction of its 20 ms frames are voiced
         (kMinVoicedFractionConfident for a very high score)
         (clear periodicity at 60-400 Hz). Breath, noise, rumble, clicks and
         keys are not voiced.
      4. Loudness: its loudest frame is at least kMinAboveFloorDb above the
         recent noise floor, and above kMinLevelDb. A steady hum or fan is the
         floor itself.

    Pure functions on 16 kHz int16 audio; used on the keyword node's worker
    thread (never the audio thread) and by the tests.
*/
struct KeywordVerify
{
    static constexpr double kMinFramesPerPhone = 4.5;
    static constexpr double kMinVoicedFraction = 0.25;
    /** Words with mostly unvoiced sounds ("selfish") pass with less voicing
        when the decoder is very sure (score >= kConfidentScore). */
    static constexpr double kMinVoicedFractionConfident = 0.12;
    static constexpr double kConfidentScore = 10.0;
    static constexpr double kMinAboveFloorDb = 12.0;
    static constexpr double kMinLevelDb = -55.0;
    static constexpr int kFrame = 320;   // 20 ms at 16 kHz

    /** lowScore: the decoder's score was under the Sensitivity threshold (a
        near miss; the decoder itself listens a little more leniently so these
        can be shown). */
    enum class Verdict { accepted, tooShort, notVoiced, tooQuiet, lowScore };

    /** What check() measured (shown to the user for each match). */
    struct Details
    {
        double seconds = 0.0, minSeconds = 0.0;   // length of the matched stretch, required
        double voiced = 0.0, minVoiced = 0.0;     // voiced fraction, required
        double loudestDb = -120.0, floorDb = -120.0;
    };

    /** Log10 score threshold for a Sensitivity of 0..100 %: 0 % -> +20 (only
        clear matches), 50 % -> -5 (default), 100 % -> -30 (fires easily). */
    static double log10ThresholdFor (double sensitivityPct)
    {
        return 20.0 - 0.5 * std::clamp (sensitivityPct, 0.0, 100.0);
    }

    /** RMS of a frame in dBFS (-120 for silence). */
    static double frameDb (const std::int16_t* x, int n)
    {
        double e = 0.0;
        for (int i = 0; i < n; ++i)
            e += (double) x[i] * (double) x[i];
        const double rms = std::sqrt (e / std::max (1, n)) / 32768.0;
        return rms > 1e-6 ? 20.0 * std::log10 (rms) : -120.0;
    }

    /** True when the frame has a clear pitch period between 2.5 and 16 ms:
        a LOCAL PEAK of the normalised autocorrelation >= 0.5 (rumble and brown
        noise have a high autocorrelation at every short lag, but it only
        decays: no peak). */
    static bool isVoiced (const std::int16_t* x, int n)
    {
        constexpr int minLag = 40, maxLag = 256;   // 400 .. 62.5 Hz
        if (n < 2 * maxLag || n > 2048)
            return false;
        double d[2048];
        double mean = 0.0;
        for (int i = 0; i < n; ++i)
            mean += x[i];
        mean /= n;
        for (int i = 0; i < n; ++i)
            d[i] = x[i] - mean;
        const int m = n;
        double r[maxLag + 2] = {};
        for (int lag = minLag - 1; lag <= maxLag + 1; ++lag)
        {
            double xy = 0.0, xx = 0.0, yy = 0.0;
            for (int i = 0; i + lag < m; ++i)
            {
                xy += d[i] * d[i + lag];
                xx += d[i] * d[i];
                yy += d[i + lag] * d[i + lag];
            }
            r[lag] = xx > 0.0 && yy > 0.0 ? xy / std::sqrt (xx * yy) : 0.0;
        }
        double best = 0.0;
        for (int lag = minLag; lag <= maxLag; ++lag)
            if (r[lag] > r[lag - 1] && r[lag] >= r[lag + 1])
                best = std::max (best, r[lag]);
        return best >= 0.5;
    }

    /** Fraction of the 20 ms frames of `x` that are voiced, and the loudest frame (dBFS). */
    static double voicedFraction (const std::int16_t* x, int n, double* loudestDb = nullptr)
    {
        int voiced = 0, frames = 0;
        double loudest = -120.0;
        // Analysis frames are 40 ms long (two pitch periods at 62 Hz) every 20 ms.
        for (int pos = 0; pos + kFrame <= n; pos += kFrame)
        {
            const int len = std::min (2 * kFrame, n - pos);
            const double db = frameDb (x + pos, kFrame);
            loudest = std::max (loudest, db);
            ++frames;
            if (db > kMinLevelDb && isVoiced (x + pos, len))
                ++voiced;
        }
        if (loudestDb != nullptr)
            *loudestDb = loudest;
        return frames > 0 ? (double) voiced / frames : 0.0;
    }

    /** Checks a detected stretch `x` (n samples) of a keyword with `phones`
        phones, given the recent noise floor in dBFS and the decoder's log10 score. */
    static Verdict check (const std::int16_t* x, int n, int phones, double noiseFloorDb, double score = 0.0,
                          Details* details = nullptr)
    {
        Details d;
        d.seconds = n / 16000.0;
        d.minSeconds = kMinFramesPerPhone * std::max (1, phones) * 0.01;
        d.floorDb = noiseFloorDb;
        d.minVoiced = score >= kConfidentScore ? kMinVoicedFractionConfident : kMinVoicedFraction;
        Verdict v = Verdict::accepted;
        if (d.seconds < d.minSeconds)
            v = Verdict::tooShort;
        d.voiced = voicedFraction (x, n, &d.loudestDb);
        if (v == Verdict::accepted && (d.loudestDb < kMinLevelDb || d.loudestDb < noiseFloorDb + kMinAboveFloorDb))
            v = Verdict::tooQuiet;
        if (v == Verdict::accepted && d.voiced < d.minVoiced)
            v = Verdict::notVoiced;
        if (details != nullptr)
            *details = d;
        return v;
    }

    /**
        Noise floor tracker: the 10th percentile of the last ~3 s of 20 ms
        frame levels (speech pauses are the floor; a steady hum or fan is all
        floor). Fixed memory, no allocation after construction.
    */
    class Floor
    {
    public:
        Floor() : levels (150, -120.0) {}
        void push (const std::int16_t* x, int n)
        {
            for (int i = 0; i < n; ++i)
            {
                pending[fill++] = x[i];
                if (fill == kFrame)
                {
                    levels[(size_t) next] = frameDb (pending, kFrame);
                    next = (next + 1) % (int) levels.size();
                    seen = std::min (seen + 1, (int) levels.size());
                    fill = 0;
                }
            }
        }
        double db() const
        {
            if (seen < 10)
                return -120.0;
            std::vector<double> v (levels.begin(), levels.begin() + seen);
            const auto k = (size_t) (0.1 * (double) (v.size() - 1));
            std::nth_element (v.begin(), v.begin() + (std::ptrdiff_t) k, v.end());
            return v[k];
        }
        void reset() { std::fill (levels.begin(), levels.end(), -120.0); seen = fill = next = 0; }

    private:
        std::vector<double> levels;
        std::int16_t pending[kFrame] {};
        int fill = 0, next = 0, seen = 0;
    };
};

} // namespace vc::speech
