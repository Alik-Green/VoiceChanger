// Soundboard: offline resampling, decoding, voices, real-time safety, persistence.

#include "TestHarness.h"
#include "AllocationGuard.h"

#include "dsp/OfflineResampler.h"
#include "graph/GraphRuntime.h"
#include "graph/VoiceChain.h"
#include "graph/SharedBlock.h"
#include "nodes/ActionNodes.h"
#include "nodes/BasicNodes.h"
#include "nodes/TriggerNodes.h"
#include "sound/PadIcon.h"
#include "sound/SoundboardEngine.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>

using namespace vc;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct TempDir
{
    juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("vc_sb_test_" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    TempDir() { dir.createDirectory(); }
    ~TempDir() { dir.deleteRecursively(); }
};

/** Writes `samples` (per channel) with the given JUCE format. */
bool writeFile (const juce::File& f, juce::AudioFormat& format, const juce::AudioBuffer<float>& audio, double rate, int bits = 24)
{
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> stream (f.createOutputStream().release());
    if (stream == nullptr)
        return false;
    const int quality = format.getQualityOptions().isEmpty() ? 0 : format.getQualityOptions().size() - 1;
    const auto options = juce::AudioFormatWriterOptions {}
                             .withSampleRate (rate)
                             .withNumChannels (audio.getNumChannels())
                             .withBitsPerSample (bits)
                             .withQualityOptionIndex (quality)
                             .withSampleFormat (bits == 32 && dynamic_cast<juce::WavAudioFormat*> (&format) != nullptr
                                                    ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                    : juce::AudioFormatWriterOptions::SampleFormat::integral);
    auto writer = format.createWriterFor (stream, options);
    if (writer == nullptr)
        return false;
    return writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
}

juce::AudioBuffer<float> sine (int channels, int n, double freq, double rate, float amp = 0.5f)
{
    juce::AudioBuffer<float> b (channels, n);
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < n; ++i)
            b.setSample (c, i, amp * (float) std::sin (2.0 * kPi * freq * i / rate + c * 0.3));
    return b;
}

/** Renders `blocks` x `bs` samples, returns left then right concatenated per call. */
struct Capture
{
    std::vector<float> l, r;
    void run (SoundboardEngine& sb, int samples, int bs = 256)
    {
        std::vector<float> bl ((size_t) bs), br ((size_t) bs);
        for (int done = 0; done < samples; done += bs)
        {
            const int n = std::min (bs, samples - done);
            sb.render (bl.data(), br.data(), n);
            l.insert (l.end(), bl.begin(), bl.begin() + n);
            r.insert (r.end(), br.begin(), br.begin() + n);
        }
    }
    float maxStep() const
    {
        float m = 0.0f;
        for (size_t i = 1; i < l.size(); ++i)
            m = std::max (m, std::abs (l[i] - l[i - 1]));
        return m;
    }
};

double rms (const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) v[i] * v[i];
    return std::sqrt (s / (double) std::max<size_t> (1, to - from));
}

/** Loads one pad from a WAV written at `fileRate`, device at `deviceRate`. */
std::string loadPad (SoundboardEngine& sb, const juce::File& f)
{
    const auto id = sb.addPad (f);
    CHECK (sb.waitUntilIdle (20000));
    sb.tick();
    return id;
}

} // namespace

//==============================================================================
TEST (offline_resampler_keeps_tones_and_rejects_aliases)
{
    // Equal rates: bit-exact copy.
    std::vector<float> x (1000);
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = (float) std::sin ((double) i * 0.1);
    CHECK (dsp::OfflineResampler::process (x.data(), x.size(), 48000, 48000) == x);

    // 1 kHz at 44.1 kHz -> 48 kHz: same frequency (zero crossings) and level.
    const int n = 44100;
    std::vector<float> s ((size_t) n);
    for (int i = 0; i < n; ++i)
        s[(size_t) i] = 0.5f * (float) std::sin (2.0 * kPi * 1000.0 * i / 44100.0);
    auto up = dsp::OfflineResampler::process (s.data(), s.size(), 44100, 48000);
    CHECK_EQ ((int) up.size(), 48000);
    int crossings = 0;
    for (size_t i = 2000; i < 46000; ++i)
        crossings += (up[i - 1] < 0.0f) != (up[i] < 0.0f) ? 1 : 0;
    CHECK_NEAR (crossings, 2 * 1000.0 * 44000 / 48000.0, 3);
    CHECK_NEAR (rms (up, 2000, 46000), 0.5 / std::sqrt (2.0), 0.002);

    // 30 kHz at 96 kHz -> 48 kHz is above the new Nyquist: it must be removed, not folded to 18 kHz.
    std::vector<float> hi (96000);
    for (size_t i = 0; i < hi.size(); ++i)
        hi[i] = 0.5f * (float) std::sin (2.0 * kPi * 30000.0 * (double) i / 96000.0);
    auto down = dsp::OfflineResampler::process (hi.data(), hi.size(), 96000, 48000);
    const double leak = rms (down, 2000, down.size() - 2000);
    std::printf ("    30 kHz tone after 96k -> 48k: %.1f dB\n", 20.0 * std::log10 (leak / (0.5 / std::sqrt (2.0)) + 1e-12));
    CHECK (leak < 0.5 / std::sqrt (2.0) * 1e-4);   // below -80 dB

    // An in-band tone survives downsampling at full level.
    for (size_t i = 0; i < hi.size(); ++i)
        hi[i] = 0.5f * (float) std::sin (2.0 * kPi * 5000.0 * (double) i / 96000.0);
    down = dsp::OfflineResampler::process (hi.data(), hi.size(), 96000, 48000);
    CHECK_NEAR (rms (down, 2000, down.size() - 2000), 0.5 / std::sqrt (2.0), 0.002);
}

TEST (soundboard_decodes_wav_flac_ogg_aiff_and_reports_bad_files)
{
    TempDir tmp;
    SoundboardEngine sb;
    sb.prepare (48000.0, 512);

    juce::WavAudioFormat wav;
    juce::FlacAudioFormat flac;
    juce::AiffAudioFormat aiff;
    const auto tone = sine (1, 24000, 440.0, 48000.0);   // mono, 0.5 s
    CHECK (writeFile (tmp.dir.getChildFile ("a.wav"), wav, tone, 48000.0));
    CHECK (writeFile (tmp.dir.getChildFile ("a.flac"), flac, tone, 48000.0));
    // OGG comes from a committed fixture (the same 0.5 s 440 Hz tone at 0.5, encoded
    // with libsndfile): libvorbis's ENCODER trips UBSan (psy.c index out of
    // bounds) in the sanitizer build. Only decoding is app code.
    CHECK (juce::File (VC_TEST_FIXTURES_DIR).getChildFile ("tone440_mono_48k.ogg").copyFileTo (tmp.dir.getChildFile ("a.ogg")));
    CHECK (writeFile (tmp.dir.getChildFile ("a.aiff"), aiff, tone, 48000.0));
    tmp.dir.getChildFile ("not_audio.wav").replaceWithText ("hello");

    for (auto name : { "a.wav", "a.flac", "a.ogg", "a.aiff" })
    {
        const auto id = sb.addPad (tmp.dir.getChildFile (name));
        CHECK (! id.empty());
    }
    sb.addPad (tmp.dir.getChildFile ("not_audio.wav"));
    sb.addPad (tmp.dir.getChildFile ("gone.wav"));
    CHECK (sb.waitUntilIdle (20000));
    sb.tick();

    const auto pads = sb.getPads();
    CHECK_EQ ((int) pads.size(), 6);
    for (int i = 0; i < 4; ++i)
    {
        CHECK (pads[(size_t) i].state == SoundboardEngine::PadState::ready);
        CHECK (pads[(size_t) i].source != nullptr);
        if (pads[(size_t) i].source == nullptr)
            continue;
        const auto& src = *pads[(size_t) i].source;
        CHECK_NEAR (src.durationSeconds(), 0.5, 0.01);   // OGG may pad a little
        CHECK_EQ ((int) src.peaks.size(), SoundboardEngine::kPeakBins);
        // Mono is duplicated to both channels.
        CHECK_NEAR (src.audio.getSample (1, 1000), src.audio.getSample (0, 1000), 1e-6);
        // A bin (46 samples) is shorter than a 440 Hz period: look across a few.
        float lo = 0.0f, hi = 0.0f;
        for (int bin = 100; bin < 106; ++bin)
        {
            lo = std::min (lo, src.peaks[(size_t) bin].first);
            hi = std::max (hi, src.peaks[(size_t) bin].second);
        }
        CHECK (hi > 0.45f && lo < -0.45f);
    }
    CHECK (pads[4].state == SoundboardEngine::PadState::error);
    CHECK (pads[5].state == SoundboardEngine::PadState::missing);
    CHECK (pads[5].message.contains ("not found"));
}

TEST (soundboard_rejects_clips_longer_than_the_limit)
{
    TempDir tmp;
    SoundboardEngine sb;
    sb.prepare (8000.0, 512);
    juce::WavAudioFormat wav;
    juce::AudioBuffer<float> longClip (1, (int) (8000 * (SoundboardEngine::kMaxClipSeconds + 1)));
    longClip.clear();
    CHECK (writeFile (tmp.dir.getChildFile ("long.wav"), wav, longClip, 8000.0, 16));
    loadPad (sb, tmp.dir.getChildFile ("long.wav"));
    const auto pads = sb.getPads();
    CHECK (pads[0].state == SoundboardEngine::PadState::error);
    CHECK (pads[0].message.contains ("3 minutes"));
}

TEST (soundboard_plays_the_exact_samples_with_trim_fades_and_gain)
{
    TempDir tmp;
    SoundboardEngine sb;
    sb.prepare (48000.0, 512);
    juce::WavAudioFormat wav;
    const auto tone = sine (2, 48000, 300.0, 48000.0);
    CHECK (writeFile (tmp.dir.getChildFile ("t.wav"), wav, tone, 48000.0, 32));
    const auto id = loadPad (sb, tmp.dir.getChildFile ("t.wav"));
    const auto src = sb.getPad (id)->source;
    CHECK (src != nullptr);
    if (src == nullptr)
        return;

    // Untrimmed: after the 1 ms anti-click ramp the output equals the file.
    sb.play (id);
    Capture a;
    a.run (sb, 50000);
    for (int i = 100; i < 47900; i += 997)
        CHECK_NEAR (a.l[(size_t) i], src->audio.getSample (0, i), 1e-6);
    CHECK_NEAR (a.l[0], 0.0, 1e-6);                     // ramp starts at zero
    CHECK_NEAR (a.l[48500], 0.0, 1e-9);                 // finished: silence
    CHECK (! sb.isAnyPlaying());

    // Trim 0.25 .. 0.5 s, -6 dB, 50 ms fades.
    auto s = sb.getPad (id)->settings;
    s.trimStart = 0.25;
    s.trimEnd = 0.5;
    s.gainDb = -6.0f;
    s.fadeIn = 0.05;
    s.fadeOut = 0.05;
    CHECK (sb.updatePad (s));
    sb.play (id);
    Capture b;
    b.run (sb, 14000);
    const float g = std::pow (10.0f, -6.0f / 20.0f);
    // Middle of the trimmed region: exact samples x gain.
    CHECK_NEAR (b.l[6000], src->audio.getSample (0, 12000 + 6000) * g, 1e-5);
    // Fade-in: half way through the fade the envelope is 0.5.
    CHECK_NEAR (b.l[1200], src->audio.getSample (0, 12000 + 1200) * g * 0.5f, 1e-4);
    // Stops after exactly 0.25 s.
    CHECK (std::abs (b.l[11999 - 300]) > 0.0f || std::abs (b.l[11999 - 301]) > 0.0f);
    for (size_t i = 12000; i < b.l.size(); ++i)
        CHECK_NEAR (b.l[i], 0.0, 1e-9);
}

TEST (soundboard_modes_stop_and_voice_stealing_never_click)
{
    TempDir tmp;
    SoundboardEngine sb;
    sb.prepare (48000.0, 512);
    juce::WavAudioFormat wav;
    // A loud DC-ish square-free signal: a constant 0.5 is the worst case for clicks.
    juce::AudioBuffer<float> dc (2, 48000);
    for (int c = 0; c < 2; ++c)
        juce::FloatVectorOperations::fill (dc.getWritePointer (c), 0.5f, 48000);
    CHECK (writeFile (tmp.dir.getChildFile ("dc.wav"), wav, dc, 48000.0, 32));
    const auto id = loadPad (sb, tmp.dir.getChildFile ("dc.wav"));

    // Restart (default): pressing again restarts without a click.
    sb.play (id);
    Capture a;
    a.run (sb, 4800);
    sb.play (id);
    a.run (sb, 4800);
    CHECK (a.maxStep() < 0.5f / 40.0f);    // 1 ms ramps: at most 0.5/48 per sample
    CHECK_EQ (sb.getActiveVoiceCount(), 1);

    // Stop: 10 ms fade, then silence.
    sb.stop (id);
    a.run (sb, 4800);
    CHECK (a.maxStep() < 0.5f / 40.0f);
    CHECK_NEAR (a.l.back(), 0.0, 1e-9);
    CHECK (! sb.isAnyPlaying());

    // Toggle: second press stops.
    auto s = sb.getPad (id)->settings;
    s.mode = PadSettings::Mode::toggle;
    sb.updatePad (s);
    sb.play (id);
    Capture t;
    t.run (sb, 2000);
    CHECK (sb.isAnyPlaying());
    sb.play (id);
    t.run (sb, 2000);
    CHECK (! sb.isAnyPlaying());

    // Overlap + stealing: 40 presses in one block, voices capped, no clicks.
    s.mode = PadSettings::Mode::overlap;
    s.gainDb = -40.0f;   // keep the sum small
    sb.updatePad (s);
    Capture o;
    for (int i = 0; i < 40; ++i)
    {
        sb.play (id);
        o.run (sb, 64, 64);
    }
    o.run (sb, 4800);
    CHECK (sb.getActiveVoiceCount() <= SoundboardEngine::kMaxVoices);
    CHECK (o.maxStep() < 0.02f);
    sb.stopAll();
    o.run (sb, 4800);
    CHECK (! sb.isAnyPlaying());
}

TEST (soundboard_converts_clips_to_the_device_rate_off_the_audio_thread)
{
    TempDir tmp;
    SoundboardEngine sb;
    sb.prepare (48000.0, 512);
    juce::WavAudioFormat wav;
    const auto tone = sine (2, 44100, 1000.0, 44100.0);   // 1 s at 44.1 kHz
    CHECK (writeFile (tmp.dir.getChildFile ("t.wav"), wav, tone, 44100.0, 32));
    const auto id = loadPad (sb, tmp.dir.getChildFile ("t.wav"));
    CHECK (sb.getPad (id)->state == SoundboardEngine::PadState::ready);

    sb.play (id);
    Capture a;
    a.run (sb, 50000);
    int last = 0;
    for (int i = 0; i < (int) a.l.size(); ++i)
        if (std::abs (a.l[(size_t) i]) > 1e-6f)
            last = i;
    CHECK_NEAR (last, 48000, 40);   // 1 s at the DEVICE rate

    // Device moves to 96 kHz: not playable until converted, then 1 s = 96000 samples.
    sb.prepareAudio (96000.0);
    sb.tick();
    CHECK (sb.getPad (id)->state == SoundboardEngine::PadState::converting);
    sb.play (id);
    Capture b;
    b.run (sb, 1024);
    CHECK (! sb.isAnyPlaying());
    CHECK (sb.waitUntilIdle (20000));
    sb.tick();
    CHECK (sb.getPad (id)->state == SoundboardEngine::PadState::ready);
    sb.play (id);
    Capture c;
    c.run (sb, 100000);
    last = 0;
    for (int i = 0; i < (int) c.l.size(); ++i)
        if (std::abs (c.l[(size_t) i]) > 1e-6f)
            last = i;
    CHECK_NEAR (last, 96000, 80);
}

TEST (soundboard_render_does_not_allocate_and_replaced_clips_outlive_their_voices)
{
    TempDir tmp;
    SoundboardEngine sb;
    sb.prepare (48000.0, 512);
    juce::WavAudioFormat wav;
    CHECK (writeFile (tmp.dir.getChildFile ("a.wav"), wav, sine (2, 48000, 200.0, 48000.0), 48000.0));
    CHECK (writeFile (tmp.dir.getChildFile ("b.wav"), wav, sine (2, 9600, 900.0, 48000.0), 48000.0));
    const auto id = loadPad (sb, tmp.dir.getChildFile ("a.wav"));
    auto s = sb.getPad (id)->settings;
    s.mode = PadSettings::Mode::overlap;
    sb.updatePad (s);

    std::vector<float> l (512), r (512);
    vctest::resetAudioThreadAllocationStats();
    for (int block = 0; block < 400; ++block)
    {
        if (block % 7 == 0)
            sb.play (id);
        if (block == 100)
        {
            // Swap the file while voices of the old clip are playing.
            s.file = tmp.dir.getChildFile ("b.wav").getFullPathName();
            sb.updatePad (s);
            // Let the new clip finish loading (on the worker) so it replaces the
            // old one while its voices are still playing - deterministic even
            // when 400 release-build blocks take only a few milliseconds.
            CHECK (sb.waitUntilIdle (10000));
            sb.tick();
        }
        if (block == 300)
            sb.stopAll();
        {
            vctest::ScopedAudioThread audio;
            sb.render (l.data(), r.data(), 512);
        }
        sb.tick();   // may free the old clip once no voice uses it (ASan checks the order)
        for (float v : l)
            CHECK (std::isfinite (v));
    }
    const auto stats = vctest::getAudioThreadAllocationStats();
    CHECK_EQ (stats.allocations, (std::size_t) 0);
    CHECK_EQ (stats.deallocations, (std::size_t) 0);
    CHECK (sb.getPad (id)->state == SoundboardEngine::PadState::ready);
}

TEST (soundboard_json_round_trip_and_hostile_input)
{
    TempDir tmp;
    SoundboardEngine a;
    PadSettings p;
    p.id = "pad_7";
    p.name = "Air horn";
    p.file = tmp.dir.getChildFile ("missing.wav").getFullPathName();
    p.gainDb = -3.5f;
    p.trimStart = 0.1;
    p.trimEnd = 1.25;
    p.fadeIn = 0.02;
    p.fadeOut = 0.3;
    p.mode = PadSettings::Mode::toggle;
    p.loop = true;
    p.colour = 13;
    p.favorite = true;
    p.icon = "megaphone";
    CHECK (a.addPad (p));
    const auto f = tmp.dir.getChildFile ("soundboard.json");
    CHECK (a.saveToFile (f));
    CHECK (f.loadFileAsString().contains ("\"schemaVersion\": 1"));

    SoundboardEngine b;
    b.loadFromFile (f);
    CHECK_EQ (b.getNumPads(), 1);
    CHECK (b.getPads()[0].settings == p);
    // New pads never reuse an existing number.
    CHECK (b.addPad (tmp.dir.getChildFile ("x.wav")) == "pad_8");

    // Garbage: wrong types, duplicates, out-of-range values, huge strings.
    auto hostile = juce::JSON::parse (R"({"schemaVersion":1,"pads":[
        {"id":"pad_1","gainDb":"loud","trimStart":-5,"fadeIn":1e9,"mode":42,"colour":-9},
        {"id":"pad_1","name":12,"file":null},
        7, "x", null, {"id":""}]})");
    SoundboardEngine c;
    c.loadFromVar (hostile);
    const auto pads = c.getPads();
    CHECK_EQ ((int) pads.size(), 3);
    for (auto& pi : pads)
    {
        CHECK (! pi.settings.id.empty());
        CHECK (pi.settings.trimStart >= 0.0);
        CHECK (pi.settings.fadeIn <= 30.0);
        CHECK (pi.settings.colour >= 0);
        CHECK (pi.settings.gainDb >= -60.0f && pi.settings.gainDb <= 12.0f);
    }
    CHECK (pads[0].settings.id != pads[1].settings.id);
    CHECK (! pads[0].settings.favorite && pads[0].settings.icon.empty());   // older files: no favourites, icon from the name
    c.waitUntilIdle (5000);
    c.tick();
}

namespace {
/** A voice graph with the Soundboard input (D41) wired into its mixer. */
NodeGraph voiceWithSoundboardInput()
{
    auto g = voice::buildGraph ({});
    auto& sbIn = g.addNode ("soundboard", "input", 0.0f, 140.0f);
    sbIn.props["channel"] = kSoundboardSourceId;
    g.connect ("soundboard", 0, chain::mixer, 1);
    return g;
}
} // namespace

TEST (soundboard_mixes_into_the_voice_graph_and_stays_bit_exact_when_silent)
{
    TempDir tmp;
    SoundboardEngine sb;
    GraphRuntime rt (builtinNodeRegistry(), NodeContext { &sb });
    sb.prepare (48000.0, 512);
    rt.prepare (48000.0, 512);
    CHECK (voice::buildGraph ({}).findNode (chain::soundboard) == nullptr);   // D41: no Soundboard node in voices
    CHECK (rt.setGraph (voiceWithSoundboardInput()).empty());
    CHECK_EQ (rt.getLatencySamples(), 0);

    juce::WavAudioFormat wav;
    juce::AudioBuffer<float> dc (2, 4800);
    for (int c = 0; c < 2; ++c)
        juce::FloatVectorOperations::fill (dc.getWritePointer (c), 0.25f, 4800);
    CHECK (writeFile (tmp.dir.getChildFile ("dc.wav"), wav, dc, 48000.0, 32));
    const auto id = loadPad (sb, tmp.dir.getChildFile ("dc.wav"));

    std::vector<float> inL (256), inR (256), outL (256), outR (256);
    for (int i = 0; i < 256; ++i)
    {
        inL[(size_t) i] = 0.1f * (float) std::sin (i * 0.05);
        inR[(size_t) i] = -inL[(size_t) i];
    }
    const float* in[] = { inL.data(), inR.data() };
    float* out[] = { outL.data(), outR.data() };

    // Nothing playing: bit-exact passthrough.
    rt.process (in, 2, out, 2, 256);
    CHECK (outL == inL && outR == inR);

    // Playing: mic + 0.25 (after the 1 ms ramp, below the limiter ceiling).
    sb.play (id);
    rt.process (in, 2, out, 2, 256);
    rt.process (in, 2, out, 2, 256);
    CHECK_NEAR (outL[100], inL[100] + 0.25f, 1e-5);
    CHECK_NEAR (outR[200], inR[200] + 0.25f, 1e-5);

    // A second soundboard node is allowed (D38): the engine renders the mix
    // once per block (SoundboardMix) and every Soundboard node reads it.
    auto g = rt.getGraph();
    g.addNode ("sb2", "soundboard_source");
    CHECK (g.validate (builtinNodeRegistry()).empty());
}

namespace {

/** Runs `blocks` blocks of 64 silent samples through `rt`; returns the last left output block. */
std::vector<float> runBlocks (GraphRuntime& rt, int blocks)
{
    std::vector<float> inL (64, 0.0f), inR (64, 0.0f), outL (64), outR (64);
    const float* in[] = { inL.data(), inR.data() };
    float* out[] = { outL.data(), outR.data() };
    for (int b = 0; b < blocks; ++b)
        rt.process (in, 2, out, 2, 64);
    return outL;
}

std::string writeDcPad (SoundboardEngine& sb, const juce::File& dir)
{
    juce::WavAudioFormat wav;
    juce::AudioBuffer<float> dc (2, 48000);
    for (int c = 0; c < 2; ++c)
        juce::FloatVectorOperations::fill (dc.getWritePointer (c), 0.25f, 48000);
    if (! writeFile (dir.getChildFile ("dc.wav"), wav, dc, 48000.0, 32))
        return {};
    return loadPad (sb, dir.getChildFile ("dc.wav"));
}

bool padPlaying (SoundboardEngine& sb, const std::string& id)
{
    sb.tick();
    for (const auto& p : sb.getPads())
        if (p.settings.id == id)
            return p.playing;
    return false;
}

} // namespace

TEST (play_sound_node_plays_through_its_own_output_without_a_soundboard_node)
{
    TempDir tmp;
    SoundboardEngine sb;
    AppActionQueue queue;
    GraphRuntime rt (builtinNodeRegistry(), NodeContext { &sb, &queue });
    sb.prepare (48000.0, 512);
    rt.prepare (48000.0, 64);
    const auto id = writeDcPad (sb, tmp.dir);
    CHECK (! id.empty());

    // Button -> Play Sound -> Output. No Soundboard node anywhere.
    NodeGraph g;
    g.addNode ("btn", "trig_button");
    g.addNode ("snd", "act_sound").props["pad"] = id;
    g.addNode ("out", "output");
    g.connect ("btn", 0, "snd", 0);
    g.connect ("snd", 0, "out", 0);
    CHECK (g.validate (builtinNodeRegistry()).empty());
    CHECK (rt.setGraph (g).empty());
    runBlocks (rt, 8);
    CHECK_NEAR (runBlocks (rt, 1)[10], 0.0f, 1e-7);

    rt.getNodeAs<ButtonTriggerNode> ("btn")->press();
    runBlocks (rt, 1);
    AppAction a;
    CHECK (queue.pop (a));
    CHECK (a.type == AppAction::Type::playPad);
    CHECK (a.bus != 0u);   // its own bus: only this node renders it
    sb.play (id, a.bus);   // what the app does on the message thread
    runBlocks (rt, 2);
    const auto y = runBlocks (rt, 1);
    CHECK_NEAR (y[32], 0.25f, 1e-4);

    // The same sound played on bus 0 doesn't come out of this node.
    sb.stopAll();
    runBlocks (rt, 20);
    sb.play (id, 0);
    runBlocks (rt, 2);
    CHECK_NEAR (runBlocks (rt, 1)[32], 0.0f, 1e-7);
}

TEST (unwired_play_sound_uses_the_soundboard_mix_and_orphaned_buses_are_freed)
{
    TempDir tmp;
    SoundboardEngine sb;
    AppActionQueue queue;
    GraphRuntime rt (builtinNodeRegistry(), NodeContext { &sb, &queue });
    sb.prepare (48000.0, 512);
    rt.prepare (48000.0, 64);
    const auto id = writeDcPad (sb, tmp.dir);

    // Play Sound with its output unconnected: the sound goes to the soundboard mix (bus 0).
    NodeGraph g = voiceWithSoundboardInput();
    g.addNode ("btn", "trig_button");
    g.addNode ("snd", "act_sound").props["pad"] = id;
    g.connect ("btn", 0, "snd", 0);
    CHECK (rt.setGraph (g).empty());
    runBlocks (rt, 8);
    rt.getNodeAs<ButtonTriggerNode> ("btn")->press();
    runBlocks (rt, 1);
    AppAction a;
    CHECK (queue.pop (a));
    CHECK (a.bus == 0u);
    sb.play (id, a.bus);
    runBlocks (rt, 2);
    CHECK_NEAR (runBlocks (rt, 1)[32], 0.25f, 1e-3);   // through the Soundboard input
    sb.stopAll();
    runBlocks (rt, 20);
    CHECK (! padPlaying (sb, id));

    // A voice on a bus nobody renders (its node was removed) is freed.
    sb.play (id, SoundboardEngine::newBusId());
    std::vector<float> l (64), r (64);
    sb.render (l.data(), r.data(), 64);
    CHECK (padPlaying (sb, id));
    for (int b = 0; b < SoundboardEngine::kStarveBlocks + 4; ++b)
        sb.render (l.data(), r.data(), 64);
    CHECK (! padPlaying (sb, id));
}

TEST (soundboard_nodes_share_the_engines_once_per_block_mix)
{
    TempDir tmp;
    SoundboardEngine sb;
    SoundboardMix mix;
    GraphRuntime a (builtinNodeRegistry(), NodeContext { &sb, nullptr, &mix });
    GraphRuntime b (builtinNodeRegistry(), NodeContext { &sb, nullptr, &mix });
    sb.prepare (48000.0, 512);
    a.prepare (48000.0, 64);
    b.prepare (48000.0, 64);
    const auto id = writeDcPad (sb, tmp.dir);
    CHECK (a.setGraph (voiceWithSoundboardInput()).empty());
    CHECK (b.setGraph (voiceWithSoundboardInput()).empty());

    std::vector<float> l (64), r (64), inL (64, 0.0f), inR (64, 0.0f), oa (64), oa2 (64), ob (64), ob2 (64);
    const float* in[] = { inL.data(), inR.data() };
    float* outA[] = { oa.data(), oa2.data() };
    float* outB[] = { ob.data(), ob2.data() };
    sb.play (id);
    // Two graphs, one engine block: both hear the same samples, the voice advances once.
    for (int block = 0; block < 6; ++block)
    {
        mix.silent = ! sb.render (l.data(), r.data(), 64);
        mix.left = l.data();
        mix.right = r.data();
        mix.numSamples = 64;
        mix.valid = true;
        a.process (in, 2, outA, 2, 64);
        b.process (in, 2, outB, 2, 64);
        mix.valid = false;
    }
    CHECK (oa == ob);
    CHECK_NEAR (oa[32], 0.25f, 1e-4);
}

TEST (microphone_node_reads_another_input_channel)
{
    CHECK_EQ (InputNode::channelIndexOf (""), 0);
    CHECK_EQ (InputNode::channelIndexOf ("in_1"), 0);
    CHECK_EQ (InputNode::channelIndexOf ("in_3"), 2);
    CHECK_EQ (InputNode::channelIndexOf ("in_8"), 7);
    CHECK_EQ (InputNode::channelIndexOf ("in_9"), 0);
    CHECK_EQ (InputNode::channelIndexOf ("out_2"), 0);
    CHECK_EQ (InputNode::channelIndexOf ("in_x"), 0);

    InputChannelTable table;
    GraphRuntime rt (builtinNodeRegistry(), NodeContext { nullptr, nullptr, nullptr, &table });
    rt.prepare (48000.0, 64);
    NodeGraph g;
    g.addNode ("mic", "input").props["channel"] = "in_2";
    g.addNode ("out", "output");
    g.connect ("mic", 0, "out", 0);
    CHECK (rt.setGraph (g).empty());

    std::vector<float> own (64, 0.1f), other (64, 0.5f), oL (64), oR (64);
    const float* in[] = { own.data(), own.data() };
    const float* otherCh[] = { other.data(), other.data() };
    float* out[] = { oL.data(), oR.data() };
    table.slots[1] = { otherCh, 2, 64, true };
    for (int i = 0; i < 8; ++i)
        rt.process (in, 2, out, 2, 64);
    CHECK_NEAR (oL[10], 0.5f, 1e-6);
    CHECK_NEAR (oR[60], 0.5f, 1e-6);

    // That channel isn't running: silence, never the wrong input.
    table.slots[1].valid = false;
    rt.process (in, 2, out, 2, 64);
    CHECK_NEAR (oL[10], 0.0f, 1e-7);

    // Back to its own input.
    g.findNode ("mic")->props["channel"] = "";
    CHECK (rt.setGraph (g).empty());
    for (int i = 0; i < 8; ++i)
        rt.process (in, 2, out, 2, 64);
    CHECK_NEAR (oL[10], 0.1f, 1e-6);
}

TEST (pad_default_icons_come_from_the_name)
{
    CHECK (autoPadIcon ("Air horn") == "megaphone");
    CHECK (autoPadIcon ("Applause") == "hand");
    CHECK (autoPadIcon ("Laugh track") == "laugh");
    CHECK (autoPadIcon ("Ta-da") == "party-popper");
    CHECK (autoPadIcon ("Rimshot") == "drum");
    CHECK (autoPadIcon ("sad_trombone.wav") == "frown");
    CHECK (autoPadIcon ("Wrong buzzer") == "x");
    CHECK (autoPadIcon ("Notification") == "audio-lines");   // "no" only as a whole word
    CHECK (autoPadIcon ("Cartoon") == "audio-lines");        // short words don't match word starts
    CHECK (autoPadIcon ("") == "audio-lines");
}
