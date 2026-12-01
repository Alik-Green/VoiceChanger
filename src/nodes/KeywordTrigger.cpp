#include "KeywordTrigger.h"
#include "KeywordVerify.h"

#if VC_HAVE_POCKETSPHINX
 #include <pocketsphinx.h>
#endif

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace vc {

namespace speech {
namespace {
std::mutex dirLock;
std::string& dirStorage()
{
    static std::string d;
    return d;
}
} // namespace

std::atomic<int>& dirGeneration()
{
    static std::atomic<int> g { 0 };
    return g;
}

void setModelDirectory (const std::string& dir)
{
    {
        std::lock_guard<std::mutex> l (dirLock);
        dirStorage() = dir;
    }
    dirGeneration().fetch_add (1, std::memory_order_acq_rel);   // running nodes pick it up
}

std::string getModelDirectory()
{
    std::lock_guard<std::mutex> l (dirLock);
    return dirStorage();
}

bool isAvailable() noexcept
{
#if VC_HAVE_POCKETSPHINX
    return true;
#else
    return false;
#endif
}

std::string normalisePhrase (const std::string& phrase)
{
    std::string out;
    bool space = false;
    for (unsigned char c : phrase)
    {
        if (std::isalpha (c) || c == '\'')
        {
            if (space && ! out.empty())
                out += ' ';
            space = false;
            out += (char) std::tolower (c);
        }
        else
        {
            space = true;
        }
    }
    return out.substr (0, 60);
}
} // namespace speech

//==============================================================================
KeywordTriggerNode::KeywordTriggerNode()
{
    addParameter (ParamDescriptor::number ("sensitivity", "Sensitivity", 0.0f, 100.0f, 50.0f, 1.0f, "%"));
    addParameter (ParamDescriptor::number ("cooldown_ms", "Cooldown", 100.0f, 10000.0f, 1000.0f, 1.0f, "ms").withCentre (2000.0f));
    if (! speech::isAvailable())
        status.store ((int) Status::unavailable);
}

KeywordTriggerNode::~KeywordTriggerNode()
{
    quit.store (true, std::memory_order_release);
    if (worker.joinable())
        worker.join();
}

void KeywordTriggerNode::prepareDetector (double sr, int maxBlockSize)
{
    resampler.prepare (sr, 16000.0, maxBlockSize);
    resampled.assign ((size_t) resampler.maxOutputFor (maxBlockSize) + 8, 0.0f);
    if (speech::isAvailable() && ! worker.joinable())
        worker = std::thread ([this] { workerLoop(); });
}

void KeywordTriggerNode::resetDetector() noexcept
{
    resampler.reset();
    pulse.reset();
    seenDetections = detections.load (std::memory_order_relaxed);
}

void KeywordTriggerNode::parameterChanged (int index) noexcept
{
    if (index == sensitivity)
        configGeneration.fetch_add (1, std::memory_order_release);
}

void KeywordTriggerNode::setTextProperty (const std::string& id, const std::string& value)
{
    if (id != "keyword")
        return;
    {
        std::lock_guard<std::mutex> l (textLock);
        if (value == keyword)
            return;
        keyword = value;
    }
    configGeneration.fetch_add (1, std::memory_order_release);
}

std::string KeywordTriggerNode::getTextProperty (const std::string& id) const
{
    if (id != "keyword")
        return {};
    std::lock_guard<std::mutex> l (textLock);
    return keyword;
}

void KeywordTriggerNode::detect (const float* x, int n, EventBuffer* out) noexcept
{
    // REAL-TIME CRITICAL: resample, convert, queue. No recognition here.
    const int m = resampler.process (x, n, resampled.data(), (int) resampled.size());
    const auto head = ring.head.load (std::memory_order_relaxed);
    const auto tail = ring.tail.load (std::memory_order_acquire);
    const int space = Ring::capacity - (int) (head - tail);
    const int take = std::min (m, space);
    for (int i = 0; i < take; ++i)
    {
        const float v = std::clamp (resampled[(size_t) i], -1.0f, 1.0f) * 32767.0f;
        ring.data[(head + (std::uint32_t) i) & (Ring::capacity - 1)] = (std::int16_t) std::lrint (v);
    }
    ring.head.store (head + (std::uint32_t) take, std::memory_order_release);
    if (take < m)
        dropped.fetch_add ((std::uint32_t) (m - take), std::memory_order_relaxed);

    pulse.begin (n);
    // Cooldown is applied by the worker (it knows where each word ended).
    const int d = detections.load (std::memory_order_acquire);
    if (d != seenDetections)
    {
        seenDetections = d;
        pulse.fire (0, n, std::max (1, msToSamples (10.0f)), out);
    }
    pulse.end (out);
}

void KeywordTriggerNode::addMatch (const Match& m)
{
    std::lock_guard<std::mutex> l (matchLock);
    if ((int) matches.size() >= kMaxMatches)
        matches.erase (matches.begin());
    matches.push_back (m);
}

std::vector<KeywordTriggerNode::Match> KeywordTriggerNode::getRecentMatches() const
{
    std::lock_guard<std::mutex> l (matchLock);
    return matches;
}

std::string KeywordTriggerNode::describe (const Match& m)
{
    using V = speech::KeywordVerify::Verdict;
    const auto& d = m.details;
    auto num = [] (double v, int decimals) { return juce::String (v, decimals).toStdString(); };
    auto score = [&] { return "score " + std::string (m.score >= 0.0 ? "+" : "") + num (m.score, 0); };
    switch (m.verdict)
    {
        case V::accepted:
            if (m.cooldown)
                return "Ignored: heard again within the Cooldown (" + score() + ")";
            return "Fired: " + score() + ", " + num (d.seconds, 2) + " s, " + num (d.voiced * 100.0, 0) + " % voiced, "
                 + num (d.loudestDb - d.floorDb, 0) + " dB above the background";
        case V::lowScore:
            return "Not sure enough: " + score() + ", needs " + std::string (m.threshold >= 0.0 ? "+" : "")
                 + num (m.threshold, 0) + " (raise Sensitivity, or say it more clearly)";
        case V::tooShort:
            return "Too short: " + num (d.seconds, 2) + " s, the word takes at least " + num (d.minSeconds, 2)
                 + " s (a click or the start of a word)";
        case V::tooQuiet:
            if (d.loudestDb < speech::KeywordVerify::kMinLevelDb)
                return "Too quiet: " + num (d.loudestDb, 0) + " dB (needs " + num (speech::KeywordVerify::kMinLevelDb, 0)
                     + " dB; check the mic level)";
            return "Not louder than the background: " + num (d.loudestDb - d.floorDb, 0) + " dB above it, needs "
                 + num (speech::KeywordVerify::kMinAboveFloorDb, 0) + " dB (noise, music or a fan behind you?)";
        case V::notVoiced:
            return "Not voice-like: " + num (d.voiced * 100.0, 0) + " % voiced, needs " + num (d.minVoiced * 100.0, 0)
                 + " % (breath, rustle or keys)";
    }
    return {};
}

bool KeywordTriggerNode::waitUntilIdle (int timeoutMs) const
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds (timeoutMs);
    while (std::chrono::steady_clock::now() < end)
    {
        const auto st = getStatus();
        const bool settled = st != Status::loading;
        if (settled && ! busy.load (std::memory_order_acquire)
            && ring.head.load (std::memory_order_acquire) == ring.tail.load (std::memory_order_acquire))
            return true;
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
    }
    return false;
}

std::string KeywordTriggerNode::getReadout() const
{
    switch (getStatus())
    {
        case Status::noKeyword:    return "Type the word or phrase to listen for";
        case Status::loading:      return "Loading the speech model...";
        case Status::listening:
        {
            std::lock_guard<std::mutex> l (textLock);
            const int ignored = getRejected();
            return "Listening for \"" + speech::normalisePhrase (keyword) + "\" (heard " + std::to_string (getDetections())
                 + (ignored > 0 ? ", turned down " + std::to_string (ignored) : std::string()) + ")";
        }
        case Status::modelMissing: return "The speech model is missing (reinstall the app)";
        case Status::unknownWord:
        {
            std::lock_guard<std::mutex> l (textLock);
            return "\"" + problemWord + "\" isn't in the English dictionary - try another spelling or word";
        }
        case Status::failed:       return "Speech recognition couldn't start";
        case Status::unavailable:  return "Keyword detection isn't included in this build";
    }
    return {};
}

//==============================================================================
#if VC_HAVE_POCKETSPHINX
namespace {
struct DecoderDeleter { void operator() (ps_decoder_t* d) const { ps_free (d); } };
using Decoder = std::unique_ptr<ps_decoder_t, DecoderDeleter>;

juce::File findAcousticModel (const juce::File& dir)
{
    for (auto name : { "acoustic", "en-us" })
        if (dir.getChildFile (name).getChildFile ("mdef").existsAsFile())
            return dir.getChildFile (name);
    return {};
}

/** How far (log10) under the Sensitivity threshold a match is still shown as a near miss. */
constexpr double kNearMiss = 8.0;

double thresholdFor (float sensitivity)
{
    // log10 (keyword / phone loop): 0 % -> 1e+20 (only very clear matches),
    // 50 % -> 1e-5, 100 % -> 1e-30. (Before 0.4.0: 1e-5 ... 1e-50, which let
    // short words such as "hello" match breaths and noise.)
    return std::pow (10.0, speech::KeywordVerify::log10ThresholdFor ((double) sensitivity));
}

/** The keyword search's score units (see kws_search.c): log-ratio in logmath
    units >> SENSCR_SHIFT, offset by KWS_MAX. */
double scoreToLog10 (ps_decoder_t* d, int32 prob)
{
    return (prob + 1500.0) * 1024.0 * std::log10 (logmath_get_base (ps_get_logmath (d)));
}
} // namespace
#endif

void KeywordTriggerNode::workerLoop()
{
#if VC_HAVE_POCKETSPHINX
    static std::once_flag quiet;
    std::call_once (quiet, [] { err_set_loglevel (ERR_FATAL); });

    Decoder decoder;
    int builtGeneration = -1, builtDirGeneration = -1;
    std::string modelDirUsed;
    bool searching = false;
    long long samplesInUtterance = 0;
    std::vector<std::int16_t> chunk (1600);
    // Recent audio for the second check (KeywordVerify), by absolute position.
    constexpr int historySize = 1 << 16;   // ~4 s
    std::vector<std::int16_t> history ((size_t) historySize), segment ((size_t) historySize);
    long long total = 0, utteranceStart = 0;
    int phones = 1;
    speech::KeywordVerify::Floor floor;
    struct Checked { int sf, ef; int32 prob; };
    std::vector<Checked> checked;
    checked.reserve (256);
    long long lastFireAt = -1;   // 16 kHz position of the last accepted word's end

    auto setStatus = [this] (Status s) { status.store ((int) s, std::memory_order_release); };

    while (! quit.load (std::memory_order_acquire))
    {
        const int gen = configGeneration.load (std::memory_order_acquire);
        const int dirGen = speech::dirGeneration().load (std::memory_order_acquire);
        if (gen != builtGeneration || dirGen != builtDirGeneration)
        {
            busy.store (true, std::memory_order_release);
            builtGeneration = gen;
            builtDirGeneration = dirGen;
            if (decoder != nullptr && searching)
                ps_end_utt (decoder.get());
            searching = false;
            std::string phrase;
            {
                std::lock_guard<std::mutex> l (textLock);
                phrase = speech::normalisePhrase (keyword);
            }
            if (phrase.empty())
            {
                setStatus (Status::noKeyword);
            }
            else
            {
                const auto dirName = speech::getModelDirectory();
                const juce::File dir (juce::String::fromUTF8 (dirName.c_str()));
                const auto hmm = findAcousticModel (dir);
                const auto dict = dir.getChildFile ("cmudict-en-us.dict");
                if (dirName.empty() || hmm == juce::File() || ! dict.existsAsFile())
                {
                    decoder.reset();
                    setStatus (Status::modelMissing);
                }
                else
                {
                    if (decoder == nullptr || modelDirUsed != dirName)
                    {
                        setStatus (Status::loading);
                        decoder.reset();
                        ps_config_t* config = ps_config_init (nullptr);
                        ps_config_set_str (config, "hmm", hmm.getFullPathName().toRawUTF8());
                        ps_config_set_str (config, "dict", dict.getFullPathName().toRawUTF8());
                        ps_config_set_int (config, "samprate", 16000);
                        decoder.reset (ps_init (config));
                        ps_config_free (config);   // the decoder keeps its own reference
                        modelDirUsed = dirName;
                    }
                    if (decoder == nullptr)
                    {
                        setStatus (Status::failed);
                    }
                    else
                    {
                        std::string unknown;
                        phones = 0;
                        for (auto word : juce::StringArray::fromTokens (juce::String (phrase), " ", ""))
                        {
                            char* pron = ps_lookup_word (decoder.get(), word.toRawUTF8());
                            if (pron == nullptr)
                            {
                                unknown = word.toStdString();
                                break;
                            }
                            phones += juce::StringArray::fromTokens (juce::String (pron), " ", "").size();
                            std::free (pron);
                        }
                        phones = std::max (1, phones);
                        if (! unknown.empty())
                        {
                            {
                                std::lock_guard<std::mutex> l (textLock);
                                problemWord = unknown;
                            }
                            setStatus (Status::unknownWord);
                        }
                        else
                        {
                            // The decoder listens kNearMiss (log10) more leniently than
                            // Sensitivity; the worker applies the real threshold, so near
                            // misses can be shown ("not sure enough").
                            ps_config_set_float (ps_get_config (decoder.get()), "kws_threshold",
                                                 thresholdFor (getParameter ("sensitivity")) * std::pow (10.0, -kNearMiss));
                            if (ps_add_keyphrase (decoder.get(), "kw", phrase.c_str()) < 0
                                || ps_activate_search (decoder.get(), "kw") < 0
                                || ps_start_utt (decoder.get()) < 0)
                            {
                                setStatus (Status::failed);
                            }
                            else
                            {
                                searching = true;
                                samplesInUtterance = 0;
                                utteranceStart = total;
                                checked.clear();
                                setStatus (Status::listening);
                            }
                        }
                    }
                }
            }
        }

        // Drain the ring (always, so it never fills while idle).
        const auto head = ring.head.load (std::memory_order_acquire);
        auto tail = ring.tail.load (std::memory_order_relaxed);
        if (head == tail)
        {
            busy.store (false, std::memory_order_release);
            std::this_thread::sleep_for (std::chrono::milliseconds (15));
            continue;
        }
        busy.store (true, std::memory_order_release);
        while (tail != head && ! quit.load (std::memory_order_relaxed))
        {
            const int count = (int) std::min<std::uint32_t> (head - tail, (std::uint32_t) chunk.size());
            for (int i = 0; i < count; ++i)
                chunk[(size_t) i] = ring.data[(tail + (std::uint32_t) i) & (Ring::capacity - 1)];
            tail += (std::uint32_t) count;
            ring.tail.store (tail, std::memory_order_release);
            for (int i = 0; i < count; ++i)
                history[(size_t) ((total + i) & (historySize - 1))] = chunk[(size_t) i];
            total += count;
            floor.push (chunk.data(), count);
            if (! searching || decoder == nullptr)
                continue;
            ps_process_raw (decoder.get(), chunk.data(), (size_t) count, 0, 0);
            samplesInUtterance += count;
            int32 score = 0;
            const bool heard = ps_get_hyp (decoder.get(), &score) != nullptr;
            bool accepted = false;
            if (heard)
            {
                // Every match the decoder reports (it listens a little more
                // leniently than Sensitivity, so near misses can be shown) gets
                // the score and the second check. A match that is turned down
                // does NOT restart the decoder: an early, too-short match of
                // the start of the word is replaced by the full word a moment
                // later (the decoder keeps the better of overlapping matches),
                // and that one is checked again. (Before 0.5.0 the decoder
                // restarted after every match, so a rejected early match could
                // swallow the word itself: "worked once, then not".)
                const double threshold = speech::KeywordVerify::log10ThresholdFor ((double) getParameter ("sensitivity"));
                for (ps_seg_t* seg = ps_seg_iter (decoder.get()); seg != nullptr; seg = ps_seg_next (seg))
                {
                    int sf = 0, ef = 0;
                    ps_seg_frames (seg, &sf, &ef);
                    int32 a = 0, l = 0, b = 0;
                    const int32 prob = ps_seg_prob (seg, &a, &l, &b);
                    const bool seen = std::any_of (checked.begin(), checked.end(), [&] (const Checked& c)
                                                   { return c.sf == sf && c.ef == ef && c.prob == prob; });
                    if (seen || accepted)
                        continue;
                    if (checked.size() < 256)
                        checked.push_back ({ sf, ef, prob });
                    Match m;
                    m.timeMs = juce::Time::currentTimeMillis();
                    m.score = scoreToLog10 (decoder.get(), prob);
                    m.threshold = threshold;
                    const long long s0 = std::max ({ utteranceStart + sf * 160LL, total - historySize, 0LL });
                    const long long s1 = std::min (utteranceStart + (ef + 1) * 160LL, total);
                    if (s1 <= s0)
                        continue;
                    const int len = (int) (s1 - s0);
                    for (int i = 0; i < len; ++i)
                        segment[(size_t) i] = history[(size_t) ((s0 + i) & (historySize - 1))];
                    m.verdict = speech::KeywordVerify::check (segment.data(), len, phones, floor.db(), m.score, &m.details);
                    if (m.score < threshold)
                    {
                        m.verdict = speech::KeywordVerify::Verdict::lowScore;
                        if (m.score < threshold - kNearMiss)
                            continue;   // not even close: not worth showing
                    }
                    if (m.verdict == speech::KeywordVerify::Verdict::accepted)
                    {
                        const auto cooldownSamples = (long long) (getParameter ("cooldown_ms") * 16.0f);
                        if (lastFireAt >= 0 && s1 - lastFireAt < cooldownSamples)
                        {
                            m.cooldown = true;   // the same word again, too soon
                        }
                        else
                        {
                            accepted = true;
                            lastFireAt = s1;
                        }
                    }
                    else
                    {
                        rejected.fetch_add (1, std::memory_order_release);
                    }
                    addMatch (m);
                }
            }
            if (accepted)
                detections.fetch_add (1, std::memory_order_release);
            // Restart after an accepted word (clears it) and every 20 s (bounds memory).
            if (accepted || samplesInUtterance > 16000LL * 20)
            {
                ps_end_utt (decoder.get());
                ps_start_utt (decoder.get());
                samplesInUtterance = 0;
                utteranceStart = total;
                checked.clear();
            }
        }
        if (ring.head.load (std::memory_order_acquire) == tail)
            busy.store (false, std::memory_order_release);
    }
    if (decoder != nullptr && searching)
        ps_end_utt (decoder.get());
#endif
}

} // namespace vc
