// 0.3.0 tests: the Delay fix, new effects, voice isolation (RNNoise),
// anti-alias oversampling, trigger events, detectors, logic and action nodes,
// sound match, keyword spotting, subgraphs, and the DSP helpers behind them.

#include "AllocationGuard.h"
#include "TestHarness.h"

#include "dsp/Mfcc.h"
#include "dsp/Oversampler.h"
#include "dsp/PitchDetector.h"
#include "dsp/StreamResampler.h"
#include "graph/GraphDocument.h"
#include "graph/GraphRules.h"
#include "graph/GraphTemplates.h"
#include "graph/GraphFlatten.h"
#include "graph/GraphPersistence.h"
#include "graph/GraphRuntime.h"
#include "graph/NodeRegistry.h"
#include "graph/PortLayout.h"
#include "nodes/ActionNodes.h"
#include "nodes/Effects.h"
#include "nodes/KeywordTrigger.h"
#include "nodes/KeywordVerify.h"
#include "nodes/MoreEffects.h"
#include "nodes/NoiseReduction.h"
#include "nodes/SoundMatch.h"
#include "nodes/TriggerNodes.h"
#include "nodes/VoiceIsolation.h"

#include <juce_core/juce_core.h>

#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <thread>

using namespace vc;

namespace {
constexpr double kPi = 3.14159265358979323846;

/** Runs `node` (1 audio input, any outputs) over a mono signal; returns output 0. */
std::vector<float> renderNode (IAudioNode& node, const std::vector<float>& x, int bs)
{
    std::vector<float> l ((size_t) bs), r ((size_t) bs), dummy ((size_t) bs);
    float* ch[2] = { l.data(), r.data() };
    float* dch[2] = { dummy.data(), dummy.data() };
    std::vector<AudioView> in, out;
    for (int p = 0; p < node.getNumInputPorts(); ++p)
        in.push_back ({ p == 0 ? ch : dch, 2, bs, false });
    for (int p = 0; p < node.getNumOutputPorts(); ++p)
        out.push_back ({ p == 0 ? ch : dch, 2, bs, false });
    std::vector<float> y (x.size(), 0.0f);
    for (size_t pos = 0; pos + (size_t) bs <= x.size(); pos += (size_t) bs)
    {
        for (int i = 0; i < bs; ++i)
            l[(size_t) i] = r[(size_t) i] = x[pos + (size_t) i];
        if (! node.canSkip())
            node.process (in, out, bs);
        std::copy (l.begin(), l.end(), y.begin() + (std::ptrdiff_t) pos);
    }
    return y;
}

bool allFinite (const std::vector<float>& v)
{
    for (float s : v)
        if (! std::isfinite (s))
            return false;
    return true;
}

double rms (const std::vector<float>& v, size_t a, size_t b)
{
    double e = 0.0;
    b = std::min (b, v.size());
    for (size_t i = a; i < b; ++i)
        e += (double) v[i] * v[i];
    return std::sqrt (e / (double) std::max<size_t> (1, b - a));
}

std::vector<float> sine (double hz, double sr, int n, float amp = 0.5f)
{
    std::vector<float> v ((size_t) n);
    for (int i = 0; i < n; ++i)
        v[(size_t) i] = amp * (float) std::sin (2.0 * kPi * hz * i / sr);
    return v;
}

std::vector<float> resample (const std::vector<float>& x, double from, double to)
{
    if (from == to)
        return x;
    dsp::StreamResampler rs;
    rs.prepare (from, to, (int) x.size() + 64);
    std::vector<float> in (x);
    in.resize (x.size() + 64, 0.0f);
    std::vector<float> out ((size_t) rs.maxOutputFor ((int) in.size()) + 8);
    out.resize ((size_t) rs.process (in.data(), (int) in.size(), out.data(), (int) out.size()));
    return out;
}

/** PocketSphinx's own test recordings (16 kHz, 16-bit raw), when available. */
std::vector<float> loadSpeech (const char* name)
{
#ifdef VC_SPEECH_TEST_DATA
    const auto f = juce::File (VC_SPEECH_TEST_DATA).getChildFile (name);
    juce::MemoryBlock mb;
    if (! f.loadFileAsData (mb))
        return {};
    std::vector<float> v (mb.getSize() / 2);
    const auto* p = static_cast<const unsigned char*> (mb.getData());
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = (float) (std::int16_t) (p[2 * i] | (p[2 * i + 1] << 8)) / 32768.0f;
    return v;
#else
    (void) name;
    return {};
#endif
}

/** Lag in [lo, hi] where y best matches x delayed (normalised correlation). */
int bestLag (const std::vector<float>& x, const std::vector<float>& y, int lo, int hi, double* score = nullptr)
{
    int best = lo;
    double bestScore = -2.0;
    for (int lag = lo; lag <= hi; ++lag)
    {
        double s = 0.0, ex = 0.0, ey = 0.0;
        for (size_t i = 0; i + (size_t) lag < y.size() && i < x.size(); ++i)
        {
            s += (double) x[i] * y[i + (size_t) lag];
            ex += (double) x[i] * x[i];
            ey += (double) y[i + (size_t) lag] * y[i + (size_t) lag];
        }
        const double sc = s / std::sqrt (ex * ey + 1e-20);
        if (sc > bestScore)
        {
            bestScore = sc;
            best = lag;
        }
    }
    if (score != nullptr)
        *score = bestScore;
    return best;
}

/** A GraphRuntime fed block by block with a mono input. */
struct GraphRun
{
    AppActionQueue queue;
    GraphRuntime rt;
    int bs;
    explicit GraphRun (double sr = 48000.0, int blockSize = 64)
        : rt (builtinNodeRegistry(), NodeContext { nullptr, &queue }), bs (blockSize)
    {
        rt.prepare (sr, bs);
    }
    std::vector<float> run (const std::vector<float>& x)
    {
        std::vector<float> l ((size_t) bs), r ((size_t) bs), ol ((size_t) bs), orr ((size_t) bs);
        const float* in[2] = { l.data(), r.data() };
        float* out[2] = { ol.data(), orr.data() };
        std::vector<float> y (x.size(), 0.0f);
        for (size_t pos = 0; pos + (size_t) bs <= x.size(); pos += (size_t) bs)
        {
            for (int i = 0; i < bs; ++i)
                l[(size_t) i] = r[(size_t) i] = x[pos + (size_t) i];
            rt.process (in, 2, out, 2, bs);
            std::copy (ol.begin(), ol.end(), y.begin() + (std::ptrdiff_t) pos);
        }
        return y;
    }
    void settle() { run (std::vector<float> ((size_t) bs * 8, 0.0f)); }
    std::vector<AppAction> drain()
    {
        std::vector<AppAction> v;
        AppAction a;
        while (queue.pop (a))
            v.push_back (a);
        return v;
    }
};

/** Collects a node's trigger output over a signal by driving it directly. */
struct EventProbe
{
    std::vector<std::pair<long long, float>> events;   // (absolute sample, value)
    int ons() const
    {
        int n = 0;
        for (auto& e : events)
            n += e.second >= 0.5f ? 1 : 0;
        return n;
    }
};

EventProbe probeDetector (DetectorNode& node, const std::vector<float>& x, int bs, double sr)
{
    node.prepare (sr, bs);
    EventBuffer out;
    EventBuffer* outs[2] = { nullptr, &out };
    const EventBuffer* ins[1] = { nullptr };
    EventIo io { ins, 1, outs, 2 };
    std::vector<float> l ((size_t) bs), r ((size_t) bs);
    float* ch[2] = { l.data(), r.data() };
    std::vector<AudioView> in { { ch, 2, bs, false } }, o { { ch, 2, bs, false }, { ch, 2, bs, false } };
    EventProbe probe;
    for (size_t pos = 0; pos + (size_t) bs <= x.size(); pos += (size_t) bs)
    {
        for (int i = 0; i < bs; ++i)
            l[(size_t) i] = r[(size_t) i] = x[pos + (size_t) i];
        out.clear();
        node.setEventIo (&io);
        node.process (in, o, bs);
        for (int e = 0; e < out.count; ++e)
        {
            CHECK (out.events[e].offset >= 0 && out.events[e].offset < bs);
            if (e > 0)
                CHECK (out.events[e].offset >= out.events[e - 1].offset);
            probe.events.push_back ({ (long long) pos + out.events[e].offset, out.events[e].value });
        }
    }
    return probe;
}

/** Drives an event-only node: `input` events per block (absolute samples) -> output events. */
EventProbe probeLogic (IAudioNode& node, const std::vector<std::vector<std::pair<long long, float>>>& inputs,
                       long long total, int bs, double sr = 48000.0)
{
    node.prepare (sr, bs);
    std::vector<EventBuffer> inBufs (inputs.size());
    std::vector<const EventBuffer*> ins;
    for (auto& b : inBufs)
        ins.push_back (&b);
    EventBuffer out;
    EventBuffer* outs[1] = { &out };
    EventIo io { ins.data(), (int) ins.size(), outs, 1 };
    std::vector<AudioView> none;
    EventProbe probe;
    for (long long pos = 0; pos < total; pos += bs)
    {
        for (size_t p = 0; p < inputs.size(); ++p)
        {
            inBufs[p].clear();
            for (auto& [t, v] : inputs[p])
                if (t >= pos && t < pos + bs)
                    inBufs[p].push ((int) (t - pos), v);
        }
        out.clear();
        node.setEventIo (&io);
        node.process (none, none, bs);
        for (int e = 0; e < out.count; ++e)
        {
            if (e > 0)
                CHECK (out.events[e].offset >= out.events[e - 1].offset);
            probe.events.push_back ({ pos + out.events[e].offset, out.events[e].value });
        }
    }
    return probe;
}
} // namespace

//==============================================================================
TEST (delay_default_plays_one_echo_and_repeats_are_opt_in)
{
    // The 0.2 Delay fed its output back by default (35 %): a 5 s delay
    // repeated the voice every 5 s, quieter each time. Default is one echo now.
    const double sr = 48000.0;
    DelayEffect d;
    d.setParameter ("time_ms", 500.0f);
    d.setParameter ("mix", 100.0f);
    d.prepare (sr, 128);
    std::vector<float> x ((size_t) (sr * 2.0) / 128 * 128, 0.0f);
    for (int i = 0; i < 480; ++i)
        x[(size_t) i] = 0.8f * (float) std::sin (2.0 * kPi * 440.0 * i / sr);   // 10 ms burst
    const auto y = renderNode (d, x, 128);
    const double echo = rms (y, 24000, 24000 + 480);
    const double second = rms (y, 48000, 48000 + 480);
    const double third = rms (y, 72000, 72000 + 480);
    std::printf ("    echo %.4f, at 2x %.6f, at 3x %.6f\n", echo, second, third);
    CHECK (echo > 0.1);
    CHECK (second < 1e-4);
    CHECK (third < 1e-4);

    // Repeats > 0 still gives decaying repeats.
    DelayEffect r;
    r.setParameter ("time_ms", 500.0f);
    r.setParameter ("mix", 100.0f);
    r.setParameter ("feedback", 50.0f);
    r.prepare (sr, 128);
    const auto y2 = renderNode (r, x, 128);
    const double e1 = rms (y2, 24000, 24480), e2 = rms (y2, 48000, 48480);
    CHECK (e1 > 0.1 && e2 > 0.2 * e1 && e2 < 0.8 * e1);
}

TEST (new_effects_are_bounded_and_change_the_sound)
{
    const char* types[] = { "filter", "tremolo", "vibrato", "phaser", "ring_mod", "auto_wah", "freq_shift", "vocoder",
                            "whisper", "radio", "stutter", "de_esser", "hum_remover", "stereo", "voice_isolation" };
    std::mt19937 rng (3);
    std::normal_distribution<float> nd (0.0f, 0.05f);
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        std::vector<float> x ((size_t) sr / 64 * 64);
        for (size_t i = 0; i < x.size(); ++i)
            x[i] = 0.4f * (float) std::sin (2.0 * kPi * 180.0 * (double) i / sr) * (0.6f + 0.4f * (float) std::sin (2.0 * kPi * 3.0 * (double) i / sr)) + nd (rng);
        for (const char* t : types)
        {
            auto node = builtinNodeRegistry().create (t, {});
            CHECK (node != nullptr);
            if (node == nullptr)
                continue;
            if (std::string (t) == "stereo")
                node->setParameter ("pan", 60.0f);   // defaults leave a mono signal unchanged (correct)
            node->prepare (sr, 64);
            const auto y = renderNode (*node, x, 64);
            float peak = 0.0f;
            double diff = 0.0;
            for (size_t i = 0; i < y.size(); ++i)
            {
                peak = std::max (peak, std::abs (y[i]));
                diff += std::abs ((double) y[i] - x[i]);
            }
            const bool ok = allFinite (y) && peak < 4.0f;
            if (! ok)
                std::printf ("    %s @ %.0f: finite %d peak %.2f\n", t, sr, (int) allFinite (y), peak);
            CHECK (ok);
            if (diff / (double) y.size() <= 1e-4)
                std::printf ("    %s @ %.0f: output equals input\n", t, sr);
            CHECK (diff / (double) y.size() > 1e-4);   // it does something
        }
    }
}

TEST (new_effects_do_not_allocate_on_the_audio_thread)
{
    for (const char* t : { "filter", "tremolo", "vibrato", "phaser", "ring_mod", "auto_wah", "freq_shift", "vocoder", "whisper",
                           "radio", "stutter", "de_esser", "hum_remover", "stereo", "voice_isolation", "trig_level", "trig_pitch",
                           "trig_voice", "trig_onset", "trig_match", "trig_keyword", "act_gate" })
    {
        auto node = builtinNodeRegistry().create (t, {});
        node->prepare (48000.0, 128);
        auto x = sine (220.0, 48000.0, 128 * 50, 0.3f);
        std::vector<float> l (128), r (128), d (128);
        float* ch[2] = { l.data(), r.data() };
        float* dch[2] = { d.data(), d.data() };
        std::vector<AudioView> in, out;
        for (int p = 0; p < node->getNumInputPorts(); ++p)
            in.push_back ({ p == 0 ? ch : dch, 2, 128, false });
        for (int p = 0; p < node->getNumOutputPorts(); ++p)
            out.push_back ({ p == 0 ? ch : dch, 2, 128, false });
        node->process (in, out, 128);   // first block may warm caches
        vctest::resetAudioThreadAllocationStats();
        {
            vctest::ScopedAudioThread audio;
            for (int b = 1; b < 50; ++b)
            {
                std::copy (x.begin() + b * 128, x.begin() + (b + 1) * 128, l.begin());
                node->process (in, out, 128);
            }
        }
        const auto stats = vctest::getAudioThreadAllocationStats();
        if (stats.allocations + stats.deallocations != 0)
            std::printf ("    %s allocated %d times\n", t, (int) (stats.allocations + stats.deallocations));
        CHECK_EQ ((int) (stats.allocations + stats.deallocations), 0);
    }
}

//==============================================================================
TEST (voice_isolation_latency_measured_equals_reported_at_every_rate)
{
    auto speech16 = loadSpeech ("goforward.raw");
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        std::vector<float> x;
        if (! speech16.empty())
            x = resample (speech16, 16000.0, sr);
        else
            for (int i = 0; i < (int) sr * 2; ++i)   // fallback: a buzzy vowel-like tone
                x.push_back (0.3f * (float) std::sin (2.0 * kPi * 140.0 * i / sr) + 0.15f * (float) std::sin (2.0 * kPi * 700.0 * i / sr));
        x.resize (x.size() / 128 * 128);
        VoiceIsolationNode n;
        n.prepare (sr, 128);
        const int reported = n.getLatencySamples();
        const auto y = renderNode (n, x, 128);
        double score = 0.0;
        const int measured = bestLag (x, y, reported - 40, reported + 40, &score);
        std::printf ("    %.0f Hz: reported %d (%.2f ms), measured %d, score %.3f\n", sr, reported, reported * 1000.0 / sr, measured, score);
        CHECK (std::abs (measured - reported) <= 2);
        CHECK (score > 0.5);
        CHECK (std::abs (reported * 1000.0 / sr - 20.0) < 2.0);
    }
}

TEST (voice_isolation_removes_noise_and_keeps_speech)
{
    auto speech16 = loadSpeech ("goforward.raw");
    if (speech16.empty())
    {
        std::printf ("    (speech recordings not available - skipped)\n");
        return;
    }
    const double sr = 48000.0;
    auto speech = resample (speech16, 16000.0, sr);
    // One second of noise first (the network needs a moment), then speech + noise.
    std::vector<float> clean ((size_t) sr * 2, 0.0f);
    clean.insert (clean.end(), speech.begin(), speech.end());
    clean.resize (clean.size() / 128 * 128);
    std::mt19937 rng (5);
    std::normal_distribution<float> nd (0.0f, 0.02f);
    std::vector<float> x (clean.size());
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = clean[i] + nd (rng);

    for (int which = 0; which < 2; ++which)
    {
        std::unique_ptr<IAudioNode> node;
        if (which == 0)
            node = std::make_unique<VoiceIsolationNode>();
        else
        {
            auto nr = std::make_unique<NoiseReductionNode>();
            nr->setParameter ("method", (float) NoiseReductionNode::neural);
            nr->setParameter ("reduction_db", 40.0f);
            node = std::move (nr);
        }
        node->prepare (sr, 128);
        const int lat = node->getLatencySamples();
        const auto y = renderNode (*node, x, 128);
        // Noise-only stretch (1.0 - 2.0 s) and the speech part, aligned.
        for (int k = 0; k < 4; ++k)
            std::printf ("      noise %.1f-%.1f s: %.1f dB\n", k * 0.5, k * 0.5 + 0.5,
                         20.0 * std::log10 (rms (x, (size_t) (k * 24000), (size_t) (k * 24000 + 24000))
                                            / std::max (1e-9, rms (y, (size_t) (k * 24000 + lat), (size_t) (k * 24000 + 24000 + lat)))));
        const double noiseIn = rms (x, 48000, 96000), noiseOut = rms (y, 48000 + (size_t) lat, 96000 + (size_t) lat);
        const double speechIn = rms (clean, 96000, clean.size() - 2000);
        const double speechOut = rms (y, 96000 + (size_t) lat, clean.size() - 2000);
        const double removedDb = 20.0 * std::log10 (noiseIn / std::max (noiseOut, 1e-9));
        const double keptDb = 20.0 * std::log10 (speechOut / std::max (speechIn, 1e-9));
        std::printf ("    %s: noise down %.1f dB, speech level %.1f dB\n", which == 0 ? "voice_isolation" : "noise_reduction(neural)",
                     removedDb, keptDb);
        CHECK (removedDb > 10.0);   // RNNoise 0.1.1 settles at ~13 dB on steady white noise
        CHECK (keptDb > -6.0);
    }

    // Its strength: noise the spectral method can't learn. Keyboard-like
    // clicks (random 3 ms bursts) before the speech.
    std::vector<float> clicks (x.size(), 0.0f);
    std::uniform_real_distribution<float> ud (-1.0f, 1.0f);
    for (size_t at = 4800; at + 200 < 96000; at += 4000 + (size_t) (ud (rng) * 1500.0f))
        for (int i = 0; i < 150; ++i)
            clicks[at + (size_t) i] = 0.4f * ud (rng) * (float) std::exp (-i / 30.0);
    std::vector<float> xc (clean.size());
    for (size_t i = 0; i < xc.size(); ++i)
        xc[i] = clean[i] + clicks[i];
    VoiceIsolationNode iso;
    iso.prepare (sr, 128);
    NoiseReductionNode spectral;
    spectral.setParameter ("reduction_db", 40.0f);
    spectral.prepare (sr, 128);
    const auto yi = renderNode (iso, xc, 128);
    const auto ys = renderNode (spectral, xc, 128);
    const double clickIn = rms (xc, 48000, 96000);
    const double isoDb = 20.0 * std::log10 (clickIn / std::max (1e-9, rms (yi, 48000 + 959, 96000 + 959)));
    const double specDb = 20.0 * std::log10 (clickIn / std::max (1e-9, rms (ys, 48000 + 511, 96000 + 511)));
    std::printf ("    clicks: voice isolation -%.1f dB, spectral -%.1f dB\n", isoDb, specDb);
    CHECK (isoDb > specDb + 1.5);       // beats the spectral method on transients
    VoiceIsolationNode isoGate;          // and "Mute between words" removes them
    isoGate.setParameter ("gate", 1.0f);
    isoGate.prepare (sr, 128);
    const auto yig = renderNode (isoGate, xc, 128);
    const double isoGateDb = 20.0 * std::log10 (clickIn / std::max (1e-9, rms (yig, 48000 + 959, 96000 + 959)));
    std::printf ("    clicks, gated: -%.1f dB\n", isoGateDb);
    CHECK (isoGateDb > 30.0);

    // "Mute between words" closes completely on noise.
    VoiceIsolationNode gated;
    gated.setParameter ("gate", 1.0f);
    gated.prepare (sr, 128);
    const auto yg = renderNode (gated, x, 128);
    const double gatedDb = 20.0 * std::log10 (rms (x, 48000, 96000) / std::max (1e-9, rms (yg, 48000 + 959, 96000 + 959)));
    std::printf ("    gated noise: -%.1f dB\n", gatedDb);
    CHECK (gatedDb > 40.0);
}

TEST (noise_reduction_method_changes_latency_and_stays_finite)
{
    NoiseReductionNode nr;
    nr.prepare (48000.0, 128);
    const int spectral = nr.getLatencySamples();
    nr.setParameter ("method", 1.0f);
    const int neural = nr.getLatencySamples();
    nr.setParameter ("method", 2.0f);
    const int both = nr.getLatencySamples();
    CHECK_EQ (spectral, 511);
    CHECK_EQ (neural, 959);
    CHECK_EQ (both, spectral + neural);
    auto x = sine (300.0, 48000.0, 128 * 200, 0.3f);
    for (int m = 0; m < 3; ++m)
    {
        nr.setParameter ("method", (float) m);
        CHECK (allFinite (renderNode (nr, x, 128)));
    }
}

TEST (rnnoise_stream_never_underruns_with_odd_blocks)
{
    for (double sr : { 22050.0, 44100.0, 48000.0, 192000.0 })
        for (int bs : { 1, 37, 480, 1024 })
        {
            RnnoiseStream s;
            s.prepare (sr, bs, true);
            std::vector<float> in ((size_t) bs, 0.1f), out ((size_t) bs, 0.0f);
            const int blocks = (int) (sr * 0.3) / bs + 2;
            for (int b = 0; b < blocks; ++b)
                s.process (in.data(), out.data(), bs);
            const long long expectFrames = (long long) ((double) blocks * bs / sr * 100.0);
            CHECK (std::abs (s.getFrameCount() - expectFrames) <= 2);
        }
}

//==============================================================================
TEST (anti_alias_oversampling_reports_its_latency_and_reduces_aliasing)
{
    // Linear path: a quiet impulse through soft Distortion (nearly linear)
    // comes out kLatency samples late.
    const double sr = 48000.0;
    for (const char* type : { "distortion", "bitcrusher" })
    {
        auto node = builtinNodeRegistry().create (type, {});
        node->setParameter ("antialias", 1.0f);
        if (std::string (type) == "distortion")
        {
            node->setParameter ("drive_db", 0.0f);
            node->setParameter ("tone_hz", 12000.0f);
            node->setParameter ("output_db", 0.0f);
        }
        else
        {
            node->setParameter ("bits", 16.0f);
            node->setParameter ("downsample", 1.0f);
        }
        node->prepare (sr, 128);
        CHECK_EQ (node->getLatencySamples(), dsp::Oversampler4x::kLatency);
        // Quiet, band-limited test signal (the oversampler's filter is flat to ~17 kHz).
        std::vector<float> x (128 * 100, 0.0f);
        for (double hz : { 211.0, 563.0, 1290.0, 2711.0, 4999.0, 7307.0 })
            for (size_t i = 0; i < x.size(); ++i)
                x[i] += 0.002f * (float) std::sin (2.0 * kPi * hz * (double) i / sr + hz);
        const auto y = renderNode (*node, x, 128);
        double score = 0.0;
        const int lag = bestLag (x, y, 0, 64, &score);
        std::printf ("    %s anti-alias: reported %d, measured %d (score %.3f)\n", type, node->getLatencySamples(), lag, score);
        CHECK_EQ (lag, dsp::Oversampler4x::kLatency);
        CHECK (score > 0.9);
        node->setParameter ("antialias", 0.0f);
        CHECK_EQ (node->getLatencySamples(), 0);
    }

    // Aliasing: a 5 kHz sine hard-clipped. Its harmonics are odd multiples
    // (15, 25, 35 kHz...): above 24 kHz they fold to inharmonic frequencies
    // (e.g. 25 -> 23 kHz, 35 -> 13 kHz). Measure energy away from harmonics.
    auto aliasRatio = [&] (bool aa)
    {
        DistortionEffect d;
        d.setParameter ("type", 1.0f);
        d.setParameter ("drive_db", 30.0f);
        d.setParameter ("tone_hz", 12000.0f);
        d.setParameter ("antialias", aa ? 1.0f : 0.0f);
        d.prepare (sr, 128);
        const int n = 16384;
        auto x = sine (5000.0, sr, n + 4096, 0.5f);
        x.resize ((x.size() / 128) * 128);
        const auto y = renderNode (d, x, 128);
        // DFT power at the 13 kHz alias vs the 5 kHz fundamental (Hann).
        auto power = [&] (double hz)
        {
            double re = 0.0, im = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double w = 0.5 - 0.5 * std::cos (2.0 * kPi * i / (n - 1));
                const double s = y[(size_t) (4096 + i)] * w;
                re += s * std::cos (2.0 * kPi * hz * i / sr);
                im -= s * std::sin (2.0 * kPi * hz * i / sr);
            }
            return re * re + im * im;
        };
        return 10.0 * std::log10 (power (13000.0) / power (5000.0));
    };
    const double plain = aliasRatio (false), over = aliasRatio (true);
    std::printf ("    13 kHz alias vs fundamental: plain %.1f dB, anti-alias %.1f dB\n", plain, over);
    CHECK (over < plain - 20.0);
}

//==============================================================================
TEST (dsp_resampler_pitch_detector_and_mfcc_behave)
{
    // Resampler: a 1 kHz sine 48 k -> 16 k -> 48 k keeps its level and frequency.
    auto x = sine (1000.0, 48000.0, 48000, 0.5f);
    auto down = resample (x, 48000.0, 16000.0);
    CHECK (std::abs ((int) down.size() - 16000) < 40);
    auto back = resample (down, 16000.0, 48000.0);
    CHECK_NEAR (rms (back, 4000, 40000), 0.5 / std::sqrt (2.0), 0.01);
    double score = 0.0;
    bestLag (x, back, 0, 200, &score);
    CHECK (score > 0.99);
    // Equal rates: bit-exact pass-through.
    dsp::StreamResampler same;
    same.prepare (48000.0, 48000.0, 64);
    std::vector<float> o (64);
    CHECK_EQ (same.process (x.data(), 64, o.data(), 64), 64);
    CHECK (std::equal (o.begin(), o.end(), x.begin()));

    // Pitch detector: within 2 % from 80 to 800 Hz at 44.1 and 48 kHz; noise is unvoiced.
    for (double sr : { 44100.0, 48000.0 })
        for (double hz : { 80.0, 150.0, 220.0, 440.0, 800.0 })
        {
            dsp::PitchDetector pd;
            pd.prepare (sr);
            auto s = sine (hz, sr, (int) (sr * 0.3), 0.3f);
            for (float v : s)
                pd.push (v);
            if (std::abs (pd.getHz() - hz) > 0.02 * hz)
                std::printf ("    pitch %.0f @ %.0f -> %.1f\n", hz, sr, pd.getHz());
            CHECK (std::abs (pd.getHz() - hz) <= 0.02 * hz);
        }
    {
        dsp::PitchDetector pd;
        pd.prepare (48000.0);
        std::mt19937 rng (1);
        std::normal_distribution<float> nd (0.0f, 0.2f);
        int voiced = 0, updates = 0;
        for (int i = 0; i < 48000; ++i)
            if (pd.push (nd (rng)))
            {
                ++updates;
                voiced += pd.getHz() > 0.0f ? 1 : 0;
            }
        CHECK (updates > 100);
        CHECK (voiced < updates / 10);
    }

    // MFCC: a frame every 10 ms; the same sound twice gives the same frames,
    // and loudness doesn't change c1..c12.
    dsp::MfccExtractor a, b;
    a.prepare();
    b.prepare();
    auto t = sine (600.0, 16000.0, 16000, 0.3f);
    int frames = 0;
    double maxDiff = 0.0;
    dsp::MfccExtractor::Frame fa, fb;
    float ea = 0.0f, eb = 0.0f;
    for (float v : t)
    {
        const bool ga = a.push (v, fa, ea), gb = b.push (v * 0.25f, fb, eb);
        CHECK (ga == gb);
        if (ga)
        {
            ++frames;
            for (int c = 0; c < dsp::MfccExtractor::kCoeffs; ++c)
                maxDiff = std::max (maxDiff, (double) std::abs (fa[(size_t) c] - fb[(size_t) c]));
            CHECK_NEAR (ea - eb, 2.0 * std::log (4.0), 0.01);
        }
    }
    CHECK (std::abs (frames - 98) <= 2);
    CHECK (maxDiff < 0.01);
}

//==============================================================================
TEST (trigger_wires_route_events_through_the_plan)
{
    // Button -> Toggle -> Show Message; Level trigger -> Show Message (fan-in merges).
    GraphRun g;
    NodeGraph graph;
    graph.addNode ("in", "input");
    graph.addNode ("lvl", "trig_level");
    graph.addNode ("btn", "trig_button");
    graph.addNode ("note", "act_notify").props["message"] = "hello";
    graph.addNode ("out", "output");
    graph.connect ("in", 0, "lvl", 0);
    graph.connect ("lvl", 0, "out", 0);
    graph.connect ("lvl", 1, "note", 0);
    graph.connect ("btn", 0, "note", 0);
    CHECK (graph.validate (builtinNodeRegistry()).empty());
    CHECK (g.rt.setGraph (graph).empty());
    g.settle();

    // Audio still passes through the detector untouched.
    auto x = sine (300.0, 48000.0, 64 * 100, 0.5f);
    const auto y = g.run (x);
    double score = 0.0;
    CHECK_EQ (bestLag (x, y, 0, 8, &score), 0);
    CHECK (score > 0.999);
    auto acts = g.drain();
    CHECK_EQ ((int) acts.size(), 1);   // level went above -30 dB once
    if (! acts.empty())
    {
        CHECK (acts[0].type == AppAction::Type::notify);
        CHECK (std::string (acts[0].text) == "hello");
    }

    g.rt.getNodeAs<ButtonTriggerNode> ("btn")->press();
    g.run (std::vector<float> (64 * 4, 0.0f));
    acts = g.drain();
    CHECK_EQ ((int) acts.size(), 1);

    // A trigger wire into an audio port is rejected.
    NodeGraph bad = graph;
    bad.connect ("btn", 0, "out", 0);
    CHECK (! bad.validate (builtinNodeRegistry()).empty());
    CHECK (! g.rt.setGraph (bad).empty());
}

TEST (detectors_fire_on_level_pitch_onset_and_voice)
{
    const double sr = 48000.0;
    {
        LevelTriggerNode n;
        n.setParameter ("threshold_db", -20.0f);
        n.setParameter ("min_ms", 10.0f);
        n.setParameter ("hold_ms", 100.0f);
        std::vector<float> x ((size_t) sr * 2, 0.0f);
        auto loud = sine (200.0, sr, (int) sr / 2, 0.5f);
        std::copy (loud.begin(), loud.end(), x.begin() + (std::ptrdiff_t) sr / 2);
        const auto p = probeDetector (n, x, 64, sr);
        CHECK_EQ ((int) p.events.size(), 2);
        for (auto& e : p.events)
            std::printf ("    level event at %lld: %.1f\n", e.first, e.second);
        if (p.events.size() == 2)
        {
            CHECK (p.events[0].second >= 0.5f && p.events[1].second < 0.5f);
            CHECK (std::abs (p.events[0].first - (long long) (sr * 0.5 + sr * 0.01)) < 600);   // after "for at least 10 ms"
            CHECK (std::abs (p.events[1].first - (long long) (sr * 1.0 + sr * 0.1)) < 3000);   // release + hold
        }
    }
    {
        PitchTriggerNode n;   // above 300 Hz
        std::vector<float> x;
        for (double hz : { 200.0, 440.0, 200.0 })
        {
            auto s = sine (hz, sr, (int) sr / 2, 0.3f);
            x.insert (x.end(), s.begin(), s.end());
        }
        const auto p = probeDetector (n, x, 64, sr);
        CHECK_EQ (p.ons(), 1);
        CHECK_EQ ((int) p.events.size(), 2);
        if (p.events.size() == 2)
        {
            CHECK (std::abs (p.events[0].first - (long long) (sr * 0.5)) < (long long) (sr * 0.15));
            CHECK (std::abs (p.events[1].first - (long long) (sr * 1.0)) < (long long) (sr * 0.25));
        }
        CHECK (n.getReadout().find ("Hz") != std::string::npos);
    }
    {
        OnsetTriggerNode n;   // three clicks over a steady tone
        auto x = sine (300.0, sr, (int) sr * 2, 0.02f);
        for (int k = 0; k < 3; ++k)
            for (int i = 0; i < 200; ++i)
                x[(size_t) (sr * (0.3 + 0.5 * k)) + (size_t) i] += 0.8f * (float) std::exp (-i / 40.0) * ((i % 2) ? 1.0f : -1.0f);
        const auto p = probeDetector (n, x, 64, sr);
        CHECK_EQ (p.ons(), 3);
        OnsetTriggerNode quiet;
        CHECK_EQ (probeDetector (quiet, sine (300.0, sr, (int) sr, 0.5f), 64, sr).ons(), 0);
    }
    auto speech16 = loadSpeech ("goforward.raw");
    if (! speech16.empty())
    {
        VoiceTriggerNode n;
        std::vector<float> x ((size_t) sr, 0.0f);
        auto s = resample (speech16, 16000.0, sr);
        x.insert (x.end(), s.begin(), s.end());
        x.insert (x.end(), (size_t) sr, 0.0f);
        x.resize (x.size() / 64 * 64);
        const auto p = probeDetector (n, x, 64, sr);
        CHECK (p.ons() >= 1);
        CHECK (! p.events.empty() && p.events.front().first > (long long) sr);   // nothing during the silence
        CHECK (! p.events.empty() && p.events.back().second < 0.5f);             // and off again afterwards
    }
}

TEST (trigger_logic_nodes_shape_events)
{
    const double sr = 48000.0;
    auto ms = [&] (double v) { return (long long) (v * sr / 1000.0); };
    const std::vector<std::pair<long long, float>> pulses { { ms (100), 1 }, { ms (110), 0 }, { ms (300), 1 }, { ms (310), 0 },
                                                            { ms (500), 1 }, { ms (510), 0 }, { ms (700), 1 }, { ms (710), 0 } };
    {
        TriggerDelayNode d;
        d.setParameter ("time_ms", 250.0f);
        const auto p = probeLogic (d, { pulses }, ms (1200), 64);
        CHECK_EQ ((int) p.events.size(), 8);
        if (! p.events.empty())
            CHECK (p.events[0].first == ms (350));
    }
    {
        ToggleTriggerNode t;
        const auto p = probeLogic (t, { pulses }, ms (1000), 64);
        CHECK_EQ ((int) p.events.size(), 4);
        if (p.events.size() == 4)
            CHECK (p.events[0].second >= 0.5f && p.events[1].second < 0.5f && p.events[1].first == ms (300));
    }
    {
        CounterTriggerNode c;
        c.setParameter ("every", 2.0f);
        const auto p = probeLogic (c, { pulses }, ms (1000), 64);
        CHECK_EQ (p.ons(), 2);
        CHECK (p.events.size() == 4 && p.events[0].first == ms (300));
    }
    {
        CooldownTriggerNode c;
        c.setParameter ("time_ms", 300.0f);
        const auto p = probeLogic (c, { pulses }, ms (1000), 64);
        CHECK_EQ (p.ons(), 2);   // 100 and 500 (300 and 700 are too soon)
    }
    {
        HoldTriggerNode h;
        h.setParameter ("time_ms", 150.0f);
        const auto p = probeLogic (h, { pulses }, ms (1000), 64);
        CHECK_EQ ((int) p.events.size(), 8);
        if (p.events.size() >= 2)
            CHECK (p.events[1].first == ms (250) && p.events[1].second < 0.5f);
        HoldTriggerNode longHold;
        longHold.setParameter ("time_ms", 250.0f);   // retriggered before it ends: one long "on"
        const auto q = probeLogic (longHold, { pulses }, ms (1500), 64);
        CHECK_EQ ((int) q.events.size(), 2);
        if (q.events.size() == 2)
            CHECK (q.events[1].first == ms (950));
    }
    {
        ChanceTriggerNode c;
        c.setParameter ("chance", 0.0f);
        CHECK_EQ (probeLogic (c, { pulses }, ms (1000), 64).ons(), 0);
        ChanceTriggerNode all;
        all.setParameter ("chance", 100.0f);
        CHECK_EQ (probeLogic (all, { pulses }, ms (1000), 64).ons(), 4);
    }
    {
        LogicTriggerNode l;   // A and B
        const std::vector<std::pair<long long, float>> a { { ms (100), 1 }, { ms (400), 0 } }, b { { ms (200), 1 }, { ms (300), 0 } };
        const auto p = probeLogic (l, { a, b }, ms (600), 64);
        CHECK_EQ ((int) p.events.size(), 2);
        if (p.events.size() == 2)
            CHECK (p.events[0].first == ms (200) && p.events[1].first == ms (300));
        LogicTriggerNode notA;
        notA.setParameter ("mode", 4.0f);
        const auto q = probeLogic (notA, { a, b }, ms (600), 64);
        CHECK_EQ ((int) q.events.size(), 3);   // on at start, off at 100, on at 400
    }
    {
        TimerTriggerNode t;
        t.setParameter ("interval_s", 0.25f);
        const auto p = probeLogic (t, {}, ms (1010), 64);
        CHECK_EQ (p.ons(), 4);
    }
}

TEST (action_nodes_send_app_actions_and_audio_actions_act_sample_accurately)
{
    AppActionQueue q;
    {
        PlaySoundActionNode n (&q);
        n.setTextProperty ("pad", "pad_3");
        n.setParameter ("action", 2.0f);   // play while on
        probeLogic (n, { { { 100, 1 }, { 5000, 0 } } }, 6400, 64);
        AppAction a;
        CHECK (q.pop (a) && a.type == AppAction::Type::playPad && std::string (a.text) == "pad_3");
        CHECK (q.pop (a) && a.type == AppAction::Type::stopPad);
        CHECK (! q.pop (a));
        CHECK_EQ (n.getSentCount(), 2);
        PlaySoundActionNode none (&q);   // no pad chosen: nothing sent
        probeLogic (none, { { { 100, 1 } } }, 640, 64);
        CHECK (! q.pop (a));
    }
    {
        AppActionNode n (&q);
        n.setParameter ("action", 1.0f);   // mute while on
        probeLogic (n, { { { 10, 1 }, { 900, 0 } } }, 1280, 64);
        AppAction a;
        CHECK (q.pop (a) && a.type == AppAction::Type::muteOn);
        CHECK (q.pop (a) && a.type == AppAction::Type::muteOff);
    }
    {
        // Trigger gate in a graph: Button -> gate. Closed until pressed.
        GraphRun g;
        NodeGraph graph;
        graph.addNode ("in", "input");
        graph.addNode ("gate", "act_gate").params["fade_ms"] = 0.0f;
        graph.addNode ("btn", "trig_button");
        graph.addNode ("hold", "trig_hold").params["time_ms"] = 100.0f;
        graph.addNode ("out", "output");
        graph.connect ("in", 0, "gate", 0);
        graph.connect ("btn", 0, "hold", 0);
        graph.connect ("hold", 0, "gate", 1);
        graph.connect ("gate", 0, "out", 0);
        CHECK (g.rt.setGraph (graph).empty());
        g.settle();
        auto x = sine (200.0, 48000.0, 64 * 40, 0.5f);
        CHECK (rms (g.run (x), 0, x.size()) < 1e-6);
        g.rt.getNodeAs<ButtonTriggerNode> ("btn")->press();
        const auto y = g.run (sine (200.0, 48000.0, 48000 / 64 * 64 / 4, 0.5f));
        CHECK (rms (y, 0, 4800) > 0.3);       // open for 100 ms
        CHECK (rms (y, 5000, 11000) < 1e-6);   // closed again
    }
    {
        SharedText t;
        t.set (std::string (100, 'x'));
        CHECK_EQ ((int) t.get().size(), SharedText::capacity - 1);
    }
}

//==============================================================================
TEST (sound_match_finds_the_reference_in_speech)
{
    auto speech = loadSpeech ("goforward.raw");
    if (speech.empty())
    {
        std::printf ("    (speech recordings not available - skipped)\n");
        return;
    }
    const double sr = 48000.0;
    // Reference: 0.55 - 1.35 s of "go forward ten meters" (roughly "forward").
    SoundMatchNode n;
    n.prepare (sr, 64);
    CHECK (n.setReference (speech.data() + 8800, 12800, 16000.0).empty());
    CHECK (n.getReferenceFrames() > 30);

    auto present = [&] (const std::vector<float>& s16, float noise)
    {
        SoundMatchNode m;
        m.setParameter ("similarity", 70.0f);
        m.prepare (sr, 64);
        m.setReference (speech.data() + 8800, 12800, 16000.0);
        std::mt19937 rng (2);
        std::normal_distribution<float> nd (0.0f, noise);
        auto x = resample (s16, 16000.0, sr);
        x.insert (x.begin(), (size_t) (sr * 0.5), 0.0f);
        x.insert (x.end(), (size_t) (sr * 0.5), 0.0f);
        for (auto& v : x)
            v = v * (noise > 0.0f ? 0.7f : 1.0f) + (noise > 0.0f ? nd (rng) : 0.0f);   // quieter + noise
        x.resize (x.size() / 64 * 64);
        float best = 0.0f;
        int ons = 0;
        // Track the best similarity while probing.
        m.prepare (sr, 64);
        EventBuffer out;
        EventBuffer* outs[2] = { nullptr, &out };
        const EventBuffer* ins[1] = { nullptr };
        EventIo io { ins, 1, outs, 2 };
        std::vector<float> l (64), r (64);
        float* ch[2] = { l.data(), r.data() };
        std::vector<AudioView> in { { ch, 2, 64, false } }, o { { ch, 2, 64, false }, { ch, 2, 64, false } };
        for (size_t pos = 0; pos + 64 <= x.size(); pos += 64)
        {
            std::copy (x.begin() + (std::ptrdiff_t) pos, x.begin() + (std::ptrdiff_t) pos + 64, l.begin());
            r = l;
            out.clear();
            m.setEventIo (&io);
            m.process (in, o, 64);
            for (int e = 0; e < out.count; ++e)
                ons += out.events[e].isOn() ? 1 : 0;
            best = std::max (best, m.getRecentSimilarity());
        }
        return std::make_pair (best, ons);
    };
    const auto self = present (speech, 0.0015f);      // ~26 dB below the speech
    const auto selfNoisy = present (speech, 0.003f);  // ~20 dB
    const auto other1 = present (loadSpeech ("numbers.raw"), 0.003f);
    const auto other2 = present (loadSpeech ("something.raw"), 0.003f);
    std::printf ("    same recording in more noise: %.0f %%\n", selfNoisy.first);
    CHECK (selfNoisy.first > other1.first + 15.0f && selfNoisy.first > other2.first + 15.0f);
    std::printf ("    best similarity: same recording %.0f %% (%d hits), numbers %.0f %% (%d), something %.0f %% (%d)\n",
                 self.first, self.second, other1.first, other1.second, other2.first, other2.second);
    CHECK_EQ (self.second, 1);
    CHECK_EQ (other1.second, 0);
    CHECK_EQ (other2.second, 0);
    CHECK (self.first > other1.first + 15.0f && self.first > other2.first + 15.0f);

    // Bad references are refused with a reason.
    std::vector<float> silence (16000, 0.0f);
    CHECK (! n.setReference (silence.data(), (int) silence.size(), 16000.0).empty());
    CHECK (! n.loadReference ("/nonexistent/sound.wav").empty());

    // Recording from the input.
    SoundMatchNode rec;
    rec.prepare (sr, 64);
    rec.startRecording (0.5);
    CHECK (rec.isRecording());
    renderNode (rec, sine (300.0, sr, 64 * 400, 0.3f), 64);
    const auto take = rec.takeRecording();
    CHECK_EQ ((int) take.size(), 8000);
    CHECK (! rec.isRecording());
}

namespace {
struct KeywordRun { int triggers = 0, detections = 0, rejected = 0; KeywordTriggerNode::Status status {}; };

/** Feeds `x` (48 kHz) through a Keyword node listening for `word`, in step
    with its worker (as real time would be). */
KeywordRun runKeyword (const std::string& word, const std::vector<float>& input, float sensitivity = 50.0f)
{
    const double sr = 48000.0;
    auto x = input;
    x.insert (x.end(), (size_t) sr, 0.0f);
    x.resize (x.size() / 128 * 128);
    KeywordTriggerNode n;
    n.setTextProperty ("keyword", word);
    n.setParameter ("sensitivity", sensitivity);
    EventProbe p;
    n.prepare (sr, 128);
    // Wait for the model before feeding audio (as the app would be running already).
    for (int i = 0; i < 400 && (n.getStatus() == KeywordTriggerNode::Status::noKeyword
                                || n.getStatus() == KeywordTriggerNode::Status::loading); ++i)
        std::this_thread::sleep_for (std::chrono::milliseconds (25));
    KeywordRun result;
    result.status = n.getStatus();
    EventBuffer out;
    EventBuffer* outs[2] = { nullptr, &out };
    const EventBuffer* ins[1] = { nullptr };
    EventIo io { ins, 1, outs, 2 };
    std::vector<float> l (128), r (128);
    float* ch[2] = { l.data(), r.data() };
    std::vector<AudioView> in { { ch, 2, 128, false } }, o { { ch, 2, 128, false }, { ch, 2, 128, false } };
    for (size_t pos = 0; pos + 128 <= x.size(); pos += 128)
    {
        std::copy (x.begin() + (std::ptrdiff_t) pos, x.begin() + (std::ptrdiff_t) pos + 128, l.begin());
        r = l;
        out.clear();
        n.setEventIo (&io);
        n.process (in, o, 128);
        for (int e = 0; e < out.count; ++e)
            p.events.push_back ({ (long long) pos, out.events[e].value });
        if (pos % (128 * 64) == 0)
            n.waitUntilIdle (2000);   // keep the worker in step (real time would)
    }
    n.waitUntilIdle (5000);
    // Flush: a few silent blocks so a late detection reaches the output.
    std::fill (l.begin(), l.end(), 0.0f);
    r = l;
    for (int b = 0; b < 20; ++b)
    {
        out.clear();
        n.process (in, o, 128);
        for (int e = 0; e < out.count; ++e)
            p.events.push_back ({ (long long) x.size(), out.events[e].value });
    }
    result.triggers = p.ons();
    result.detections = n.getDetections();
    result.rejected = n.getRejected();
    return result;
}

void useTestSpeechModel()
{
#ifdef VC_SPEECH_MODEL_DIR
    speech::setModelDirectory (VC_SPEECH_MODEL_DIR);
#endif
}
} // namespace

TEST (keyword_spotting_hears_the_word_and_ignores_others)
{
    if (! speech::isAvailable())
    {
        std::printf ("    (keyword detection not compiled in - skipped)\n");
        return;
    }
    useTestSpeechModel();
    CHECK (speech::normalisePhrase ("  Hey, COMPUTER!! ") == "hey computer");
    auto speech16 = loadSpeech ("goforward.raw");
    if (speech16.empty())
        return;
    const auto x = resample (speech16, 16000.0, 48000.0);

    const auto forward = runKeyword ("forward", x);
    std::printf ("    \"forward\": status %d, %d trigger(s), %d detection(s)\n", (int) forward.status, forward.triggers, forward.detections);
    CHECK (forward.status == KeywordTriggerNode::Status::listening);
    CHECK_EQ (forward.triggers, 1);
    const auto meters = runKeyword ("meters", x);
    CHECK_EQ (meters.triggers, 1);
    const auto banana = runKeyword ("banana", x);
    std::printf ("    \"banana\": %d trigger(s)\n", banana.triggers);
    CHECK_EQ (banana.triggers, 0);
    // The user's report: "hello" fired on everything. Not in "go forward ten meters".
    const auto hello = runKeyword ("hello", x);
    CHECK_EQ (hello.triggers, 0);
    CHECK (runKeyword ("xqzvw", x).status == KeywordTriggerNode::Status::unknownWord);

    speech::setModelDirectory ("/nonexistent");
    CHECK (runKeyword ("forward", x).status == KeywordTriggerNode::Status::modelMissing);
    useTestSpeechModel();
}

TEST (keyword_fires_every_time_the_word_is_repeated)
{
    // The user's report (0.4.0): "hello" worked the first time, not the next
    // few. Three repeats, 1.5 s apart: three triggers, and every match the
    // node saw is listed with a reason.
    if (! speech::isAvailable())
        return;
    useTestSpeechModel();
    auto speech16 = loadSpeech ("goforward.raw");
    if (speech16.empty())
        return;
    const auto once = resample (speech16, 16000.0, 48000.0);
    std::vector<float> x;
    for (int i = 0; i < 3; ++i)
    {
        x.insert (x.end(), once.begin(), once.end());
        x.insert (x.end(), (size_t) (1.5 * 48000.0), 0.0f);
    }
    const auto r = runKeyword ("forward", x);
    std::printf ("    3 x \"forward\": %d trigger(s), %d turned down\n", r.triggers, r.rejected);
    CHECK_EQ (r.triggers, 3);
    const auto m = runKeyword ("meters", x);
    CHECK_EQ (m.triggers, 3);

    // Plain-language reasons.
    KeywordTriggerNode::Match match;
    match.verdict = speech::KeywordVerify::Verdict::tooShort;
    match.details.seconds = 0.12;
    match.details.minSeconds = 0.27;
    CHECK (juce::String (KeywordTriggerNode::describe (match)).startsWith ("Too short: 0.12 s"));
    match.verdict = speech::KeywordVerify::Verdict::lowScore;
    match.score = -9.0;
    match.threshold = -5.0;
    CHECK (juce::String (KeywordTriggerNode::describe (match)).contains ("needs -5"));
}

TEST (keyword_ignores_noise_breath_clicks_and_hum)
{
    using V = speech::KeywordVerify;
    // The second check on its own (16 kHz).
    {
        std::mt19937 rng (7);
        std::normal_distribution<float> g (0.0f, 1.0f);
        auto make = [] (int n, auto fn)
        {
            std::vector<std::int16_t> v ((size_t) n);
            for (int i = 0; i < n; ++i)
                v[(size_t) i] = (std::int16_t) std::clamp (fn (i) * 32767.0f, -32767.0f, 32767.0f);
            return v;
        };
        // A voiced, word-like buzz: 140 Hz with harmonics, swelling over 0.5 s.
        const auto vowel = make (8000, [] (int i)
        {
            const float t = (float) i / 16000.0f, env = std::sin (3.14159f * t / 0.5f);
            return env * 0.3f * (std::sin (6.2832f * 140.0f * t) + 0.5f * std::sin (6.2832f * 280.0f * t) + 0.3f * std::sin (6.2832f * 420.0f * t));
        });
        CHECK (V::check (vowel.data(), (int) vowel.size(), 4, -70.0) == V::Verdict::accepted);
        CHECK (V::check (vowel.data(), 1600, 4, -70.0) == V::Verdict::tooShort);   // 0.1 s for 4 phones
        const auto hiss = make (8000, [&] (int) { return 0.1f * g (rng); });
        CHECK (V::check (hiss.data(), (int) hiss.size(), 4, -70.0) == V::Verdict::notVoiced);
        float lp = 0.0f;
        const auto rumble = make (8000, [&] (int) { lp = 0.995f * lp + 0.05f * g (rng); return 0.3f * lp; });
        CHECK (V::check (rumble.data(), (int) rumble.size(), 4, -70.0) != V::Verdict::accepted);
        // A steady hum is voiced, but it IS the background: not louder than the floor.
        const auto hum = make (48000, [] (int i) { return 0.2f * std::sin (6.2832f * 100.0f * (float) i / 16000.0f); });
        V::Floor floor;
        floor.push (hum.data(), (int) hum.size());
        CHECK (V::check (hum.data() + 16000, 8000, 4, floor.db()) == V::Verdict::tooQuiet);
        CHECK (V::check (vowel.data(), (int) vowel.size(), 4, floor.db()) == V::Verdict::tooQuiet);
        CHECK (V::log10ThresholdFor (50.0) < 0.0 && V::log10ThresholdFor (0.0) > V::log10ThresholdFor (100.0));
    }

    if (! speech::isAvailable())
    {
        std::printf ("    (keyword detection not compiled in - skipped)\n");
        return;
    }
    useTestSpeechModel();
    // 8 s of each kind of background at 48 kHz: "hello" must never fire, even
    // at the highest sensitivity.
    const double sr = 48000.0;
    const int len = (int) (8 * sr);
    std::mt19937 rng (11);
    std::normal_distribution<float> g (0.0f, 1.0f);
    struct Bg { const char* name; std::vector<float> x; };
    std::vector<Bg> backgrounds;
    auto add = [&] (const char* name, auto fn)
    {
        std::vector<float> x ((size_t) len);
        for (int i = 0; i < len; ++i)
            x[(size_t) i] = std::clamp (fn (i), -1.0f, 1.0f);
        backgrounds.push_back ({ name, std::move (x) });
    };
    add ("hiss", [&] (int) { return 0.1f * g (rng); });
    float lp = 0.0f;
    add ("rumble", [&] (int) { lp = 0.998f * lp + 0.03f * g (rng); return 0.3f * lp; });
    add ("hum", [] (int i) { const float t = (float) i / 48000.0f; return 0.2f * std::sin (6.2832f * 100.0f * t) + 0.1f * std::sin (6.2832f * 200.0f * t); });
    float bp = 0.0f;
    add ("breathing", [&] (int i) { const float env = 0.5f * (1.0f - std::cos (6.2832f * (float) i / (3.0f * 48000.0f))); bp = 0.9f * bp + 0.1f * g (rng); return 0.15f * env * bp; });
    float k = 0.0f;
    add ("keyboard", [&] (int i) { const int p = i % 7200; k = p < 240 ? 0.6f * g (rng) : 0.7f * k; return k + 0.002f * g (rng); });
    add ("claps", [&] (int i) { const int p = i % 12000; return p < 600 ? 0.5f * g (rng) * std::exp (-(float) p / 90.0f) : 0.003f * g (rng); });
    int total = 0;
    for (const auto& bg : backgrounds)
    {
        const auto r = runKeyword ("hello", bg.x, 100.0f);
        std::printf ("    %-10s %d trigger(s), %d ignored\n", bg.name, r.triggers, r.rejected);
        CHECK_EQ (r.triggers, 0);
        total += r.triggers;
    }
    CHECK_EQ (total, 0);
}

//==============================================================================
namespace {
/** sg_1: in -> gain (+6 dB) -> out, with a trigger input forwarded to a trigger output. */
NodeGraph graphWithSubgraph (int instances)
{
    NodeGraph g;
    SubgraphDef def;
    def.id = "sg_1";
    def.name = "Louder";
    def.nodes.push_back ({ "i", "sub_in", {}, { { "name", "Voice" } }, 0, 0 });
    def.nodes.push_back ({ "g", "gain", { { "gain_db", 6.0f } }, {}, 100, 0 });
    def.nodes.push_back ({ "o", "sub_out", {}, {}, 200, 0 });
    def.nodes.push_back ({ "ti", "sub_in", { { "signal", 1.0f } }, { { "name", "Cue" } }, 0, 100 });
    def.nodes.push_back ({ "to", "sub_out", { { "signal", 1.0f } }, {}, 200, 100 });
    def.connections = { { { "i", 0 }, { "g", 0 } }, { { "g", 0 }, { "o", 0 } }, { { "ti", 0 }, { "to", 0 } } };
    g.subgraphs.push_back (def);
    g.addNode ("in", "input");
    std::string prev = "in";
    for (int k = 0; k < instances; ++k)
    {
        const std::string id = "louder_" + std::to_string (k + 1);
        g.addNode (id, "subgraph").props["def"] = "sg_1";
        g.connect (prev, 0, id, 0);
        prev = id;
    }
    g.addNode ("out", "output");
    g.connect (prev, 0, "out", 0);
    return g;
}
} // namespace

TEST (subgraphs_flatten_run_share_values_and_round_trip)
{
    auto g = graphWithSubgraph (2);
    CHECK (g.validate (builtinNodeRegistry()).empty());

    // Ports come from the definition.
    const auto layout = portLayoutOf (g, *g.findNode ("louder_1"), builtinNodeRegistry());
    CHECK_EQ ((int) layout.inputs.size(), 2);
    CHECK_EQ ((int) layout.outputs.size(), 2);
    if (layout.inputs.size() == 2)
    {
        CHECK (layout.inputs[0].kind == PortKind::audio && layout.inputs[0].name == "Voice");
        CHECK (layout.inputs[1].kind == PortKind::event && layout.inputs[1].name == "Cue");
    }

    std::string error;
    const auto flat = flattenSubgraphs (g, &error);
    CHECK (flat.has_value());
    if (flat)
    {
        CHECK (flat->graph.findNode ("louder_1/g") != nullptr && flat->graph.findNode ("louder_2/g") != nullptr);
        CHECK (flat->graph.findNode ("louder_1") == nullptr);
        CHECK_EQ ((int) flat->instances.at ("sg_1").size(), 2);
    }

    // Runs: two instances of +6 dB = +12 dB, zero latency.
    GraphRun run;
    CHECK (run.rt.setGraph (g).empty());
    run.settle();
    CHECK_EQ (run.rt.getLatencySamples(), 0);
    auto x = sine (300.0, 48000.0, 64 * 50, 0.1f);
    auto y = run.run (x);
    CHECK_NEAR (rms (y, 640, y.size()) / rms (x, 640, x.size()), std::pow (10.0, 12.0 / 20.0), 0.02);

    // Editing the first instance's live node reaches the other after a sync.
    CHECK (run.rt.firstInstancePrefix ("sg_1") == "louder_1/");
    run.rt.getNode ("louder_1/g")->setParameter ("gain_db", 0.0f);
    run.rt.syncSubgraphInstances();
    CHECK_NEAR (run.rt.getNode ("louder_2/g")->getParameter ("gain_db"), 0.0, 1e-6);
    // Snapshot saves the definition's values, not the instances'.
    const auto snap = run.rt.snapshotGraph();
    CHECK (snap.findSubgraph ("sg_1") != nullptr);
    CHECK (snap.findNode ("louder_1/g") == nullptr);

    // JSON round trip keeps definitions and props.
    const auto back = NodeGraph::fromJson (g.toJson());
    CHECK (back.has_value() && *back == g);

    // Nesting works; recursion is an error, not a hang.
    auto nested = g;
    SubgraphDef outer;
    outer.id = "sg_2";
    outer.name = "Twice";
    outer.nodes.push_back ({ "i", "sub_in", {}, {}, 0, 0 });
    outer.nodes.push_back ({ "a", "subgraph", {}, { { "def", "sg_1" } }, 100, 0 });
    outer.nodes.push_back ({ "o", "sub_out", {}, {}, 200, 0 });
    outer.connections = { { { "i", 0 }, { "a", 0 } }, { { "a", 0 }, { "o", 0 } } };
    nested.subgraphs.push_back (outer);
    nested.addNode ("twice", "subgraph").props["def"] = "sg_2";
    CHECK (nested.validate (builtinNodeRegistry()).empty());
    const auto nflat = flattenSubgraphs (nested, &error);
    CHECK (nflat.has_value() && nflat->graph.findNode ("twice/a/g") != nullptr);

    auto loop = nested;
    loop.findSubgraph ("sg_1")->nodes.push_back ({ "x", "subgraph", {}, { { "def", "sg_2" } }, 0, 300 });
    CHECK (! flattenSubgraphs (loop, &error).has_value());
    CHECK (! error.empty());
    CHECK (! loop.validate (builtinNodeRegistry()).empty());

    // A missing definition is an error too.
    auto missing = g;
    missing.findNode ("louder_1")->props["def"] = "nope";
    CHECK (! missing.validate (builtinNodeRegistry()).empty());
    CHECK (newSubgraphId (g) == "sg_2");
}

TEST (graph_v2_files_load_into_schema_v3)
{
    juce::TemporaryFile tmp (".json");
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":2,
        "nodes":[{"id":"mic","type":"input"},{"id":"delay_1","type":"delay","params":{"time_ms":5000}},{"id":"mixer","type":"mixer"},
                 {"id":"limiter","type":"limiter"},{"id":"out","type":"output"}],
        "connections":[{"from":"mic:out0","to":"delay_1:in0"},{"from":"delay_1:out0","to":"mixer:in0"},
                       {"from":"mixer:out0","to":"limiter:in0"},{"from":"limiter:out0","to":"out:in0"}]})"));
    const auto live = GraphPersistence::loadLive (tmp.getFile());
    CHECK (! live.failSafe);
    const auto& g = live.graph;
    CHECK (g.findNode ("delay_1") != nullptr);
    if (g.findNode ("delay_1") != nullptr)
        CHECK (g.findNode ("delay_1")->params.count ("feedback") == 0);   // -> the new default: one echo
}

TEST (trigger_and_action_nodes_survive_fuzz)
{
    // Every trig_* / act_* node: random block sizes, parameters, trigger
    // events on every port, loud / NaN / inf audio. Must stay finite (where
    // it passes audio), never crash, never push more actions than events in.
    AppActionQueue queue;
    const NodeContext ctx { nullptr, &queue };
    for (const auto* info : builtinNodeRegistry().list())
    {
        const std::string type = info->typeId;
        if (type.rfind ("trig_", 0) != 0 && type.rfind ("act_", 0) != 0)
            continue;
        if (type == "trig_keyword")   // its worker thread is covered by keyword_spotting_*
            continue;
        for (double sr : { 44100.0, 96000.0 })
        {
            std::mt19937 rng (11);
            std::uniform_real_distribution<float> u (0.0f, 1.0f);
            auto node = info->create (ctx);
            node->prepare (sr, 512);
            std::vector<std::vector<float>> bufs (8, std::vector<float> (512));
            std::vector<float*> ptr;
            for (auto& b : bufs)
                ptr.push_back (b.data());
            std::vector<AudioView> in, out;
            for (int p = 0; p < node->getNumInputPorts(); ++p)
                in.push_back ({ ptr.data() + 2 * (p % 4), 2, 512, false });
            for (int p = 0; p < node->getNumOutputPorts(); ++p)
                out.push_back ({ ptr.data() + 2 * (p % 4), 2, 512, false });
            EventBuffer evIn[4], evOut[4];
            const EventBuffer* ins[4] = { &evIn[0], &evIn[1], &evIn[2], &evIn[3] };
            EventBuffer* outs[4] = { &evOut[0], &evOut[1], &evOut[2], &evOut[3] };
            EventIo io { ins, 4, outs, 4 };
            node->setEventIo (&io);
            bool finite = true;
            for (int block = 0; block < 300; ++block)
            {
                const int n = 1 + (int) (u (rng) * 511.0f);
                for (auto& b : bufs)
                    for (int i = 0; i < n; ++i)
                        b[(size_t) i] = (u (rng) - 0.5f) * (block % 50 == 7 ? 100.0f : 1.0f);
                if (block == 33)
                    bufs[0][0] = std::numeric_limits<float>::quiet_NaN();
                if (block == 34)
                    bufs[0][1] = std::numeric_limits<float>::infinity();
                for (auto& e : evIn)
                {
                    e.clear();
                    if (u (rng) < 0.3f)
                        e.push ((int) (u (rng) * (float) (n - 1)), u (rng) < 0.5f ? 1.0f : 0.0f);
                }
                for (auto& e : evOut)
                    e.clear();
                if (block % 40 == 20)
                    for (const auto& d : node->getParameterDescriptors())
                        node->setParameter (d.id, d.minValue + (d.maxValue - d.minValue) * u (rng));
                node->process (in, out, n);
                for (auto& e : evOut)
                    for (int k = 0; k < e.count; ++k)
                    {
                        CHECK (e.events[k].offset >= 0 && e.events[k].offset < n);
                        CHECK (std::isfinite (e.events[k].value));
                    }
                if (block > 40 && block % 50 != 7 && block % 50 != 8 && ! out.empty() && type.rfind ("act_", 0) == 0)
                    for (int i = 0; i < n; ++i)
                        finite = finite && std::isfinite (out[0].channels[0][i]);
                AppAction a;
                while (queue.pop (a)) {}
            }
            node->reset();
            if (! finite)
                std::printf ("    %s @ %.0f: non-finite output\n", type.c_str(), sr);
            CHECK (finite);
        }
    }
}

TEST (graph_document_collapses_edits_and_expands_subgraphs)
{
    NodeGraph g;
    g.addNode ("input", "input", 0, 0);
    g.addNode ("dist_1", "distortion", 200, 0).params["drive_db"] = 18.0f;
    g.addNode ("gain_1", "gain", 400, 0).params["gain_db"] = -6.0f;
    g.addNode ("output", "output", 600, 0);
    g.connect ("input", 0, "dist_1", 0);
    g.connect ("dist_1", 0, "gain_1", 0);
    g.connect ("gain_1", 0, "output", 0);
    CHECK (g.validate (builtinNodeRegistry()).empty());

    const auto x = sine (330.0, 48000.0, 64 * 200, 0.4f);
    auto render = [&x] (const NodeGraph& graph)
    {
        GraphRun run;
        const auto err = run.rt.setGraph (graph);
        CHECK (err.empty());
        if (! err.empty())
            std::printf ("    setGraph: %s\n", err.c_str());
        run.settle();
        return run.run (x);
    };
    const auto reference = render (g);

    GraphDocument doc;
    doc.reset (g);
    std::string why;
    CHECK (doc.collapseToSubgraph ({ "input", "output" }, "Nothing", &why).empty());   // I/O stays outside
    CHECK (! why.empty());
    const auto inst = doc.collapseToSubgraph ({ "dist_1", "gain_1" }, "Crunch", &why);
    CHECK (! inst.empty());
    CHECK (doc.undoName() == "Make subgraph");
    const auto& top = doc.graph();
    CHECK_EQ ((int) top.nodes.size(), 3);
    CHECK_EQ ((int) top.subgraphs.size(), 1);
    CHECK (top.validate (builtinNodeRegistry()).empty());
    if (top.subgraphs.size() == 1)
    {
        const auto& def = top.subgraphs[0];
        CHECK (def.name == "Crunch");
        CHECK_EQ ((int) def.nodes.size(), 4);   // dist, gain, In, Out
        int ins = 0, outs = 0;
        for (const auto& n : def.nodes)
        {
            ins += n.type == "sub_in" ? 1 : 0;
            outs += n.type == "sub_out" ? 1 : 0;
        }
        CHECK_EQ (ins, 1);
        CHECK_EQ (outs, 1);
    }
    // Same sound: the subgraph is the same processing.
    const auto collapsed = render (doc.graph());
    double diff = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
        diff = std::max (diff, (double) std::abs (collapsed[i] - reference[i]));
    CHECK (diff < 1e-5);

    // Editing inside: the view is the definition, edits land in the graph.
    CHECK (doc.enterSubgraph (inst));
    CHECK (doc.inSubgraph());
    CHECK_EQ ((int) doc.view().nodes.size(), 4);
    const auto channelInside = doc.addNode ("input", 0, 0);   // channel nodes may go anywhere (D38)...
    CHECK (! channelInside.empty());
    CHECK (doc.undo());
    CHECK (doc.inSubgraph());
    CHECK (doc.addNode ("output", 0, 0).empty());              // ...outputs only in the main graph
    const auto inner = doc.addNode ("reverb", 300, 200);
    CHECK (! inner.empty());
    CHECK (doc.graph().subgraphs[0].nodes.size() == 5);
    CHECK (doc.setBypassed ("gain_1", true));
    CHECK (doc.graph().subgraphs[0].nodes[1].bypassed || doc.graph().subgraphs[0].nodes[0].bypassed);
    CHECK (doc.undo());   // bypass
    CHECK (doc.undo());   // reverb
    CHECK (doc.inSubgraph());
    CHECK_EQ ((int) doc.view().nodes.size(), 4);
    CHECK (doc.exitSubgraph());
    CHECK (! doc.inSubgraph());
    CHECK (doc.addNode ("sub_in", 0, 0).empty());   // ports only inside a subgraph

    // Reuse: a second instance shares the definition.
    const auto defId = doc.graph().subgraphs[0].id;
    const auto second = doc.addSubgraphInstance (defId, 400, 300, &why);
    CHECK (! second.empty());
    CHECK_EQ (doc.countInstances (defId), 2);
    // A definition can't contain itself.
    CHECK (doc.enterSubgraph (defId));
    CHECK (doc.addSubgraphInstance (defId, 0, 0, &why).empty());
    CHECK (! why.empty());
    doc.exitToTop();

    // Text properties and parameter values are undo steps.
    const auto trig = doc.addNode ("act_notify", 0, 400);
    CHECK (doc.setTextProperty (trig, "message", "Hello"));
    CHECK (doc.graph().findNode (trig)->props.at ("message") == "Hello");

    // Expanding puts the nodes back; the definition goes with its last use.
    CHECK (doc.removeNodes ({ second, trig }));
    CHECK (doc.expandSubgraph (inst));
    CHECK (doc.graph().subgraphs.empty());
    CHECK (doc.graph().validate (builtinNodeRegistry()).empty());
    CHECK_EQ ((int) doc.graph().nodes.size(), 4);
    const auto expanded = render (doc.graph());
    diff = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
        diff = std::max (diff, (double) std::abs (expanded[i] - reference[i]));
    CHECK (diff < 1e-5);

    // Undo all the way back to the plain chain.
    while (doc.canUndo())
        doc.undo();
    CHECK (doc.graph() == g);
}

TEST (graph_document_parameter_drags_are_single_undo_steps)
{
    NodeGraph g;
    g.addNode ("input", "input", 0, 0);
    g.addNode ("gain_1", "gain", 200, 0);
    g.addNode ("output", "output", 400, 0);
    g.connect ("input", 0, "gain_1", 0);
    g.connect ("gain_1", 0, "output", 0);
    GraphDocument doc;
    doc.reset (g);
    CHECK (doc.setParameters ("gain_1", { { "gain_db", -3.0f } }, "Change Gain"));
    CHECK (doc.undoName() == "Change Gain");
    CHECK (! doc.setParameters ("gain_1", { { "gain_db", -3.0f } }, "Change Gain"));   // no change, no step
    // A drag: gesture + live values synced at the end = one step.
    doc.beginGesture ("Change Gain");
    auto live = doc.graph();
    for (float v : { -4.0f, -5.0f, -6.0f })
    {
        live.findNode ("gain_1")->params["gain_db"] = v;
        doc.syncValues (live);
    }
    doc.endGesture();
    CHECK_NEAR (doc.graph().findNode ("gain_1")->params.at ("gain_db"), -6.0f, 1e-6f);
    CHECK (doc.undo());
    CHECK_NEAR (doc.graph().findNode ("gain_1")->params.at ("gain_db"), -3.0f, 1e-6f);
    CHECK (doc.undo());
    CHECK (doc.graph().findNode ("gain_1")->params.empty());
    CHECK (! doc.canUndo());
}

TEST (templates_use_real_parameters_and_copy_paste_works_between_graphs)
{
    const auto& reg = builtinNodeRegistry();
    auto checkNodes = [&reg] (const std::vector<NodeSpec>& nodes, const std::string& where)
    {
        for (const auto& n : nodes)
        {
            if (n.type == "subgraph")
                continue;
            auto node = reg.create (n.type, {});
            CHECK (node != nullptr);
            if (node == nullptr)
                continue;
            for (const auto& [id, v] : n.params)
            {
                bool found = false;
                for (const auto& d : node->getParameterDescriptors())
                    found = found || (d.id == id && v >= d.minValue && v <= d.maxValue);
                if (! found)
                    std::printf ("    %s: %s has no parameter %s = %g\n", where.c_str(), n.type.c_str(), id.c_str(), v);
                CHECK (found);
            }
        }
    };
    for (const auto& t : graphTemplates())
    {
        checkNodes (t.graph.nodes, t.id);
        CHECK (t.graph.validate (reg).empty());
        for (const auto& issue : GraphRules::check (t.graph))
            if (issue.level == GraphIssue::Level::error)
            {
                std::printf ("    template %s: %s\n", t.id.c_str(), issue.message.c_str());
                CHECK (false);
            }
    }
    for (const auto& t : subgraphTemplates())
    {
        checkNodes (t.def.nodes, t.id);
        GraphDocument doc;
        doc.reset (blankGraph());
        std::string why;
        const auto inst = doc.insertSubgraph (t.def, 100, 100, &why);
        CHECK (! inst.empty());
        if (inst.empty())
            std::printf ("    subgraph template %s: %s\n", t.id.c_str(), why.c_str());
        CHECK (doc.graph().validate (reg).empty());
        CHECK (flattenSubgraphs (doc.graph()).has_value());
    }

    // Copy a subgraph instance + an effect from one graph, paste into another.
    GraphDocument a;
    a.reset (blankGraph());
    const auto inst = a.insertSubgraph (subgraphTemplates()[0].def, 100, 100);
    const auto fx = a.addNode ("reverb", 300, 100);
    std::string why;
    CHECK (a.connect ({ inst, 0 }, { fx, 0 }, &why));
    const auto clip = a.copyNodes ({ inst, fx, "mic" });
    CHECK (! clip.empty());

    GraphDocument b;
    b.reset (blankGraph());
    const auto pasted = b.paste (clip, 500, 500, &why);
    CHECK_EQ ((int) pasted.size(), 3);   // a second Microphone node is fine (D38: channel nodes may repeat)
    CHECK_EQ ((int) b.graph().subgraphs.size(), 1);
    CHECK (b.graph().validate (reg).empty());
    int wires = 0;
    for (const auto& c : b.graph().connections)
        wires += (std::find (pasted.begin(), pasted.end(), c.from.node) != pasted.end()
                  && std::find (pasted.begin(), pasted.end(), c.to.node) != pasted.end()) ? 1 : 0;
    CHECK_EQ (wires, 1);
    // Pasting again reuses the identical definition.
    CHECK_EQ ((int) b.paste (clip, 700, 700).size(), 3);
    CHECK_EQ ((int) b.graph().subgraphs.size(), 1);
    CHECK (b.undoName() == "Paste 3 nodes");
    // Inside a subgraph everything but Output nodes is pasted.
    std::string instId;
    for (const auto& id : pasted)
        if (b.graph().findNode (id)->type == "subgraph")
            instId = id;
    CHECK (b.enterSubgraph (instId));
    const auto inner = b.paste (a.copyNodes ({ "mic", fx, "out" }), 0, 0, &why);
    CHECK_EQ ((int) inner.size(), 2);
    CHECK (b.paste ("not json", 0, 0, &why).empty());
    CHECK (! why.empty());
}
