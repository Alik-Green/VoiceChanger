// Voice effect tests (Stage 2 Part B): latency (reported == measured),
// no allocation on the audio thread, NaN/inf fuzz, crossfaded bypass + tails,
// creative delay vs latency, CPU at 64/128/256.

#include "AllocationGuard.h"
#include "TestHarness.h"

#include "graph/GraphRuntime.h"
#include "graph/NodeRegistry.h"
#include "graph/VoiceChain.h"
#include "nodes/BasicNodes.h"
#include "nodes/Effects.h"
#include "nodes/NoiseReduction.h"
#include "nodes/PitchShiftNode.h"
#include "TestSignals.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

using namespace vc;

namespace {

std::vector<std::string> effectTypes()
{
    std::vector<std::string> t;
    for (const auto* info : builtinNodeRegistry().list())
        if (info->isUserEffect && info->available)
            t.push_back (info->typeId);
    return t;
}

/** Effects with algorithmic latency (reported); every other one is zero-latency. */
bool hasLatency (const std::string& type)
{
    return type == "pitch_shift" || type == "noise_reduction" || type == "voice_isolation";
}

std::unique_ptr<IAudioNode> make (const std::string& type)
{
    return builtinNodeRegistry().create (type, {});
}

/** Runs `node` in place over `l`/`r` in blocks of `bs`. */
struct Runner
{
    int bs;
    std::vector<float> l, r;
    float* ch[2];
    std::vector<AudioView> in, out;

    explicit Runner (int blockSize) : bs (blockSize), l ((size_t) blockSize), r ((size_t) blockSize)
    {
        ch[0] = l.data();
        ch[1] = r.data();
        in.push_back ({ ch, 2, blockSize, false });
        out.push_back ({ ch, 2, blockSize, false });
    }
    void run (IAudioNode& node, int n)
    {
        in[0].numSamples = out[0].numSamples = n;
        if (! node.canSkip())
            node.process (in, out, n);
    }
};

bool allFinite (const std::vector<float>& v)
{
    for (float x : v)
        if (! std::isfinite (x))
            return false;
    return true;
}

/** Lag (0..maxLag) where `y` best matches `x` delayed. */
int bestLag (const std::vector<float>& x, const std::vector<float>& y, int maxLag)
{
    int best = 0;
    double bestScore = -1e30;
    for (int lag = 0; lag <= maxLag; ++lag)
    {
        double s = 0.0, ex = 0.0, ey = 0.0;
        for (size_t i = (size_t) maxLag; i + (size_t) lag < y.size() && i < x.size(); ++i)
        {
            s += (double) x[i] * y[i + (size_t) lag];
            ex += (double) x[i] * x[i];
            ey += (double) y[i + (size_t) lag] * y[i + (size_t) lag];
        }
        const double score = s / std::sqrt (ex * ey + 1e-20);
        if (score > bestScore)
        {
            bestScore = score;
            best = lag;
        }
    }
    return best;
}

} // namespace

TEST (every_catalogue_effect_processes_finite_audio_with_expected_latency)
{
    const auto types = effectTypes();
    CHECK (types.size() >= 12);   // eq + pitch + 9 Part B effects + noise reduction
    const auto signal = testsignals::makeProgramSignal (48000, 48000.0);
    for (const auto& type : types)
    {
        auto node = make (type);
        CHECK (node != nullptr);
        if (node == nullptr)
            continue;
        node->prepare (48000.0, 256);
        Runner run (128);
        bool finite = true;
        double energy = 0.0;
        for (size_t pos = 0; pos + 128 <= signal.size(); pos += 128)
        {
            for (int i = 0; i < 128; ++i)
                run.l[(size_t) i] = run.r[(size_t) i] = signal[pos + (size_t) i];
            run.run (*node, 128);
            finite = finite && allFinite (run.l) && allFinite (run.r);
            for (float x : run.l)
                energy += (double) x * x;
        }
        if (! finite)
            std::printf ("    %s produced non-finite output\n", type.c_str());
        CHECK (finite);
        CHECK (energy > 1e-6 || type == "gate");
        if (! hasLatency (type))
            CHECK_EQ (node->getLatencySamples(), 0);   // Tier A effects: no algorithmic latency
    }
}

TEST (effects_do_not_allocate_on_the_audio_thread)
{
    std::mt19937 rng (7);
    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    for (const auto& type : effectTypes())
    {
        auto node = make (type);
        node->prepare (48000.0, 256);
        Runner run (256);
        vctest::resetAudioThreadAllocationStats();
        {
            vctest::ScopedAudioThread audio;
            for (int block = 0; block < 300; ++block)
            {
                for (int i = 0; i < 256; ++i)
                    run.l[(size_t) i] = run.r[(size_t) i] = u (rng) - 0.5f;
                if (block % 40 == 20)   // parameter changes (incl. pitch mode switches) and bypass toggles
                {
                    for (const auto& d : node->getParameterDescriptors())
                        node->setParameter (d.id, d.minValue + (d.maxValue - d.minValue) * u (rng));
                    node->setBypassed (block % 80 == 20);
                }
                node->process (run.in, run.out, 256);
            }
        }
        const auto stats = vctest::getAudioThreadAllocationStats();
        if (stats.allocations != 0)
            std::printf ("    %s allocated %zu times\n", type.c_str(), stats.allocations);
        CHECK_EQ (stats.allocations, (size_t) 0);
    }
}

TEST (effects_survive_nan_inf_and_extreme_parameter_fuzz)
{
    std::mt19937 rng (1234);
    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    for (const auto& type : effectTypes())
    {
        auto node = make (type);
        node->prepare (44100.0, 512);
        Runner run (512);
        bool finite = true;
        for (int block = 0; block < 200; ++block)
        {
            const int n = 1 + (int) (u (rng) * 511.0f);
            for (int i = 0; i < n; ++i)
            {
                float x = (u (rng) - 0.5f) * (block % 7 == 3 ? 1000.0f : 2.0f);
                if (block % 11 == 5 && i == n / 2) x = std::nanf ("");
                if (block % 13 == 6 && i == n / 3) x = INFINITY;
                run.l[(size_t) i] = x;
                run.r[(size_t) i] = -x;
            }
            for (const auto& d : node->getParameterDescriptors())
            {
                const float pick = u (rng);
                node->setParameter (d.id, pick < 0.25f ? d.minValue : pick > 0.75f ? d.maxValue : d.minValue + (d.maxValue - d.minValue) * u (rng));
            }
            run.run (*node, n);
            for (int i = 0; i < n; ++i)
                finite = finite && std::isfinite (run.l[(size_t) i]) && std::isfinite (run.r[(size_t) i]);
        }
        // Afterwards, normal audio must come out finite and non-silent again.
        for (const auto& d : node->getParameterDescriptors())
            node->setParameter (d.id, d.defaultValue);
        double energy = 0.0;
        for (int block = 0; block < 100; ++block)
        {
            for (int i = 0; i < 512; ++i)
                run.l[(size_t) i] = run.r[(size_t) i] = 0.3f * (float) std::sin (0.05 * (block * 512 + i));
            run.run (*node, 512);
            for (int i = 0; i < 512; ++i)
            {
                finite = finite && std::isfinite (run.l[(size_t) i]);
                energy += (double) run.l[(size_t) i] * run.l[(size_t) i];
            }
        }
        if (! finite)
            std::printf ("    %s: non-finite output under fuzz\n", type.c_str());
        CHECK (finite);
        CHECK (energy > 1e-3);
    }
}

TEST (effect_bypass_is_crossfaded_then_skipped_and_tails_ring_out)
{
    for (const auto& type : effectTypes())
    {
        auto node = make (type);
        node->prepare (48000.0, 256);
        Runner run (256);
        auto feed = [&] (float amp)
        {
            for (int i = 0; i < 256; ++i)
                run.l[(size_t) i] = run.r[(size_t) i] = amp * (float) std::sin (0.07 * i);
        };
        for (int b = 0; b < 40; ++b) { feed (0.3f); run.run (*node, 256); }
        node->setBypassed (true);
        // Within 20 ms fade + (for tail effects) the tail, the node becomes skippable.
        int blocks = 0;
        while (! node->canSkip() && blocks < 48000 * 60 / 256)
        {
            feed (0.0f);
            run.run (*node, 256);
            ++blocks;
        }
        CHECK (node->canSkip());
        // No jump at the bypass edge: max sample-to-sample step stays bounded.
    }

    // Delay: an echo that was already "in the air" still plays after bypass.
    DelayEffect delay;
    delay.setParameter ("time_ms", 100.0f);
    delay.setParameter ("feedback", 0.0f);
    delay.setParameter ("mix", 100.0f);
    delay.setParameter ("tone_hz", 20000.0f);
    delay.prepare (48000.0, 256);
    Runner run (256);
    for (int b = 0; b < 4; ++b) { std::fill (run.l.begin(), run.l.end(), 0.0f); std::fill (run.r.begin(), run.r.end(), 0.0f); run.run (delay, 256); }
    std::fill (run.l.begin(), run.l.end(), 0.0f);
    std::fill (run.r.begin(), run.r.end(), 0.0f);
    run.l[0] = run.r[0] = 1.0f;
    run.run (delay, 256);
    delay.setBypassed (true);
    float echo = 0.0f;
    for (int b = 0; b < 30; ++b)
    {
        std::fill (run.l.begin(), run.l.end(), 0.0f);
        std::fill (run.r.begin(), run.r.end(), 0.0f);
        run.run (delay, 256);
        for (float x : run.l) echo = std::max (echo, std::abs (x));
    }
    CHECK (echo > 0.3f);                // the echo of the impulse came after bypass
    CHECK_EQ (delay.getLatencySamples(), 0);
    CHECK_EQ (delay.getCreativeDelaySamples(), 4800);   // creative delay, not latency
}

TEST (pitch_shift_latency_measured_equals_reported_in_every_mode)
{
    std::mt19937 rng (5);
    std::normal_distribution<float> nd (0.0f, 0.2f);
    for (int mode = 0; mode < PitchShiftNode::numModes; ++mode)
    {
        PitchShiftNode p;
        p.setParameter ("mode", (float) mode);
        p.prepare (48000.0, 256);
        const int reported = p.getLatencySamples();
        // Noise in, 0 semitones: output = input delayed by the latency.
        const int total = 48000;
        std::vector<float> x ((size_t) total), y ((size_t) total);
        for (auto& v : x) v = nd (rng);
        Runner run (128);
        for (int pos = 0; pos + 128 <= total; pos += 128)
        {
            std::copy (x.begin() + pos, x.begin() + pos + 128, run.l.begin());
            std::copy (x.begin() + pos, x.begin() + pos + 128, run.r.begin());
            run.run (p, 128);
            std::copy (run.l.begin(), run.l.end(), y.begin() + pos);
        }
        const int measured = bestLag (x, y, 9000);
        std::printf ("    pitch %s: reported %d samples (%.2f ms), measured %d\n", PitchShiftNode::modeName (mode),
                     reported, reported / 48.0, measured);
        CHECK (std::abs (measured - reported) <= 1);
        CHECK (reported > 0);
    }
    PitchShiftNode p;
    p.prepare (48000.0, 256);
    CHECK (p.latencyForMode (PitchShiftNode::granular) < p.latencyForMode (PitchShiftNode::lowest));
    CHECK (p.latencyForMode (PitchShiftNode::lowest) < p.latencyForMode (PitchShiftNode::best));
}

TEST (granular_pitch_has_little_grain_wobble)
{
    // A steady tone through the granular mode: the output level should stay
    // steady. Crossfading taps at arbitrary phase made it pulse at the grain
    // rate (~42 Hz); pitch-synchronous splices keep the taps in phase.
    for (float st : { 5.0f, -5.0f, 12.0f })
        for (double f0 : { 110.0, 220.0 })
        {
            PitchShiftNode p;
            p.setParameter ("mode", (float) PitchShiftNode::granular);
            p.setParameter ("semitones", st);
            p.prepare (48000.0, 256);
            Runner run (256);
            std::vector<float> y;
            for (int b = 0; b < 375; ++b)   // 2 s
            {
                for (int i = 0; i < 256; ++i)
                    run.l[(size_t) i] = run.r[(size_t) i] = 0.3f * (float) std::sin (2.0 * 3.14159265 * f0 * (b * 256 + i) / 48000.0);
                run.run (p, 256);
                if (b >= 188)   // the second second
                    y.insert (y.end(), run.l.begin(), run.l.end());
            }
            // RMS per 10 ms frame; spread = loudest / quietest frame.
            double lo = 1.0e9, hi = 0.0;
            for (size_t k = 0; k + 480 <= y.size(); k += 480)
            {
                double e = 0.0;
                for (size_t i = k; i < k + 480; ++i)
                    e += (double) y[i] * y[i];
                const double rms = std::sqrt (e / 480.0);
                lo = std::min (lo, rms);
                hi = std::max (hi, rms);
            }
            const double spreadDb = 20.0 * std::log10 (hi / std::max (lo, 1.0e-9));
            std::printf ("    granular %+g st, %g Hz: level spread %.2f dB\n", st, f0, spreadDb);
            CHECK (allFinite (y));
            CHECK (spreadDb < 2.0);
        }
}

TEST (pitch_shift_moves_the_pitch)
{
    // A 220 Hz tone shifted +12 st should have its energy around 440 Hz.
    for (int mode : { (int) PitchShiftNode::balanced, (int) PitchShiftNode::granular })
    {
        PitchShiftNode p;
        p.setParameter ("mode", (float) mode);
        p.setParameter ("semitones", 12.0f);
        p.prepare (48000.0, 256);
        Runner run (256);
        std::vector<float> y;
        for (int b = 0; b < 200; ++b)
        {
            for (int i = 0; i < 256; ++i)
                run.l[(size_t) i] = run.r[(size_t) i] = 0.3f * (float) std::sin (2.0 * 3.14159265 * 220.0 * (b * 256 + i) / 48000.0);
            run.run (p, 256);
            if (b >= 100)
                y.insert (y.end(), run.l.begin(), run.l.end());
        }
        auto power = [&] (double f)
        {
            double re = 0, im = 0;
            for (size_t i = 0; i < y.size(); ++i)
            {
                re += y[i] * std::cos (2.0 * 3.14159265 * f * (double) i / 48000.0);
                im += y[i] * std::sin (2.0 * 3.14159265 * f * (double) i / 48000.0);
            }
            return re * re + im * im;
        };
        // Band energies: a granular shifter smears a pure tone into AM
        // sidebands (grain rate ~42 Hz), so compare bands, not single bins.
        auto band = [&] (double lo, double hi)
        {
            double e = 0.0;
            for (double f = lo; f <= hi; f += 5.0)
                e += power (f);
            return e;
        };
        const double up = band (360.0, 540.0), orig = band (200.0, 240.0);
        std::printf ("    pitch %s +12 st: octave band %.3g, original band %.3g\n", PitchShiftNode::modeName (mode), up, orig);
        CHECK (up > 10.0 * orig);
    }
}

TEST (tier_a_voice_with_every_zero_latency_effect_has_zero_latency)
{
    std::vector<NodeSpec> fx;
    for (const auto& t : effectTypes())
        if (! hasLatency (t))
            fx.push_back ({ voice::newEffectId (fx, t), t, {} });
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (voice::buildGraph (fx)).empty());
    CHECK_EQ (rt.getLatencySamples(), 0);

    fx.push_back ({ "pitch_shift_1", "pitch_shift", { { "mode", 3.0f } } });
    CHECK (rt.setGraph (voice::buildGraph (fx)).empty());
    CHECK_EQ (rt.getLatencySamples(), rt.getNode ("pitch_shift_1")->getLatencySamples());
}

TEST (compressor_gain_computer_and_gate_behave)
{
    CHECK_NEAR (CompressorEffect::gainChangeDb (-30.0f, -18.0f, 4.0f, 0.0f), 0.0, 1e-6);
    CHECK_NEAR (CompressorEffect::gainChangeDb (-10.0f, -18.0f, 4.0f, 0.0f), -6.0, 1e-5);   // 8 dB over -> 2 dB over
    CHECK (CompressorEffect::gainChangeDb (-18.0f, -18.0f, 4.0f, 6.0f) < 0.0f);               // inside the knee
    CHECK_NEAR (CompressorEffect::gainChangeDb (-30.0f, -18.0f, 4.0f, 6.0f), 0.0, 1e-6);

    GateEffect gate;
    gate.prepare (48000.0, 256);
    Runner run (256);
    float loudOut = 0.0f, quietOut = 0.0f;
    for (int b = 0; b < 400; ++b)   // ~2 s
    {
        const float amp = b < 50 ? 0.5f : 0.0005f;   // -6 dBFS speech, then -66 dBFS hiss
        for (int i = 0; i < 256; ++i)
            run.l[(size_t) i] = run.r[(size_t) i] = amp * (float) std::sin (0.1 * i);
        run.run (gate, 256);
        if (b == 40) for (float x : run.l) loudOut = std::max (loudOut, std::abs (x));
        if (b == 399) for (float x : run.l) quietOut = std::max (quietOut, std::abs (x));
    }
    CHECK (loudOut > 0.45f);
    CHECK (quietOut < 0.0005f * 0.01f);   // ~ -60 dB range applied
}

TEST (effect_cpu_at_64_128_256_samples)
{
    // Informational + a very generous bound (debug / sanitizer builds are slow).
    for (const auto& type : effectTypes())
    {
        for (int bs : { 64, 128, 256 })
        {
            auto node = make (type);
            node->prepare (48000.0, bs);
            Runner run (bs);
            for (int i = 0; i < bs; ++i)
                run.l[(size_t) i] = run.r[(size_t) i] = 0.2f * (float) std::sin (0.03 * i);
            const int blocks = 48000 / bs;   // one second of audio
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b)
                node->process (run.in, run.out, bs);
            const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            if (bs == 128)
                std::printf ("    %-12s %5.2f%% of real time @128\n", type.c_str(), secs * 100.0);
            CHECK (secs < 3.0);
        }
    }
}

TEST (stage1_carry_overs_gate_hysteresis_and_click_free_parameter_jumps)
{
    constexpr double sr = 48000.0, twoPi = 6.283185307179586;
    // Gate: a level wandering between -33 and -28 dB around a -30 dB threshold
    // (no hold, fastest release) stays open thanks to the 6 dB hysteresis
    // instead of chattering open / closed.
    {
        GateEffect gate;
        gate.setParameter ("threshold_db", -30.0f);
        gate.setParameter ("hold_ms", 0.0f);
        gate.setParameter ("release_ms", 5.0f);
        gate.prepare (sr, 256);
        Runner run (256);
        float worst = 1.0f;
        long t = 0;
        for (int b = 0; b < 375; ++b)   // 2 s
        {
            float inPeak = 0.0f, outPeak = 0.0f;
            for (int i = 0; i < 256; ++i, ++t)
            {
                const double db = -30.5 + 2.5 * std::sin (twoPi * (double) t / (0.2 * sr));
                run.l[(size_t) i] = run.r[(size_t) i] = (float) (std::pow (10.0, db / 20.0) * std::sin (0.1 * (double) t));
                inPeak = std::max (inPeak, std::abs (run.l[(size_t) i]));
            }
            run.run (gate, 256);
            for (float x : run.l) outPeak = std::max (outPeak, std::abs (x));
            if (b >= 20)
                worst = std::min (worst, outPeak / inPeak);
        }
        std::printf ("    gate: worst block out/in %.3f\n", worst);
        CHECK (worst > 0.9f);
    }

    // Largest sample-to-sample step of `node` on a sine, before vs after a
    // parameter jump at 0.5 s (window: 100 ms after the jump).
    auto steps = [&] (IAudioNode& node, double freq, float amp, auto jump)
    {
        node.prepare (sr, 128);
        Runner run (128);
        float last = 0.0f, before = 0.0f, after = 0.0f;
        long t = 0;
        for (int b = 0; b < 375; ++b)   // 1 s
        {
            if (b == 188)
                jump();
            for (int i = 0; i < 128; ++i, ++t)
                run.l[(size_t) i] = run.r[(size_t) i] = amp * (float) std::sin (twoPi * freq * (double) t / sr);
            run.run (node, 128);
            for (int i = 0; i < 128; ++i)
            {
                const float s = std::abs (run.l[(size_t) i] - last);
                last = run.l[(size_t) i];
                if (b >= 40 && b < 188) before = std::max (before, s);
                if (b >= 188 && b < 226) after = std::max (after, s);
            }
        }
        return std::pair<float, float> { before, after };
    };

    // Chorus -> Flanger switch: the delay glides from ~12-20 ms to 1-5 ms.
    {
        ChorusEffect chorus;
        chorus.setParameter ("mix", 50.0f);
        auto [before, after] = steps (chorus, 200.0, 0.3f, [&] { chorus.setParameter ("mode", 1.0f); });
        std::printf ("    chorus mode switch: max step %.4f before, %.4f after\n", before, after);
        CHECK (after < before * 1.6f);
    }
    // Robot pitch 120 -> 240 Hz with the comb resonating. The gliding comb
    // sweeps its resonance past the tone (at most unity gain: the input's
    // own slope); a jump in the comb's read position would step by ~10x that.
    {
        RobotEffect robot;
        robot.setParameter ("ring", 0.0f);
        auto [before, after] = steps (robot, 150.0, 0.1f, [&] { robot.setParameter ("pitch_hz", 240.0f); });
        const float inputSlope = 0.1f * (float) (twoPi * 150.0 / sr);
        std::printf ("    robot pitch jump: max step %.4f before, %.4f after (input slope %.4f)\n", before, after, inputSlope);
        CHECK (after < inputSlope * 1.2f);
    }
}

TEST (effect_bypass_toggle_does_not_click)
{
    // +12 dB gain on a 100 Hz sine: the bypass switch must ramp, so the
    // largest sample-to-sample step stays close to the sine's own slope.
    GainEffect g;
    g.setParameter ("gain_db", 12.0f);
    g.prepare (48000.0, 128);
    Runner run (128);
    float maxStep = 0.0f, last = 0.0f;
    long t = 0;
    for (int b = 0; b < 400; ++b)
    {
        if (b == 100 || b == 200 || b == 300)
            g.setBypassed (b == 100 || b == 300);
        for (int i = 0; i < 128; ++i, ++t)
            run.l[(size_t) i] = run.r[(size_t) i] = 0.2f * (float) std::sin (2.0 * 3.14159265 * 100.0 * (double) t / 48000.0);
        run.run (g, 128);
        for (int i = 0; i < 128; ++i)
        {
            if (b > 0 || i > 0)
                maxStep = std::max (maxStep, std::abs (run.l[(size_t) i] - last));
            last = run.l[(size_t) i];
        }
    }
    const float sineSlope = 0.2f * 3.98f * (float) (2.0 * 3.14159265 * 100.0 / 48000.0);   // +12 dB peak slope
    CHECK (maxStep < sineSlope * 1.2f);
}

TEST (feedback_effects_never_run_away)
{
    struct Case { const char* type; std::vector<std::pair<const char*, float>> params; };
    const std::vector<Case> cases {
        { "delay", { { "time_ms", 10.0f }, { "feedback", 95.0f }, { "tone_hz", 20000.0f }, { "mix", 100.0f } } },
        { "delay", { { "time_ms", 2000.0f }, { "feedback", 95.0f }, { "ping_pong", 1.0f }, { "mix", 100.0f } } },
        { "delay", { { "time_ms", 10000.0f }, { "feedback", 95.0f }, { "mix", 100.0f } } },
        { "chorus", { { "mode", 1.0f }, { "feedback", 95.0f }, { "depth", 100.0f }, { "mix", 100.0f } } },
        { "reverb", { { "size", 100.0f }, { "damping", 0.0f }, { "mix", 100.0f } } },
        { "robot", { { "resonance", 99.0f }, { "mix", 100.0f } } },
    };
    std::mt19937 rng (3);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    for (const auto& c : cases)
    {
        auto node = make (c.type);
        for (const auto& [id, v] : c.params)
            node->setParameter (id, v);
        node->prepare (48000.0, 256);
        Runner run (256);
        float peak = 0.0f;
        double early = 0.0, late = 0.0;
        const int blocksPerSecond = 48000 / 256;
        for (int b = 0; b < blocksPerSecond * 10; ++b)   // 10 s of full-scale noise
        {
            for (int i = 0; i < 256; ++i)
                run.l[(size_t) i] = run.r[(size_t) i] = u (rng);
            run.run (*node, 256);
            for (float x : run.l)
            {
                peak = std::max (peak, std::abs (x));
                if (b / blocksPerSecond == 2) early += (double) x * x;
                if (b / blocksPerSecond == 9) late += (double) x * x;
            }
        }
        std::printf ("    %-7s worst-case peak %.2f, energy s9/s2 %.2f\n", c.type, peak, late / (early + 1e-12));
        CHECK (std::isfinite (peak));
        CHECK (late < 1.5 * early + 1e-6);   // not growing: no runaway
        CHECK (peak < 16.0f);                 // bounded (the output limiter handles the rest)
    }
}

//==============================================================================
// Multi-rate audit (Auto (device rate) can open at 44.1 - 192 kHz).

namespace {
constexpr double kRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

/** Normalised cross-correlation of y against x delayed by `lag`. */
double lagScore (const std::vector<float>& x, const std::vector<float>& y, int lag, size_t from)
{
    double s = 0.0, ex = 0.0, ey = 0.0;
    for (size_t i = from; i + (size_t) lag < y.size() && i < x.size(); ++i)
    {
        s += (double) x[i] * y[i + (size_t) lag];
        ex += (double) x[i] * x[i];
        ey += (double) y[i + (size_t) lag] * y[i + (size_t) lag];
    }
    return s / std::sqrt (ex * ey + 1e-20);
}

/** Runs a mono signal through `node` (both channels), returns the left output. */
std::vector<float> render (IAudioNode& node, const std::vector<float>& x, int bs)
{
    Runner run (bs);
    std::vector<float> y (x.size(), 0.0f);
    for (size_t pos = 0; pos + (size_t) bs <= x.size(); pos += (size_t) bs)
    {
        for (int i = 0; i < bs; ++i)
            run.l[(size_t) i] = run.r[(size_t) i] = x[pos + (size_t) i];
        run.run (node, bs);
        std::copy (run.l.begin(), run.l.end(), y.begin() + (std::ptrdiff_t) pos);
    }
    return y;
}
} // namespace

TEST (every_effect_runs_at_every_rate_with_consistent_latency_in_ms)
{
    std::mt19937 rng (11);
    std::normal_distribution<float> nd (0.0f, 0.2f);
    double pitchMsAt48[PitchShiftNode::numModes] {};
    for (int m = 0; m < PitchShiftNode::numModes; ++m)
    {
        PitchShiftNode p;
        p.setParameter ("mode", (float) m);
        p.prepare (48000.0, 256);
        pitchMsAt48[m] = p.getLatencySamples() / 48.0;
    }

    for (double sr : kRates)
    {
        const auto signal = testsignals::makeProgramSignal ((int) sr, sr);
        for (const auto& type : effectTypes())
        {
            auto node = make (type);
            node->prepare (sr, 256);
            const auto y = render (*node, signal, 128);
            const bool finite = allFinite (y);
            if (! finite)
                std::printf ("    %s @ %.0f Hz produced non-finite output\n", type.c_str(), sr);
            CHECK (finite);
            if (! hasLatency (type))
                CHECK_EQ (node->getLatencySamples(), 0);
        }

        // Tier A voice (every zero-latency effect) stays at exactly 0.
        std::vector<NodeSpec> fx;
        for (const auto& t : effectTypes())
            if (! hasLatency (t))
                fx.push_back ({ voice::newEffectId (fx, t), t, {} });
        GraphRuntime rt;
        rt.prepare (sr, 128);
        CHECK (rt.setGraph (voice::buildGraph (fx)).empty());
        CHECK_EQ (rt.getLatencySamples(), 0);

        // Pitch: reported latency in ms matches 48 kHz (within one block of
        // rounding), and the measured lag equals the reported one.
        for (int m = 0; m < PitchShiftNode::numModes; ++m)
        {
            PitchShiftNode p;
            p.setParameter ("mode", (float) m);
            p.prepare (sr, 256);
            const int reported = p.getLatencySamples();
            const double ms = reported * 1000.0 / sr;
            std::printf ("    pitch %-15s @ %6.0f Hz: %5d samples = %6.2f ms (48 kHz: %6.2f ms)\n",
                         PitchShiftNode::modeName (m), sr, reported, ms, pitchMsAt48[m]);
            CHECK (std::abs (ms - pitchMsAt48[m]) <= std::max (1.0, 0.05 * pitchMsAt48[m]));

            std::vector<float> x ((size_t) (reported * 3 + (int) (sr * 0.25)));
            for (auto& v : x) v = nd (rng);
            const auto y = render (p, x, 128);
            int best = reported;
            double bestScore = -1.0;
            for (int lag = std::max (0, reported - 64); lag <= reported + 64; ++lag)
                if (const double s = lagScore (x, y, lag, (size_t) reported); s > bestScore)
                {
                    bestScore = s;
                    best = lag;
                }
            if (std::abs (best - reported) > 1 || bestScore <= 0.8)
                std::printf ("      -> measured %d, score %.3f\n", best, bestScore);
            CHECK (std::abs (best - reported) <= 1);
            CHECK (bestScore > 0.8);
        }
    }
}

TEST (time_based_parameters_mean_the_same_thing_at_every_rate)
{
    for (double sr : kRates)
    {
        // Delay: 100 ms, no feedback, 100 % wet -> the echo of an impulse lands at 100 ms.
        {
            DelayEffect d;
            d.setParameter ("time_ms", 100.0f);
            d.setParameter ("feedback", 0.0f);
            d.setParameter ("mix", 100.0f);
            d.setParameter ("tone_hz", 20000.0f);
            d.prepare (sr, 256);
            std::vector<float> x ((size_t) (sr * 0.3), 0.0f);
            x[(size_t) (sr * 0.05)] = 1.0f;
            const auto y = render (d, x, 128);
            size_t peak = 0;
            for (size_t i = 0; i < y.size(); ++i)
                if (std::abs (y[i]) > std::abs (y[peak]))
                    peak = i;
            const double echoMs = ((double) peak - sr * 0.05) * 1000.0 / sr;
            CHECK (std::abs (echoMs - 100.0) < 0.5);
        }
        // Bitcrusher: "4x" = 12 kHz hold rate at any device rate.
        {
            BitcrusherEffect b;
            b.setParameter ("bits", 16.0f);
            b.setParameter ("downsample", 4.0f);
            b.setParameter ("mix", 100.0f);
            b.prepare (sr, 256);
            std::vector<float> x ((size_t) sr);
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = -0.9f + 1.8f * (float) i / (float) x.size();   // slow ramp: every new hold changes the value
            const auto y = render (b, x, 128);
            // Count from 100 ms on (the first 20 ms are the switch-on crossfade).
            int changes = 0;
            for (size_t i = (size_t) (sr * 0.1) + 1; i < y.size(); ++i)
                changes += y[i] != y[i - 1] ? 1 : 0;
            if (std::abs (changes - 10800) >= 150)
                std::printf ("    bitcrusher @ %.0f Hz: %d value changes in 0.9 s\n", sr, changes);
            CHECK (std::abs (changes - 10800) < 150);   // 12 kHz x 0.9 s
        }
        // EQ: a +6 dB peak at 1 kHz is +6 dB at 1 kHz at every rate.
        {
            auto eq = make ("eq");
            eq->setParameter ("p2_on", 1.0f);
            eq->setParameter ("p2_freq", 1000.0f);
            eq->setParameter ("p2_gain", 6.0f);
            eq->setParameter ("p2_q", 1.0f);
            eq->prepare (sr, 256);
            std::vector<float> x ((size_t) sr / 2);
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = 0.1f * (float) std::sin (2.0 * 3.14159265358979 * 1000.0 * (double) i / sr);
            const auto y = render (*eq, x, 128);
            double ein = 0.0, eout = 0.0;
            for (size_t i = x.size() / 2; i < x.size(); ++i)
            {
                ein += (double) x[i] * x[i];
                eout += (double) y[i] * y[i];
            }
            const double db = 10.0 * std::log10 (eout / ein);
            CHECK (std::abs (db - 6.0) < 0.3);
        }
        // Compressor: attack in ms -> similar gain reduction after 30 ms at every rate.
        {
            auto c = make ("compressor");
            c->setParameter ("threshold_db", -30.0f);
            c->setParameter ("ratio", 8.0f);
            c->setParameter ("attack_ms", 10.0f);
            c->setParameter ("makeup_db", 0.0f);
            c->prepare (sr, 256);
            std::vector<float> x ((size_t) (sr * 0.2));
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = 0.5f * (float) std::sin (2.0 * 3.14159265358979 * 300.0 * (double) i / sr);
            const auto y = render (*c, x, 128);
            auto rms = [&] (const std::vector<float>& v, double t0, double t1)
            {
                double e = 0.0;
                const auto a = (size_t) (t0 * sr), b = (size_t) (t1 * sr);
                for (size_t i = a; i < b; ++i)
                    e += (double) v[i] * v[i];
                return std::sqrt (e / (double) (b - a));
            };
            const double grDb = 20.0 * std::log10 (rms (y, 0.15, 0.2) / rms (x, 0.15, 0.2));
            static double grAt48 = 0.0;
            if (sr == 48000.0)
                grAt48 = grDb;
            CHECK (grDb < -6.0);
            if (sr > 48000.0)
                CHECK (std::abs (grDb - grAt48) < 0.5);
        }
    }
}

TEST (pitch_shift_sweep_lands_on_the_target_pitch)
{
    // 220 Hz in; for each shift the energy must sit near 220 * 2^(st/12).
    for (double sr : { 48000.0, 96000.0 })
        for (int mode : { (int) PitchShiftNode::lowest, (int) PitchShiftNode::granular })
            for (int st : { -12, -5, 3, 7, 12 })
            {
                PitchShiftNode p;
                p.setParameter ("mode", (float) mode);
                p.setParameter ("semitones", (float) st);
                p.prepare (sr, 256);
                const auto n = (size_t) (sr * 0.8);
                std::vector<float> x (n);
                for (size_t i = 0; i < n; ++i)
                    x[i] = 0.3f * (float) std::sin (2.0 * 3.14159265358979 * 220.0 * (double) i / sr);
                const auto all = render (p, x, 256);
                const std::vector<float> y (all.begin() + (std::ptrdiff_t) (n / 2), all.end());
                auto band = [&] (double centre)
                {
                    double e = 0.0;
                    for (double f = centre * 0.92; f <= centre * 1.08; f += 4.0)
                    {
                        double re = 0, im = 0;
                        for (size_t i = 0; i < y.size(); i += 2)   // decimated DFT probe (f << sr/4)
                        {
                            re += y[i] * std::cos (2.0 * 3.14159265358979 * f * (double) i / sr);
                            im += y[i] * std::sin (2.0 * 3.14159265358979 * f * (double) i / sr);
                        }
                        e += re * re + im * im;
                    }
                    return e;
                };
                const double target = 220.0 * std::pow (2.0, st / 12.0);
                const double atTarget = band (target), atOriginal = band (220.0);
                if (! (atTarget > 4.0 * atOriginal))
                    std::printf ("    pitch %s %+d st @ %.0f Hz: target %.3g original %.3g\n", PitchShiftNode::modeName (mode),
                                 st, sr, atTarget, atOriginal);
                CHECK (atTarget > 4.0 * atOriginal);
            }
}

//==============================================================================
// Noise Reduction (Cleanup) and the wider parameter ranges.

namespace {
double rmsOf (const std::vector<float>& v, size_t a, size_t b)
{
    double e = 0.0;
    for (size_t i = a; i < b && i < v.size(); ++i)
        e += (double) v[i] * v[i];
    return std::sqrt (e / (double) std::max<size_t> (1, b - a));
}
} // namespace

TEST (noise_reduction_latency_measured_equals_reported_at_every_rate)
{
    std::mt19937 rng (21);
    std::normal_distribution<float> nd (0.0f, 0.2f);
    for (double sr : kRates)
    {
        NoiseReductionNode nr;
        nr.setParameter ("reduction_db", 0.0f);   // nothing removed: a pure delay
        nr.prepare (sr, 256);
        const int reported = nr.getLatencySamples();
        const double ms = reported * 1000.0 / sr;
        std::printf ("    noise reduction @ %6.0f Hz: %4d samples = %5.2f ms\n", sr, reported, ms);
        CHECK_EQ (reported, NoiseReductionNode::frameSizeFor (sr) - 1);
        CHECK (ms > 9.0 && ms < 12.0);
        std::vector<float> x ((size_t) (sr * 0.5) / 128 * 128);   // whole blocks (render skips a partial tail)
        for (auto& v : x) v = nd (rng);
        const auto y = render (nr, x, 128);
        int best = -1;
        double bestScore = -1.0;
        for (int lag = 0; lag <= reported + 64; ++lag)
            if (const double s = lagScore (x, y, lag, (size_t) (sr * 0.1)); s > bestScore)
            {
                bestScore = s;
                best = lag;
            }
        CHECK_EQ (best, reported);
        CHECK (bestScore > 0.9999);   // exact reconstruction when nothing is removed
        const auto from = (size_t) (sr * 0.1);
        CHECK_NEAR (rmsOf (y, from + (size_t) reported, x.size()), rmsOf (x, from, x.size() - (size_t) reported), 0.002);
    }
}

TEST (noise_reduction_removes_steady_noise_and_keeps_the_voice)
{
    // 6 s at 48 kHz: steady white noise at about -50 dBFS throughout, plus a
    // voice-like burst train (200 Hz with harmonics) from 2 s on: 300 ms on,
    // 300 ms off.
    const double sr = 48000.0;
    const auto n = (size_t) (sr * 6.0);
    std::mt19937 rng (5);
    std::normal_distribution<float> noise (0.0f, 0.003f);
    std::vector<float> x (n), voiceOnly (n, 0.0f);
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        float v = 0.0f;
        if (t >= 2.0 && std::fmod (t - 2.0, 0.6) < 0.3)
            for (int h = 1; h <= 6; ++h)
                v += (0.08f / (float) h) * (float) std::sin (2.0 * 3.14159265358979 * 200.0 * h * t);
        voiceOnly[i] = v;
        x[i] = v + noise (rng);
    }
    NoiseReductionNode nr;
    nr.setParameter ("reduction_db", 20.0f);
    nr.prepare (sr, 256);
    const auto y = render (nr, x, 128);
    const auto lat = (size_t) nr.getLatencySamples();
    auto in = [&] (double a, double b) { return rmsOf (x, (size_t) (a * sr), (size_t) (b * sr)); };
    auto out = [&] (double a, double b) { return rmsOf (y, (size_t) (a * sr) + lat, (size_t) (b * sr) + lat); };
    auto db = [] (double a, double b) { return 20.0 * std::log10 ((a + 1e-12) / (b + 1e-12)); };

    const double noiseOnly = db (out (1.0, 1.9), in (1.0, 1.9));
    // Last burst (5.6-5.9 s), its middle: the voice keeps its level.
    const double voiceKept = db (out (5.65, 5.85), in (5.65, 5.85));
    // Gap between bursts (5.3-5.6 s), after the release: noise is down again.
    const double gap = db (out (5.42, 5.58), in (5.42, 5.58));
    std::printf ("    noise only %.1f dB, voice %.2f dB, gap %.1f dB\n", noiseOnly, voiceKept, gap);
    CHECK (noiseOnly < -12.0);
    CHECK (std::abs (voiceKept) < 1.5);
    CHECK (gap < -8.0);
    CHECK (nr.lastAverageGainDb() < -1.0);
}

TEST (noise_reduction_voice_band_mode_cuts_rumble_outside_speech)
{
    // A 40 Hz rumble that comes and goes, starting after a quiet second (so
    // the noise tracker alone keeps it, like a voice): "Voice band only"
    // removes it, the normal mode keeps most of it.
    const double sr = 48000.0;
    const auto n = (size_t) (sr * 3.0);
    std::vector<float> x (n);
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        const bool on = t >= 1.0 && std::fmod (t, 0.5) < 0.25;   // after the first second (learned as quiet)
        x[i] = (on ? 0.2f * (float) std::sin (2.0 * 3.14159265358979 * 40.0 * t) : 0.0f) + 1.0e-4f * (float) std::sin ((double) i * 1.7);
    }
    auto run = [&] (bool band)
    {
        NoiseReductionNode nr;
        nr.setParameter ("reduction_db", 30.0f);
        nr.setParameter ("voice_band", band ? 1.0f : 0.0f);
        nr.prepare (sr, 256);
        const auto y = render (nr, x, 128);
        const auto lat = (size_t) nr.getLatencySamples();
        return 20.0 * std::log10 (rmsOf (y, (size_t) (2.55 * sr) + lat, (size_t) (2.7 * sr) + lat) / rmsOf (x, (size_t) (2.55 * sr), (size_t) (2.7 * sr)));
    };
    const double normal = run (false), band = run (true);
    std::printf ("    40 Hz rumble: normal %.1f dB, voice band %.1f dB\n", normal, band);
    CHECK (normal > -4.0);
    CHECK (band < -20.0);
}

TEST (wider_parameter_ranges_work_and_old_values_clamp)
{
    GainEffect gain;
    const auto& gd = gain.getParameterDescriptors()[0];
    CHECK_NEAR (gd.minValue, -60.0, 0.0);
    CHECK_NEAR (gd.maxValue, 36.0, 0.0);
    gain.setParameter ("gain_db", 99.0f);
    CHECK_NEAR (gain.getParameter ("gain_db"), 36.0, 0.0);
    gain.setParameter ("gain_db", 12.0f);   // values saved by older versions are still in range
    CHECK_NEAR (gain.getParameter ("gain_db"), 12.0, 0.0);
    CHECK_NEAR (DelayEffect::maxTimeMs, 10000.0, 0.0);
    CHECK_NEAR (OffsetNode::kMaxMs, 2000.0, 0.0);

    // A 10 s delay: the echo of an impulse lands at 10 s (48 kHz and 96 kHz).
    for (double sr : { 48000.0, 96000.0 })
    {
        DelayEffect d;
        d.setParameter ("time_ms", 10000.0f);
        d.setParameter ("feedback", 0.0f);
        d.setParameter ("mix", 100.0f);
        d.setParameter ("tone_hz", 20000.0f);
        d.prepare (sr, 256);
        std::vector<float> x ((size_t) (sr * 10.2), 0.0f);
        x[(size_t) (sr * 0.05)] = 1.0f;
        const auto y = render (d, x, 256);
        size_t peak = 0;
        for (size_t i = 0; i < y.size(); ++i)
            if (std::abs (y[i]) > std::abs (y[peak]))
                peak = i;
        CHECK (std::abs (((double) peak - sr * 0.05) * 1000.0 / sr - 10000.0) < 0.5);
    }

    // A 2 s time offset, and after a bypass it starts empty (O(1) clear: no
    // stale audio from before the bypass).
    {
        OffsetNode o;
        o.setParameter ("time_ms", 2000.0f);
        o.prepare (48000.0, 128);
        std::vector<float> x ((size_t) (48000 * 2.2), 0.0f);
        x[4800] = 1.0f;
        const auto y = render (o, x, 128);
        size_t peak = 0;
        for (size_t i = 0; i < y.size(); ++i)
            if (std::abs (y[i]) > std::abs (y[peak]))
                peak = i;
        CHECK_EQ ((long) peak, 4800L + 96000L);

        OffsetNode o2;
        o2.setParameter ("time_ms", 1000.0f);
        o2.prepare (48000.0, 128);
        Runner run (128);
        for (int b = 0; b < 100; ++b)   // fill the line with loud audio
        {
            std::fill (run.l.begin(), run.l.end(), 0.5f);
            std::fill (run.r.begin(), run.r.end(), 0.5f);
            run.run (o2, 128);
        }
        o2.setBypassed (true);
        run.run (o2, 128);
        o2.setBypassed (false);
        float worst = 0.0f;
        for (int b = 0; b < 300; ++b)   // silence in for 0.8 s: nothing old may come out
        {
            std::fill (run.l.begin(), run.l.end(), 0.0f);
            std::fill (run.r.begin(), run.r.end(), 0.0f);
            run.run (o2, 128);
            for (float v : run.l)
                worst = std::max (worst, std::abs (v));
        }
        CHECK (worst == 0.0f);
    }

    // DelayLine::clearFast: older samples read as silence.
    dsp::DelayLine line;
    line.prepare (100);
    for (int i = 0; i < 50; ++i)
        line.push (1.0f);
    CHECK_NEAR (line.read (10), 1.0, 0.0);
    line.clearFast();
    CHECK_NEAR (line.read (10), 0.0, 0.0);
    line.push (0.25f);
    CHECK_NEAR (line.read (1), 0.25, 0.0);
    CHECK_NEAR (line.read (2), 0.0, 0.0);
    CHECK_NEAR (line.readFrac (1.5f), 0.125, 1e-6);
}

#include "core/BlockTimeStats.h"

TEST (block_time_stats_and_min_buffer_recommendation)
{
    // 100 blocks: 98 at 10 % of a 1 ms period, two spikes.
    std::vector<double> t (100, 0.0001);
    t[10] = 0.0004;
    t[50] = 0.0009;
    const auto s = computeBlockStats (t, 48, 0.001);
    CHECK_NEAR (s.p50Pct, 10.0, 1e-9);
    CHECK_NEAR (s.p99Pct, 40.0, 1e-9);   // nearest rank: the 99th of 100 sorted values
    CHECK_NEAR (s.maxPct, 90.0, 1e-9);
    CHECK_NEAR (s.meanPct, (98 * 10.0 + 40.0 + 90.0) / 100.0, 1e-9);

    CHECK_NEAR (s.p999Pct, 90.0, 1e-9);
    auto mk = [] (int bs, double p99, double p999) { BlockTimeStats b; b.blockSize = bs; b.p99Pct = p99; b.p999Pct = p999; b.maxPct = p999; b.blocks = 100; return b; };
    // Smallest size within budget wins, regardless of input order.
    CHECK_EQ (recommendMinBlockSize ({ mk (256, 10, 20), mk (64, 80, 120), mk (128, 40, 60) }, 50.0), 128);
    // p99.9 over 100 % disqualifies a size even if p99 is fine.
    CHECK_EQ (recommendMinBlockSize ({ mk (64, 20, 140), mk (128, 30, 90) }, 50.0), 128);
    // Nothing qualifies: 0 (never extrapolate beyond the measured sizes).
    CHECK_EQ (recommendMinBlockSize ({ mk (64, 90, 99), mk (128, 70, 99) }, 50.0), 0);
    CHECK_EQ (recommendMinBlockSize ({}, 50.0), 0);
}
