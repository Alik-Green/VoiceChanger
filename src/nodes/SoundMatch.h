#pragma once

#include "nodes/TriggerNodes.h"
#include "dsp/Mfcc.h"
#include "dsp/StreamResampler.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace vc {

/**
    Sound Match: fires when the input sounds like a reference recording (a
    word, a whistle, a laugh, a door bell). D26.

    How: both sounds become MFCC frames (the spectral shape every 10 ms, at
    16 kHz, independent of loudness). The live frames are compared with the
    reference by subsequence dynamic time warping (SPRING; Sakurai et al.
    2007), which tolerates saying it faster or slower, and costs O(reference
    length) per 10 ms frame - a few microseconds.

    The reference comes from a sound file (text property "sound": a file
    path; WAV, AIFF, FLAC, MP3, OGG) or from the "Record reference" button
    (the inspector records 2 s from this node's input). Silence at both ends
    is trimmed; up to 2.5 s is used.
*/
class SoundMatchNode final : public DetectorNode
{
public:
    SoundMatchNode();
    ~SoundMatchNode() override;

    const char* getTypeId() const noexcept override { return "trig_match"; }
    std::string getReadout() const override;
    std::vector<std::string> getTextPropertyIds() const override { return { "sound" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;
    enum Param { similarity, cooldown };

    /** Message thread. Uses `samples` (mono, any rate) as the reference.
        Returns "" or what went wrong ("too quiet"). */
    std::string setReference (const float* samples, int numSamples, double rate);
    /** Message thread. Loads the reference from a sound file. */
    std::string loadReference (const std::string& path);
    bool hasReference() const noexcept { return referenceFrames.load (std::memory_order_relaxed) > 0; }
    /** Reference length after trimming (frames of 10 ms). */
    int getReferenceFrames() const noexcept { return referenceFrames.load (std::memory_order_relaxed); }

    /** Message thread: record the next `seconds` (<= 3) of this node's input. */
    void startRecording (double seconds) noexcept;
    bool isRecording() const noexcept { return recState.load (std::memory_order_acquire) == 1; }
    /** Message thread: the finished recording at 16 kHz, then cleared (empty while still recording). */
    std::vector<float> takeRecording();

    /** Best similarity in the last half second (0..100; tests, readout). */
    float getRecentSimilarity() const noexcept { return recentSimilarity.load (std::memory_order_relaxed); }

    /** Similarity (0..100) for an average DTW cost. Exposed for tests. */
    static float similarityFromCost (float cost) noexcept;

protected:
    void prepareDetector (double sampleRate, int maxBlockSize) override;
    void resetDetector() noexcept override;
    void detect (const float* mono, int n, EventBuffer* out) noexcept override;

private:
    using Frame = dsp::MfccExtractor::Frame;
    struct Template
    {
        std::vector<Frame> frames;
        std::vector<std::uint8_t> quiet;   // pause between sounds (> 20 dB below the peak)
        std::uint64_t generation = 0;
    };
    static constexpr int kMaxFrames = 250;    // 2.5 s
    static constexpr int kHistory = 512;      // live frames kept (power of two)

    // Message thread ownership of templates; the audio thread uses `active`.
    std::mutex ownedLock;   // message thread only
    std::vector<std::unique_ptr<Template>> owned;
    std::uint64_t nextGeneration = 1;
    std::atomic<Template*> pending { nullptr };
    std::atomic<std::uint64_t> usedGeneration { 0 };
    std::atomic<int> referenceFrames { 0 };
    std::string soundPath;
    std::string lastError;
    void publish (std::unique_ptr<Template> t);

    // Audio thread.
    Template* active = nullptr;
    dsp::StreamResampler resampler;
    dsp::MfccExtractor mfcc;
    std::vector<float> resampled;
    std::vector<float> cost, prevCost;            // DTW column [template frame]
    std::vector<int> start, prevStart, len, prevLen;
    std::vector<unsigned char> activeRing;        // live frame t: above the noise floor?
    long long frameIndex = 0;
    float noiseFloor = 0.0f;   // live background level (log energy)
    Frame liveMean {};
    bool liveMeanReady = false;
    int framesSinceFire = 1 << 20;
    bool armed = true;
    float recentBest = 0.0f;
    int recentAge = 0;
    PulseGenerator pulse;

    // Recording (audio thread writes while recState == 1).
    std::vector<float> recBuffer;
    int recTarget = 0, recFill = 0;
    std::atomic<int> recState { 0 };   // 0 idle, 1 recording, 2 done

    std::atomic<float> recentSimilarity { 0.0f };
};

} // namespace vc
