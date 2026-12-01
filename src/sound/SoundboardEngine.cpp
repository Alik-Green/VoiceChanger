#include "SoundboardEngine.h"

#include "core/SettingsStore.h"
#include "core/VersionedJson.h"
#include "dsp/OfflineResampler.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>

namespace vc {

namespace {

float dbToLinear (float db) noexcept
{
    return db <= -60.0f ? 0.0f : std::pow (10.0f, db / 20.0f);
}

} // namespace

juce::String PadSettings::modeId (Mode m)
{
    switch (m)
    {
        case Mode::overlap: return "overlap";
        case Mode::toggle:  return "toggle";
        case Mode::restart: break;
    }
    return "restart";
}

PadSettings::Mode PadSettings::modeFromId (const juce::String& s)
{
    if (s == "overlap") return Mode::overlap;
    if (s == "toggle")  return Mode::toggle;
    return Mode::restart;
}

//==============================================================================
SoundboardEngine::SoundboardEngine()
{
    for (int i = 0; i < kMaxPads; ++i)
    {
        slotGain[(size_t) i].store (1.0f);
        slotProgress[(size_t) i].store (-1.0f);
        slotVoices[(size_t) i].store (0);
    }
    worker = std::thread ([this] { workerLoop(); });
}

SoundboardEngine::~SoundboardEngine()
{
    {
        std::lock_guard<std::mutex> lock (jobMutex);
        quit = true;
        jobs.clear();
    }
    jobCv.notify_all();
    if (worker.joinable())
        worker.join();
}

juce::File SoundboardEngine::defaultFile()
{
    return SettingsStore::getAppDataDirectory().getChildFile ("soundboard.json");
}

//==============================================================================
void SoundboardEngine::prepareAudio (double rate) noexcept
{
    // The audio thread is not running: settle the queue and every voice here.
    Command c;
    std::uint64_t n = 0;
    while (commands.pop (c))
        ++n;
    commandsDone.fetch_add (n);
    for (auto& v : voices)
        if (v.clip != nullptr)
            endVoice (v);
    for (auto& p : slotProgress)
        p.store (-1.0f);
    renderRate.store (rate > 0.0 ? rate : 48000.0);
}

void SoundboardEngine::prepare (double rate, int)
{
    prepareAudio (rate);
    tick();
}

void SoundboardEngine::applyRateChange()
{
    deviceRate = renderRate.load();
    for (auto& p : pads)
    {
        if (p.rendered != nullptr && p.rendered->rate != deviceRate)
        {
            retire (std::move (p.rendered));
            p.rendered.reset();
        }
        if (p.source != nullptr && p.rendered == nullptr)
        {
            p.state = PadState::converting;
            p.job = nextJob++;
            {
                std::lock_guard<std::mutex> lock (jobMutex);
                jobs.push_back ({ p.job, p.settings.id, {}, p.source, deviceRate });
            }
            jobCv.notify_one();
        }
    }
}

//==============================================================================
SoundboardEngine::Pad* SoundboardEngine::find (const std::string& id)
{
    for (auto& p : pads)
        if (p.settings.id == id)
            return &p;
    return nullptr;
}

const SoundboardEngine::Pad* SoundboardEngine::find (const std::string& id) const
{
    for (auto& p : pads)
        if (p.settings.id == id)
            return &p;
    return nullptr;
}

int SoundboardEngine::freeSlot() const
{
    for (int s = 0; s < kMaxPads; ++s)
    {
        bool used = false;
        for (auto& p : pads)
            used = used || p.slot == s;
        // A slot whose voices are still fading out is not reused yet.
        if (! used && slotVoices[(size_t) s].load() == 0)
            return s;
    }
    return -1;
}

std::string SoundboardEngine::addPad (const juce::File& file)
{
    PadSettings s;
    s.id = "pad_" + std::to_string (nextPadNumber);
    s.name = file.getFileNameWithoutExtension();
    s.file = file.getFullPathName();
    s.colour = (int) pads.size() % 6;
    return addPad (s) ? s.id : std::string {};
}

bool SoundboardEngine::addPad (const PadSettings& settings)
{
    if ((int) pads.size() >= kMaxPads || settings.id.empty() || find (settings.id) != nullptr)
        return false;
    const int slot = freeSlot();
    if (slot < 0)
        return false;

    Pad p;
    p.settings = settings;
    p.settings.gainDb = juce::jlimit (-60.0f, 12.0f, p.settings.gainDb);
    p.slot = slot;
    slotGain[(size_t) slot].store (dbToLinear (p.settings.gainDb));

    // Keep "pad_<n>" ids unique across removals.
    if (settings.id.rfind ("pad_", 0) == 0)
        nextPadNumber = std::max (nextPadNumber, juce::String (settings.id.substr (4)).getIntValue() + 1);

    pads.push_back (std::move (p));
    queueLoad (pads.back());
    ++changeCounter;
    return true;
}

void SoundboardEngine::queueLoad (Pad& p)
{
    p.state = PadState::loading;
    p.message = {};
    p.job = nextJob++;
    {
        std::lock_guard<std::mutex> lock (jobMutex);
        jobs.push_back ({ p.job, p.settings.id, p.settings.file, nullptr, deviceRate });
    }
    jobCv.notify_one();
}

bool SoundboardEngine::removePad (const std::string& id)
{
    auto it = std::find_if (pads.begin(), pads.end(), [&] (const Pad& p) { return p.settings.id == id; });
    if (it == pads.end())
        return false;
    send ({ Command::Type::stop, it->slot });
    if (it->rendered != nullptr)
        retire (std::move (it->rendered));
    pads.erase (it);
    ++changeCounter;
    return true;
}

bool SoundboardEngine::updatePad (const PadSettings& s)
{
    auto* p = find (s.id);
    if (p == nullptr)
        return false;
    if (p->settings == s)
        return true;

    const bool newFile = p->settings.file != s.file;
    p->settings = s;
    p->settings.gainDb = juce::jlimit (-60.0f, 12.0f, s.gainDb);
    p->settings.trimStart = std::max (0.0, s.trimStart);
    p->settings.trimEnd = std::max (0.0, s.trimEnd);
    p->settings.fadeIn = juce::jlimit (0.0, 30.0, s.fadeIn);
    p->settings.fadeOut = juce::jlimit (0.0, 30.0, s.fadeOut);
    slotGain[(size_t) p->slot].store (dbToLinear (p->settings.gainDb));

    if (newFile)
    {
        send ({ Command::Type::stop, p->slot });
        if (p->rendered != nullptr)
            retire (std::move (p->rendered));
        p->rendered.reset();
        p->source.reset();
        queueLoad (*p);
    }
    ++changeCounter;
    return true;
}

bool SoundboardEngine::movePad (const std::string& id, int newIndex)
{
    auto it = std::find_if (pads.begin(), pads.end(), [&] (const Pad& p) { return p.settings.id == id; });
    if (it == pads.end())
        return false;
    Pad moved = std::move (*it);
    pads.erase (it);
    newIndex = juce::jlimit (0, (int) pads.size(), newIndex);
    pads.insert (pads.begin() + newIndex, std::move (moved));
    ++changeCounter;
    return true;
}

//==============================================================================
bool SoundboardEngine::send (const Command& c)
{
    if (! commands.push (c))
        return false;
    commandsSent.fetch_add (1);
    return true;
}

std::uint32_t SoundboardEngine::newBusId() noexcept
{
    static std::atomic<std::uint32_t> next { 1 };
    auto id = next.fetch_add (1, std::memory_order_relaxed);
    if (id == 0)   // wrapped (never in practice)
        id = next.fetch_add (1, std::memory_order_relaxed);
    return id;
}

void SoundboardEngine::play (const std::string& id, std::uint32_t bus)
{
    const auto* p = find (id);
    if (p == nullptr || p->state != PadState::ready || p->rendered == nullptr || p->rendered->rate != deviceRate)
        return;

    const auto& s = p->settings;
    const double rate = p->rendered->rate;
    const auto length = (std::int64_t) p->rendered->audio.getNumSamples();
    const auto start = juce::jlimit<std::int64_t> (0, length, (std::int64_t) std::llround (s.trimStart * rate));
    auto end = s.trimEnd > 0.0 ? (std::int64_t) std::llround (s.trimEnd * rate) : length;
    end = juce::jlimit<std::int64_t> (start, length, end);
    if (end - start < 16)
        return;

    const int minRamp = std::max (1, (int) std::lround (0.001 * rate));   // anti-click, always
    const auto half = (int) std::min<std::int64_t> ((end - start) / 2, std::numeric_limits<int>::max());

    Command c;
    c.type = Command::Type::play;
    c.slot = p->slot;
    c.clip = p->rendered.get();
    c.start = start;
    c.end = end;
    c.fadeIn = std::min (half, std::max (minRamp, (int) std::lround (s.fadeIn * rate)));
    c.fadeOut = std::min (half, std::max (minRamp, (int) std::lround (s.fadeOut * rate)));
    c.loop = s.loop;
    c.mode = s.mode;
    c.bus = bus;
    send (c);
}

void SoundboardEngine::stop (const std::string& id)
{
    if (const auto* p = find (id))
        send ({ Command::Type::stop, p->slot });
}

void SoundboardEngine::stopAll()
{
    send ({ Command::Type::stopAll });
}

//==============================================================================
std::vector<SoundboardEngine::PadInfo> SoundboardEngine::getPads() const
{
    std::vector<PadInfo> out;
    out.reserve (pads.size());
    for (auto& p : pads)
    {
        PadInfo i;
        i.settings = p.settings;
        i.state = p.state;
        i.message = p.message;
        i.source = p.source;
        i.playing = slotVoices[(size_t) p.slot].load (std::memory_order_relaxed) > 0;
        i.progress = slotProgress[(size_t) p.slot].load (std::memory_order_relaxed);
        out.push_back (std::move (i));
    }
    return out;
}

std::optional<SoundboardEngine::PadInfo> SoundboardEngine::getPad (const std::string& id) const
{
    for (auto& i : getPads())
        if (i.settings.id == id)
            return i;
    return std::nullopt;
}

void SoundboardEngine::retire (std::shared_ptr<RenderedClip> clip)
{
    if (clip != nullptr)
        retired.push_back ({ std::move (clip), commandsSent.load() });
}

bool SoundboardEngine::tick()
{
    bool changed = false;
    if (renderRate.load() != deviceRate)
    {
        applyRateChange();
        changed = true;
    }

    std::vector<Result> done;
    {
        std::lock_guard<std::mutex> lock (jobMutex);
        done.swap (results);
    }

    for (auto& r : done)
    {
        auto* p = find (r.padId);
        if (p == nullptr || p->job != r.id)
            continue;   // removed or superseded
        changed = true;

        if (r.source == nullptr)
        {
            p->state = r.missing ? PadState::missing : PadState::error;
            p->message = r.error;
            continue;
        }
        p->source = r.source;
        if (r.rendered != nullptr && r.rendered->rate == deviceRate)
        {
            if (p->rendered != nullptr)
                retire (std::move (p->rendered));
            p->rendered = std::move (r.rendered);
            p->state = PadState::ready;
            p->message = {};
        }
        else
        {
            // The device rate changed while this job ran: convert again.
            p->state = PadState::converting;
            p->job = nextJob++;
            {
                std::lock_guard<std::mutex> lock (jobMutex);
                jobs.push_back ({ p->job, p->settings.id, {}, p->source, deviceRate });
            }
            jobCv.notify_one();
        }
    }

    const auto doneCount = commandsDone.load();
    retired.erase (std::remove_if (retired.begin(), retired.end(), [doneCount] (const Retired& r)
                                   { return r.clip->activeVoices.load() == 0 && doneCount >= r.afterCommand; }),
                   retired.end());
    return changed;
}

bool SoundboardEngine::waitUntilIdle (int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    for (;;)
    {
        {
            std::lock_guard<std::mutex> lock (jobMutex);
            if (jobs.empty() && ! workerBusy)
                return true;
        }
        if (juce::Time::getMillisecondCounter() > end)
            return false;
        juce::Thread::sleep (5);
    }
}

//==============================================================================
void SoundboardEngine::workerLoop()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock<std::mutex> lock (jobMutex);
            jobCv.wait (lock, [this] { return quit || ! jobs.empty(); });
            if (quit)
                return;
            job = std::move (jobs.front());
            jobs.pop_front();
            workerBusy = true;
        }
        auto r = runJob (job);
        {
            std::lock_guard<std::mutex> lock (jobMutex);
            results.push_back (std::move (r));
            workerBusy = false;
        }
    }
}

SoundboardEngine::Result SoundboardEngine::runJob (const Job& j) const
{
    Result r;
    r.id = j.id;
    r.padId = j.padId;
    r.source = j.source;
    if (j.file.isNotEmpty())
        r.source = decode (juce::File (j.file), r.error, r.missing);
    if (r.source != nullptr)
        r.rendered = convert (*r.source, j.targetRate);
    return r;
}

std::shared_ptr<SourceClip> SoundboardEngine::decode (const juce::File& file, juce::String& error, bool& missing)
{
    missing = false;
    if (! juce::File::isAbsolutePath (file.getFullPathName()) || ! file.existsAsFile())
    {
        missing = true;
        error = "File not found. Choose it again (Relink).";
        return nullptr;
    }
    if (file.getSize() > kMaxFileBytes)
    {
        error = "File is too large (over 512 MB).";
        return nullptr;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Not a supported audio file (WAV, MP3, FLAC, OGG, AIFF).";
        return nullptr;
    }
    if (reader->sampleRate < 8000.0 || reader->sampleRate > 384000.0 || reader->numChannels == 0)
    {
        error = "Unsupported sample rate or channel count.";
        return nullptr;
    }
    const double seconds = (double) reader->lengthInSamples / reader->sampleRate;
    if (seconds > kMaxClipSeconds)
    {
        error = "Clip is longer than 3 minutes. Trim it in an editor first.";
        return nullptr;
    }
    if (reader->lengthInSamples < 1)
    {
        error = "The file contains no audio.";
        return nullptr;
    }

    auto clip = std::make_shared<SourceClip>();
    clip->rate = reader->sampleRate;
    const int n = (int) reader->lengthInSamples;
    clip->audio.setSize (2, n);
    clip->audio.clear();
    const bool stereo = reader->numChannels >= 2;
    reader->read (&clip->audio, 0, n, 0, true, stereo);
    if (! stereo)
        clip->audio.copyFrom (1, 0, clip->audio, 0, 0, n);

    // Waveform thumbnail: min / max of both channels per bin.
    clip->peaks.resize ((size_t) kPeakBins, { 0.0f, 0.0f });
    for (int b = 0; b < kPeakBins; ++b)
    {
        const int s0 = (int) ((std::int64_t) n * b / kPeakBins);
        const int s1 = std::max (s0 + 1, (int) ((std::int64_t) n * (b + 1) / kPeakBins));
        float lo = 0.0f, hi = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* d = clip->audio.getReadPointer (ch);
            for (int s = s0; s < std::min (s1, n); ++s)
            {
                lo = std::min (lo, d[s]);
                hi = std::max (hi, d[s]);
            }
        }
        clip->peaks[(size_t) b] = { lo, hi };
    }
    return clip;
}

std::shared_ptr<RenderedClip> SoundboardEngine::convert (const SourceClip& src, double rate)
{
    auto out = std::make_shared<RenderedClip>();
    out->rate = rate;
    const int n = src.audio.getNumSamples();
    if (src.rate == rate)
    {
        out->audio.makeCopyOf (src.audio);
        return out;
    }
    auto l = dsp::OfflineResampler::process (src.audio.getReadPointer (0), (size_t) n, src.rate, rate);
    auto r = dsp::OfflineResampler::process (src.audio.getReadPointer (1), (size_t) n, src.rate, rate);
    out->audio.setSize (2, (int) l.size());
    std::copy (l.begin(), l.end(), out->audio.getWritePointer (0));
    std::copy (r.begin(), r.end(), out->audio.getWritePointer (1));
    return out;
}

//==============================================================================
// Audio thread
//==============================================================================
void SoundboardEngine::endVoice (Voice& v) noexcept
{
    if (v.clip == nullptr)
        return;
    v.clip->activeVoices.fetch_sub (1, std::memory_order_acq_rel);
    slotVoices[(size_t) v.slot].fetch_sub (1, std::memory_order_relaxed);
    activeVoiceCount.fetch_sub (1, std::memory_order_relaxed);
    v.clip = nullptr;
    v.slot = -1;
}

void SoundboardEngine::beginStop (Voice& v, int fadeSamples) noexcept
{
    if (v.clip == nullptr || v.stopping)
        return;
    v.stopping = true;
    v.stopLen = v.stopLeft = std::max (1, fadeSamples);
}

void SoundboardEngine::startVoice (const Command& c) noexcept
{
    if (c.clip == nullptr || c.clip->rate != renderRate.load (std::memory_order_relaxed))
        return;

    const int stealFade = std::max (1, (int) (0.005 * c.clip->rate));
    int playing = 0;
    Voice* oldest = nullptr;
    for (auto& v : voices)
        if (v.clip != nullptr && ! v.stopping)
        {
            ++playing;
            if (oldest == nullptr || v.order < oldest->order)
                oldest = &v;
        }
    if (playing >= kMaxVoices && oldest != nullptr)
        beginStop (*oldest, stealFade);

    Voice* target = nullptr;
    for (auto& v : voices)
        if (v.clip == nullptr)
        {
            target = &v;
            break;
        }
    if (target == nullptr)
    {
        // Every voice (incl. the spare fading ones) is busy: cut the oldest fading one.
        for (auto& v : voices)
            if (target == nullptr || v.order < target->order)
                target = &v;
        endVoice (*target);
    }

    auto& v = *target;
    v.clip = c.clip;
    v.slot = c.slot;
    v.start = c.start;
    v.end = c.end;
    v.pos = c.start;
    v.fadeIn = c.fadeIn;
    v.fadeOut = c.fadeOut;
    v.loop = c.loop;
    v.stopping = false;
    v.order = ++voiceOrder;
    v.bus = c.bus;
    v.starved = 0;
    c.clip->activeVoices.fetch_add (1, std::memory_order_acq_rel);
    slotVoices[(size_t) c.slot].fetch_add (1, std::memory_order_relaxed);
    activeVoiceCount.fetch_add (1, std::memory_order_relaxed);
}

void SoundboardEngine::handle (const Command& c) noexcept
{
    const int fade = std::max (1, (int) (0.010 * renderRate.load (std::memory_order_relaxed)));
    switch (c.type)
    {
        case Command::Type::stopAll:
            for (auto& v : voices)
                beginStop (v, fade);
            break;

        case Command::Type::stop:
            for (auto& v : voices)
                if (v.clip != nullptr && v.slot == c.slot)
                    beginStop (v, fade);
            break;

        case Command::Type::play:
        {
            if (c.slot < 0 || c.slot >= kMaxPads)
                break;
            if (c.mode == PadSettings::Mode::toggle)
            {
                bool wasPlaying = false;
                for (auto& v : voices)
                    if (v.clip != nullptr && v.slot == c.slot && ! v.stopping)
                    {
                        beginStop (v, fade);
                        wasPlaying = true;
                    }
                if (wasPlaying)
                    break;
            }
            else if (c.mode == PadSettings::Mode::restart)
            {
                const int quick = std::max (1, (int) (0.005 * renderRate.load (std::memory_order_relaxed)));
                for (auto& v : voices)
                    if (v.clip != nullptr && v.slot == c.slot)
                        beginStop (v, quick);
            }
            startVoice (c);
            break;
        }
    }
}

void SoundboardEngine::processCommands() noexcept
{
    Command c;
    std::uint64_t n = 0;
    while (commands.pop (c))
    {
        handle (c);
        ++n;
    }
    if (n > 0)
        commandsDone.fetch_add (n, std::memory_order_release);
}

bool SoundboardEngine::renderBus (std::uint32_t bus, float* left, float* right, int n) noexcept
{
    // REAL-TIME CRITICAL
    processCommands();

    std::fill (left, left + n, 0.0f);
    std::fill (right, right + n, 0.0f);
    if (activeVoiceCount.load (std::memory_order_relaxed) == 0)
        return false;

    std::array<std::uint32_t, kMaxPads> newest {};
    bool any = false;
    for (auto& v : voices)
    {
        if (v.clip == nullptr)
            continue;
        if (v.bus != bus)
        {
            // Bus 0 runs once per block: a private bus nobody renders any
            // more (its Play Sound node was removed) is freed.
            if (bus == 0 && ++v.starved > kStarveBlocks)
                endVoice (v);
            continue;
        }
        v.starved = 0;
        any = true;
        const float* srcL = v.clip->audio.getReadPointer (0);
        const float* srcR = v.clip->audio.getReadPointer (1);
        const float gain = slotGain[(size_t) v.slot].load (std::memory_order_relaxed);
        const auto len = v.end - v.start;

        for (int i = 0; i < n; ++i)
        {
            if (v.pos >= v.end)
            {
                if (v.loop && ! v.stopping)
                    v.pos = v.start;
                else
                {
                    endVoice (v);
                    break;
                }
            }
            const auto rel = v.pos - v.start;
            float env = 1.0f;
            if (rel < v.fadeIn)
                env = (float) rel / (float) v.fadeIn;
            const auto toEnd = v.end - v.pos;
            if (! v.loop && toEnd < v.fadeOut)
                env = std::min (env, (float) toEnd / (float) v.fadeOut);
            if (v.stopping)
            {
                env *= (float) v.stopLeft / (float) v.stopLen;
                if (--v.stopLeft <= 0)
                {
                    endVoice (v);
                    break;
                }
            }
            const float g = gain * env;
            left[i] += srcL[v.pos] * g;
            right[i] += srcR[v.pos] * g;
            ++v.pos;
        }

        if (v.clip != nullptr && v.order >= newest[(size_t) v.slot])
        {
            newest[(size_t) v.slot] = v.order;
            slotProgress[(size_t) v.slot].store (len > 0 ? (float) (v.pos - v.start) / (float) len : 0.0f,
                                                  std::memory_order_relaxed);
        }
    }
    for (int s = 0; s < kMaxPads; ++s)
        if (newest[(size_t) s] == 0 && slotVoices[(size_t) s].load (std::memory_order_relaxed) == 0)
            slotProgress[(size_t) s].store (-1.0f, std::memory_order_relaxed);
    if (bus == 0)   // the meter shows the soundboard mix
    {
        const float* chans[] = { left, right };
        meter.pushBlock (chans, 2, n);
    }
    return any;
}

//==============================================================================
juce::var SoundboardEngine::toVar() const
{
    juce::Array<juce::var> list;
    for (auto& p : pads)
    {
        auto* o = new juce::DynamicObject();
        const auto& s = p.settings;
        o->setProperty ("id", juce::String (s.id));
        o->setProperty ("name", s.name);
        o->setProperty ("file", s.file);
        o->setProperty ("gainDb", s.gainDb);
        o->setProperty ("trimStart", s.trimStart);
        o->setProperty ("trimEnd", s.trimEnd);
        o->setProperty ("fadeIn", s.fadeIn);
        o->setProperty ("fadeOut", s.fadeOut);
        o->setProperty ("mode", PadSettings::modeId (s.mode));
        o->setProperty ("loop", s.loop);
        o->setProperty ("colour", s.colour);
        o->setProperty ("favorite", s.favorite);
        o->setProperty ("icon", juce::String (s.icon));
        list.add (juce::var (o));
    }
    auto* root = new juce::DynamicObject();
    root->setProperty ("pads", list);
    return juce::var (root);
}

void SoundboardEngine::loadFromVar (const juce::var& v)
{
    send ({ Command::Type::stopAll });
    for (auto& p : pads)
        if (p.rendered != nullptr)
            retire (std::move (p.rendered));
    pads.clear();

    if (auto* list = v.getProperty ("pads", {}).getArray())
    {
        for (auto& item : *list)
        {
            if (! item.isObject())
                continue;
            PadSettings s;
            s.id = item.getProperty ("id", "").toString().toStdString();
            s.name = item.getProperty ("name", "").toString().substring (0, 200);
            s.file = item.getProperty ("file", "").toString();
            s.gainDb = (float) (double) item.getProperty ("gainDb", 0.0);
            s.trimStart = std::max (0.0, (double) item.getProperty ("trimStart", 0.0));
            s.trimEnd = std::max (0.0, (double) item.getProperty ("trimEnd", 0.0));
            s.fadeIn = juce::jlimit (0.0, 30.0, (double) item.getProperty ("fadeIn", 0.0));
            s.fadeOut = juce::jlimit (0.0, 30.0, (double) item.getProperty ("fadeOut", 0.0));
            s.mode = PadSettings::modeFromId (item.getProperty ("mode", "restart").toString());
            s.loop = (bool) item.getProperty ("loop", false);
            s.colour = juce::jlimit (0, 63, (int) item.getProperty ("colour", 0));
            s.favorite = (bool) item.getProperty ("favorite", false);
            s.icon = item.getProperty ("icon", "").toString().substring (0, 64).toStdString();
            if (s.id.empty() || find (s.id) != nullptr)
                s.id = "pad_" + std::to_string (nextPadNumber);
            addPad (s);
        }
    }
    ++changeCounter;
}

bool SoundboardEngine::saveToFile (const juce::File& f) const
{
    return VersionedJsonFile (f, schemaVersion).save (toVar());
}

void SoundboardEngine::loadFromFile (const juce::File& f)
{
    const auto l = VersionedJsonFile (f, schemaVersion).load();
    if (l.valid)
        loadFromVar (l.data);
}

} // namespace vc
