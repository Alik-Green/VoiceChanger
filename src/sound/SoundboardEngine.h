#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "core/LevelMeter.h"
#include "graph/SpscQueue.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace vc {

/** One soundboard pad as the user configured it (persisted in soundboard.json). */
struct PadSettings
{
    enum class Mode { restart, overlap, toggle };

    std::string id;              // "pad_<n>", stable
    juce::String name;
    juce::String file;           // absolute path of the source file
    float gainDb = 0.0f;         // -60 .. +12
    double trimStart = 0.0;      // seconds into the file (non-destructive)
    double trimEnd = 0.0;        // seconds; 0 = end of file
    double fadeIn = 0.0;         // seconds (a fixed 1 ms anti-click ramp is always applied)
    double fadeOut = 0.0;        // seconds before the (trimmed) end
    Mode mode = Mode::restart;
    bool loop = false;
    int colour = 0;              // index into the theme's pad palette (0..17)
    bool favorite = false;       // pinned in the Favorites row
    std::string icon;            // embedded icon id ("" = picked from the name, PadIcon.h)

    bool operator== (const PadSettings&) const = default;

    static juce::String modeId (Mode m);
    static Mode modeFromId (const juce::String& s);
};

/** Immutable decoded audio of a pad's file, at the FILE's rate (shared by renders). */
struct SourceClip
{
    double rate = 0.0;
    juce::AudioBuffer<float> audio;                // 2 channels (mono files duplicated)
    std::vector<std::pair<float, float>> peaks;    // min/max per bin, for waveform thumbnails
    double durationSeconds() const noexcept { return rate > 0.0 ? audio.getNumSamples() / rate : 0.0; }
};

/** A source converted to the DEVICE rate, the only form the audio thread plays. */
struct RenderedClip
{
    double rate = 0.0;
    juce::AudioBuffer<float> audio;
    std::atomic<int> activeVoices { 0 };           // audio thread counts its voices
};

/**
    The soundboard: pads, decoding, resampling and a fixed voice pool.

    Threads
      - Message thread: every public method except render().
      - Worker thread (owned): decodes files and converts them to the device
        rate with dsp::OfflineResampler. Files are never decoded or resampled
        on the audio thread, and a clip whose rate differs from the device
        rate is not played (it is converted first, then becomes playable).
      - Audio thread: render() only. REAL-TIME SAFE: commands arrive through
        a wait-free SPSC queue; no locks, allocation or I/O. Voices hold raw
        pointers to RenderedClips; a replaced clip is freed by tick() only once
        no voice uses it and every command that could reference it has been
        processed.

    Voice pool: kMaxVoices voices play at once. Starting one more fades the
    oldest out (5 ms) while the new one starts in a spare "fading" voice, so
    stealing never clicks.

    Persistence: soundboard.json, schemaVersion 1 (see toVar()).
*/
class SoundboardEngine
{
public:
    static constexpr int kMaxPads = 128;
    static constexpr int kMaxVoices = 32;
    static constexpr int kFadingVoices = 8;
    static constexpr double kMaxClipSeconds = 180.0;
    static constexpr std::int64_t kMaxFileBytes = 512LL * 1024 * 1024;
    static constexpr int kPeakBins = 512;
    static constexpr int schemaVersion = 1;

    enum class PadState { loading, ready, converting, missing, error };

    /** What the UI shows for a pad. */
    struct PadInfo
    {
        PadSettings settings;
        PadState state = PadState::loading;
        juce::String message;                       // error / missing reason
        std::shared_ptr<const SourceClip> source;   // null until decoded (peaks, duration)
        bool playing = false;
        float progress = -1.0f;                     // 0..1 of the newest voice, -1 = idle
    };

    SoundboardEngine();
    ~SoundboardEngine();

    SoundboardEngine (const SoundboardEngine&) = delete;
    SoundboardEngine& operator= (const SoundboardEngine&) = delete;

    /** Audio NOT running (device stopped / about to start), any thread: stops
        every voice and sets the rate the audio side plays at. The next tick()
        (message thread) converts clips at another rate in the background; they
        become playable when done. */
    void prepareAudio (double deviceRate) noexcept;
    /** prepareAudio() + tick(), message thread (tests). */
    void prepare (double deviceRate, int maxBlockSize);
    double getDeviceRate() const noexcept { return deviceRate; }

    /** Adds a pad for `file` (decoded in the background). Returns its id, or "" if full. */
    std::string addPad (const juce::File& file);
    /** Adds a pad with existing settings (load, undo). Returns false if full / duplicate id. */
    bool addPad (const PadSettings& settings);
    bool removePad (const std::string& id);
    /** Changes name, gain, trim, fades, mode, loop, colour. A new file reloads the pad.
        Gain applies immediately; trim / fades / mode apply to the next trigger. */
    bool updatePad (const PadSettings& settings);
    /** Moves a pad to another position (UI order). */
    bool movePad (const std::string& id, int newIndex);

    /** Plays a pad on `bus`. Bus 0 is the soundboard mix (the Soundboard node,
        or straight to the output when a graph has none); other buses are
        private to one Play Sound node, which renders them into its own output
        port (renderBus). A voice whose bus nobody renders for
        kStarveBlocks bus-0 blocks (its node was removed) is freed. */
    void play (const std::string& id, std::uint32_t bus = 0);
    /** Stops every voice of the pad, on every bus. */
    void stop (const std::string& id);
    void stopAll();

    std::vector<PadInfo> getPads() const;
    std::optional<PadInfo> getPad (const std::string& id) const;
    int getNumPads() const noexcept { return (int) pads.size(); }
    bool isAnyPlaying() const noexcept { return activeVoiceCount.load (std::memory_order_relaxed) > 0; }
    int getActiveVoiceCount() const noexcept { return activeVoiceCount.load (std::memory_order_relaxed); }

    /** Message thread, regularly (UI timer): picks up decode / convert results,
        frees retired clips. Returns true if any pad's state changed. */
    bool tick();

    /** Blocks until the worker is idle (tests, screenshots, --selftest). */
    bool waitUntilIdle (int timeoutMs);

    /** REAL-TIME CRITICAL. Renders and ADDS nothing: overwrites left/right with
        the soundboard mix for `n` samples. Returns false (and writes silence)
        when nothing is playing. */
    bool render (float* left, float* right, int n) noexcept { return renderBus (0, left, right, n); }
    /** REAL-TIME CRITICAL. As render(), for one bus only (see play()). Bus 0
        must be rendered once per device block (it also ages unrendered buses). */
    bool renderBus (std::uint32_t bus, float* left, float* right, int n) noexcept;
    /** New unique bus id (never 0), any thread. */
    static std::uint32_t newBusId() noexcept;
    static constexpr int kStarveBlocks = 64;

    /** Peak meter of the soundboard mix (fed by render()). */
    StereoLevelMeter& getMeter() noexcept { return meter; }

    juce::var toVar() const;
    /** Replaces all pads with those in `v` (schema already migrated). */
    void loadFromVar (const juce::var& v);
    bool saveToFile (const juce::File& f) const;
    void loadFromFile (const juce::File& f);
    static juce::File defaultFile();
    /** Increments whenever pads or their settings change (autosave check). */
    std::uint64_t getChangeCounter() const noexcept { return changeCounter; }

private:
    struct Pad
    {
        PadSettings settings;
        int slot = -1;                              // audio-side slot, stable while the pad exists
        PadState state = PadState::loading;
        juce::String message;
        std::shared_ptr<const SourceClip> source;
        std::shared_ptr<RenderedClip> rendered;
        std::uint64_t job = 0;                      // latest job id (stale results are dropped)
    };

    struct Command
    {
        enum class Type { play, stop, stopAll } type = Type::play;
        int slot = -1;
        RenderedClip* clip = nullptr;
        std::int64_t start = 0, end = 0;
        int fadeIn = 0, fadeOut = 0;
        bool loop = false;
        PadSettings::Mode mode = PadSettings::Mode::restart;
        std::uint32_t bus = 0;
    };

    struct Voice
    {
        RenderedClip* clip = nullptr;
        int slot = -1;
        std::int64_t pos = 0, start = 0, end = 0;
        int fadeIn = 0, fadeOut = 0;
        bool loop = false;
        bool stopping = false;
        int stopLeft = 0, stopLen = 1;
        std::uint32_t order = 0;
        std::uint32_t bus = 0;
        int starved = 0;                            // bus-0 blocks since this (bus != 0) voice was rendered
    };

    struct Job
    {
        std::uint64_t id = 0;
        std::string padId;
        juce::String file;                          // decode when non-empty
        std::shared_ptr<const SourceClip> source;   // else convert this
        double targetRate = 0.0;
    };

    struct Result
    {
        std::uint64_t id = 0;
        std::string padId;
        std::shared_ptr<const SourceClip> source;
        std::shared_ptr<RenderedClip> rendered;
        juce::String error;
        bool missing = false;
    };

    struct Retired
    {
        std::shared_ptr<RenderedClip> clip;
        std::uint64_t afterCommand = 0;
    };

    Pad* find (const std::string& id);
    const Pad* find (const std::string& id) const;
    int freeSlot() const;
    void queueLoad (Pad& p);
    void applyRateChange();
    void retire (std::shared_ptr<RenderedClip> clip);
    bool send (const Command& c);
    void workerLoop();
    Result runJob (const Job& j) const;
    static std::shared_ptr<SourceClip> decode (const juce::File& file, juce::String& error, bool& missing);
    static std::shared_ptr<RenderedClip> convert (const SourceClip& src, double rate);

    // Audio thread
    void handle (const Command& c) noexcept;
    void startVoice (const Command& c) noexcept;
    void beginStop (Voice& v, int fadeSamples) noexcept;
    void endVoice (Voice& v) noexcept;
    void processCommands() noexcept;

    std::vector<Pad> pads;                          // UI order
    double deviceRate = 48000.0;
    std::uint64_t nextJob = 1, changeCounter = 0;
    int nextPadNumber = 1;

    SpscQueue<Command, 512> commands;
    std::atomic<std::uint64_t> commandsSent { 0 }, commandsDone { 0 };
    std::vector<Retired> retired;

    std::array<Voice, kMaxVoices + kFadingVoices> voices {};
    std::uint32_t voiceOrder = 0;
    std::array<std::atomic<float>, kMaxPads> slotGain {};
    std::array<std::atomic<float>, kMaxPads> slotProgress {};
    std::array<std::atomic<int>, kMaxPads> slotVoices {};
    std::atomic<int> activeVoiceCount { 0 };
    std::atomic<double> renderRate { 48000.0 };
    StereoLevelMeter meter;

    // Worker
    std::thread worker;
    mutable std::mutex jobMutex;
    std::condition_variable jobCv;
    std::deque<Job> jobs;
    std::vector<Result> results;
    bool workerBusy = false, quit = false;
};

} // namespace vc
