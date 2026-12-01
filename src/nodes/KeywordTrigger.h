#pragma once

#include "nodes/TriggerNodes.h"
#include "dsp/StreamResampler.h"
#include "nodes/KeywordVerify.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vc {

namespace speech {
/** Folder with the US English speech model (acoustic model in "acoustic/"
    or "en-us/", and cmudict-en-us.dict). Set once at startup by the app
    (it unpacks the embedded model) or by tests. Thread-safe. */
void setModelDirectory (const std::string& dir);
std::string getModelDirectory();
/** Increments on every setModelDirectory() (nodes reload the model). */
std::atomic<int>& dirGeneration();
/** True when keyword spotting was compiled in (VC_ENABLE_SPEECH). */
bool isAvailable() noexcept;
/** Lowercase words, letters and apostrophes only, single spaces. */
std::string normalisePhrase (const std::string& phrase);
} // namespace speech

/**
    Keyword: fires when a word or short phrase is said (offline speech
    recognition, PocketSphinx keyword spotting; US English). D26.

    The audio thread only resamples to 16 kHz and copies into a lock-free
    ring. Recognition runs on the node's own worker thread (started on first
    prepare, stopped in the destructor), so it never loads the audio thread.
    A detection reaches the trigger output about 0.2-0.5 s after the word
    ends (the recogniser needs the end of the word).

    Longer, distinctive phrases work best ("activate shield" rather than
    "go"). Sensitivity trades missed words against false alarms. Every match
    of the recogniser is checked again (KeywordVerify: long enough, voiced,
    louder than the background), so breaths, noise and hum don't fire it.
*/
class KeywordTriggerNode final : public DetectorNode
{
public:
    KeywordTriggerNode();
    ~KeywordTriggerNode() override;

    const char* getTypeId() const noexcept override { return "trig_keyword"; }
    std::string getReadout() const override;
    std::vector<std::string> getTextPropertyIds() const override { return { "keyword" }; }
    void setTextProperty (const std::string& id, const std::string& value) override;
    std::string getTextProperty (const std::string& id) const override;
    enum Param { sensitivity, cooldown };

    enum class Status { noKeyword, loading, listening, modelMissing, unknownWord, failed, unavailable };
    Status getStatus() const noexcept { return (Status) status.load (std::memory_order_acquire); }
    /** Detections so far (tests). */
    int getDetections() const noexcept { return detections.load (std::memory_order_relaxed); }
    /** Matches that were turned down: near misses (score under the
        threshold), or the second check (KeywordVerify) said too short, not
        voiced or not louder than the background. */
    int getRejected() const noexcept { return rejected.load (std::memory_order_relaxed); }
    /** One match of the recogniser and what became of it (the inspector lists
        the recent ones, so the user can see WHY a word didn't fire). */
    struct Match
    {
        std::int64_t timeMs = 0;              // juce::Time::currentTimeMillis()
        speech::KeywordVerify::Verdict verdict = speech::KeywordVerify::Verdict::accepted;
        bool cooldown = false;                // accepted, but within Cooldown of the last fire
        double score = 0.0, threshold = 0.0;  // log10 (keyword / phone loop), needed
        speech::KeywordVerify::Details details;
    };
    static constexpr int kMaxMatches = 8;
    /** Newest last. */
    std::vector<Match> getRecentMatches() const;
    /** Plain-language line for one match ("Too short: 0.15 s, a word this
        long takes at least 0.27 s"). */
    static std::string describe (const Match& m);
    /** Tests: block until the worker has decoded everything queued so far (or timeout). */
    bool waitUntilIdle (int timeoutMs) const;

protected:
    void prepareDetector (double sampleRate, int maxBlockSize) override;
    void resetDetector() noexcept override;
    void detect (const float* mono, int n, EventBuffer* out) noexcept override;
    void parameterChanged (int index) noexcept override;

private:
    struct Ring
    {
        static constexpr int capacity = 1 << 16;   // ~4 s at 16 kHz
        std::unique_ptr<std::int16_t[]> data { new std::int16_t[capacity] };
        std::atomic<std::uint32_t> head { 0 }, tail { 0 };   // head: writer, tail: reader
    };

    void workerLoop();

    // Message thread.
    mutable std::mutex textLock;
    std::string keyword;          // as typed
    std::string problemWord;      // for Status::unknownWord
    std::atomic<int> configGeneration { 0 };

    // Shared.
    Ring ring;
    std::atomic<int> status { (int) Status::noKeyword };
    std::atomic<int> detections { 0 };
    std::atomic<int> rejected { 0 };
    std::atomic<bool> quit { false };
    std::atomic<bool> busy { false };
    std::atomic<std::uint32_t> dropped { 0 };
    mutable std::mutex matchLock;
    std::vector<Match> matches;   // newest last, at most kMaxMatches
    void addMatch (const Match& m);
    std::atomic<std::int64_t> lastFireMs { 0 };
    std::thread worker;

    // Audio thread.
    dsp::StreamResampler resampler;
    std::vector<float> resampled;
    int seenDetections = 0;
    PulseGenerator pulse;
};

} // namespace vc
