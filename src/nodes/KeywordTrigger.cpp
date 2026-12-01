#include "KeywordTrigger.h"

#if VC_HAVE_POCKETSPHINX
 #include <pocketsphinx.h>
#endif

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>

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
    samplesSinceFire = 1 << 30;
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
    samplesSinceFire = std::min (samplesSinceFire + n, 1 << 30);
    const int d = detections.load (std::memory_order_acquire);
    if (d != seenDetections)
    {
        seenDetections = d;
        if (samplesSinceFire >= msToSamples (param (cooldown)))
        {
            pulse.fire (0, n, std::max (1, msToSamples (10.0f)), out);
            samplesSinceFire = 0;
        }
    }
    pulse.end (out);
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
            return "Listening for \"" + speech::normalisePhrase (keyword) + "\" (heard " + std::to_string (getDetections()) + ")";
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

double thresholdFor (float sensitivity)
{
    // 0 % -> 1e-5 (only very clear matches) ... 100 % -> 1e-50 (fires easily).
    return std::pow (10.0, -5.0 - 0.45 * (double) sensitivity);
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
                        for (auto word : juce::StringArray::fromTokens (juce::String (phrase), " ", ""))
                        {
                            char* pron = ps_lookup_word (decoder.get(), word.toRawUTF8());
                            if (pron == nullptr)
                            {
                                unknown = word.toStdString();
                                break;
                            }
                            std::free (pron);
                        }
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
                            ps_config_set_float (ps_get_config (decoder.get()), "kws_threshold",
                                                 thresholdFor (getParameter ("sensitivity")));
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
            if (! searching || decoder == nullptr)
                continue;
            ps_process_raw (decoder.get(), chunk.data(), (size_t) count, 0, 0);
            samplesInUtterance += count;
            int32 score = 0;
            const bool heard = ps_get_hyp (decoder.get(), &score) != nullptr;
            // Restart after a detection (clears it) and every 20 s (bounds memory).
            if (heard || samplesInUtterance > 16000LL * 20)
            {
                ps_end_utt (decoder.get());
                ps_start_utt (decoder.get());
                samplesInUtterance = 0;
                if (heard)
                    detections.fetch_add (1, std::memory_order_release);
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
