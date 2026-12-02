// VoiceChanger 0.8.0 (D40, D41): control values, spatial / HRTF nodes, the
// creative nodes, the Soundboard input and the VoiceChanger switch.

#include "TestHarness.h"

#include "dsp/Hrtf.h"
#include "graph/GraphMain.h"
#include "graph/GraphRuntime.h"
#include "graph/NodeRegistry.h"
#include "graph/SharedBlock.h"
#include "nodes/BasicNodes.h"
#include "nodes/ControlNodes.h"
#include "nodes/CreativeNodes.h"
#include "nodes/SpatialNodes.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

using namespace vc;

namespace {

constexpr double kPi = 3.14159265358979323846;

/** Stereo buffers for one port. */
struct Port
{
    std::vector<float> l, r;
    float* ch[2] {};
    bool connected = true;
    explicit Port (int n, bool wired = true) : l ((size_t) n), r ((size_t) n), connected (wired) { ch[0] = l.data(); ch[1] = r.data(); }
    AudioView view (int n) { return { ch, 2, n, false, connected }; }
};

/** Drives one node block by block. Input port p reads `source (p, channel, sampleIndex)`. */
struct Rig
{
    std::unique_ptr<IAudioNode> node;
    int bs;
    std::vector<Port> ins, outs;
    EventBuffer evIn[4], evOut[4];
    const EventBuffer* evInPtr[4] = { &evIn[0], &evIn[1], &evIn[2], &evIn[3] };
    EventBuffer* evOutPtr[4] = { &evOut[0], &evOut[1], &evOut[2], &evOut[3] };
    EventIo io { evInPtr, 4, evOutPtr, 4 };

    Rig (const std::string& type, double sr = 48000.0, int blockSize = 64, std::vector<bool> wired = {})
        : node (builtinNodeRegistry().create (type, {})), bs (blockSize)
    {
        if (node == nullptr)
            return;
        node->prepare (sr, bs);
        for (int p = 0; p < node->getNumInputPorts(); ++p)
            ins.emplace_back (bs, p < (int) wired.size() ? (bool) wired[(size_t) p] : true);
        for (int p = 0; p < node->getNumOutputPorts(); ++p)
            outs.emplace_back (bs);
        node->setEventIo (&io);
    }

    void block()
    {
        std::vector<AudioView> in, out;
        for (auto& p : ins)
            in.push_back (p.view (bs));
        for (auto& p : outs)
            out.push_back (p.view (bs));
        for (auto& e : evOut)
            e.clear();
        node->process (in, out, bs);
        for (auto& e : evIn)
            e.clear();
    }
};

double energy (const std::vector<float>& v, size_t from = 0)
{
    double e = 0.0;
    for (size_t i = from; i < v.size(); ++i)
        e += (double) v[i] * v[i];
    return e;
}

/** Renders `seconds` of a mono signal `x(i)` through a 1-in node; collects both channels of output `port`. */
template <typename Signal>
void render (Rig& rig, Signal x, int blocks, std::vector<float>& L, std::vector<float>& R, int port = 0)
{
    int t = 0;
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < rig.bs; ++i, ++t)
        {
            float l = 0.0f, r = 0.0f;
            x (t, l, r);
            rig.ins[0].l[(size_t) i] = l;
            rig.ins[0].r[(size_t) i] = r;
        }
        rig.block();
        L.insert (L.end(), rig.outs[(size_t) port].l.begin(), rig.outs[(size_t) port].l.end());
        R.insert (R.end(), rig.outs[(size_t) port].r.begin(), rig.outs[(size_t) port].r.end());
    }
}

float noise (std::mt19937& rng)
{
    return std::uniform_real_distribution<float> (-0.5f, 0.5f) (rng);
}

} // namespace

TEST (control_math_and_map_range)
{
    CHECK_NEAR (MapRangeNode::map (240.0f, 80.0f, 400.0f, -90.0f, 90.0f, MapRangeNode::linear, true), 0.0f, 1e-4);
    CHECK_NEAR (MapRangeNode::map (1000.0f, 80.0f, 400.0f, -90.0f, 90.0f, MapRangeNode::linear, true), 90.0f, 1e-4);
    CHECK_NEAR (MapRangeNode::map (1000.0f, 80.0f, 400.0f, -90.0f, 90.0f, MapRangeNode::linear, false) > 90.0f ? 1.0f : 0.0f, 1.0f, 0.0);
    // Logarithmic: one octave of two = half way.
    CHECK_NEAR (MapRangeNode::map (200.0f, 100.0f, 400.0f, 0.0f, 1.0f, MapRangeNode::logarithmic, true), 0.5f, 1e-4);
    CHECK_NEAR (MapRangeNode::map (0.5f, 0.0f, 1.0f, 0.0f, 1.0f, MapRangeNode::smooth, true), 0.5f, 1e-4);
    CHECK_NEAR (MapRangeNode::map (0.0f, 0.0f, 1.0f, 2.0f, 4.0f, MapRangeNode::exponential, true), 2.0f, 1e-4);
    CHECK_NEAR (MapRangeNode::map (1.0f, 0.0f, 1.0f, 2.0f, 4.0f, MapRangeNode::exponential, true), 4.0f, 1e-4);
    CHECK (std::isfinite (MapRangeNode::map (5.0f, 3.0f, 3.0f, 0.0f, 1.0f, MapRangeNode::linear, true)));

    CHECK_NEAR (ControlMathNode::apply (ControlMathNode::add, 2.0f, 3.0f), 5.0f, 1e-6);
    CHECK_NEAR (ControlMathNode::apply (ControlMathNode::divide, 2.0f, 0.0f), 0.0f, 1e-6);   // never inf
    CHECK_NEAR (ControlMathNode::apply (ControlMathNode::wrapAngle, 270.0f, 0.0f), -90.0f, 1e-4);
    CHECK_NEAR (ControlMathNode::apply (ControlMathNode::wrapAngle, -190.0f, 0.0f), 170.0f, 1e-4);
    CHECK_NEAR (ControlMathNode::apply (ControlMathNode::average, 2.0f, 4.0f), 3.0f, 1e-6);

    float l = 0.0f, r = 0.0f;
    PanNode::gains (0.0f, PanNode::equalPower, l, r);
    CHECK_NEAR (l, r, 1e-6);
    CHECK_NEAR (l * l + r * r, 1.0f, 1e-5);   // equal loudness
    PanNode::gains (-1.0f, PanNode::equalPower, l, r);
    CHECK_NEAR (l, 1.0f, 1e-5);
    CHECK_NEAR (r, 0.0f, 1e-5);
    PanNode::gains (0.0f, PanNode::linear, l, r);
    CHECK_NEAR (l, 1.0f, 1e-6);
    CHECK_NEAR (r, 1.0f, 1e-6);
    PanNode::gains (5.0f, PanNode::linear, l, r);   // clamped
    CHECK_NEAR (l, 0.0f, 1e-6);
}

TEST (unwired_control_inputs_fall_back_and_reject_nan)
{
    float v = std::numeric_limits<float>::quiet_NaN();
    float* ch[2] = { &v, &v };
    AudioView wiredNan { ch, 2, 1, false, true };
    AudioView unwired { ch, 2, 1, false, false };
    CHECK_NEAR (control::at (wiredNan, 0, 7.0f), 7.0f, 0.0);
    CHECK_NEAR (control::at (unwired, 0, 3.0f), 3.0f, 0.0);
    v = 2.5f;
    CHECK_NEAR (control::at (wiredNan, 0, 7.0f), 2.5f, 0.0);
}

TEST (only_left_ear_and_pan_put_sound_on_one_side)
{
    Rig ch ("channels");
    CHECK (ch.node != nullptr);
    ch.node->setParameter ("mode", (float) ChannelRouterEffect::onlyLeftEar);
    std::vector<float> L, R;
    render (ch, [] (int t, float& l, float& r) { l = r = (float) std::sin (t * 0.03); }, 40, L, R);
    CHECK (energy (L, 1000) > 10.0);
    CHECK (energy (R, 1000) < 1e-6);

    Rig pan ("pan", 48000.0, 64, { true, false });   // position unwired: the knob
    CHECK (pan.node != nullptr);
    pan.node->setParameter ("pan", 100.0f);
    L.clear();
    R.clear();
    render (pan, [] (int t, float& l, float& r) { l = r = (float) std::sin (t * 0.03); }, 40, L, R);
    CHECK (energy (R, 1000) > 10.0);
    CHECK (energy (L, 1000) < 1e-3 * energy (R, 1000));
}

TEST (hrtf_set_is_left_right_symmetric_and_has_cues)
{
    const auto set = dsp::HrtfSet::forRate (48000.0);
    CHECK (set != nullptr);
    if (set == nullptr)
        return;
    const int taps = set->getNumTaps();
    CHECK (taps > 16);
    std::vector<float> l1 ((size_t) taps), r1 ((size_t) taps), l2 ((size_t) taps), r2 ((size_t) taps);
    dsp::HrtfSet::Pair a, b;
    a.left = l1.data();
    a.right = r1.data();
    b.left = l2.data();
    b.right = r2.data();
    set->lookup (60.0f, 0.0f, a);
    set->lookup (-60.0f, 0.0f, b);
    // Mirror image: right ear at +60 = left ear at -60.
    double diff = 0.0, ref = 0.0;
    for (int i = 0; i < taps; ++i)
    {
        diff += std::abs (r1[(size_t) i] - l2[(size_t) i]);
        ref += std::abs (r1[(size_t) i]);
    }
    CHECK (diff < 0.05 * ref);
    // A sound on the right is louder in the right ear and arrives there first.
    CHECK (energy (r1) > 2.0 * energy (l1));
    CHECK (a.delayRight <= a.delayLeft);
}

TEST (panner_3d_puts_the_sound_where_asked)
{
    for (float az : { 90.0f, -90.0f, 0.0f })
    {
        Rig p ("panner_3d", 48000.0, 64, { true, false, false, false });
        CHECK (p.node != nullptr);
        p.node->setParameter ("azimuth", az);
        p.node->setParameter ("glide", 0.0f);
        std::mt19937 rng (5);
        std::vector<float> L, R;
        render (p, [&rng] (int, float& l, float& r) { l = r = noise (rng); }, 150, L, R);
        CHECK (std::all_of (L.begin(), L.end(), [] (float s) { return std::isfinite (s); }));
        const double el = energy (L, 4800), er = energy (R, 4800);
        CHECK (el + er > 1.0);
        if (az > 0.0f)
            CHECK (er > 3.0 * el);
        else if (az < 0.0f)
            CHECK (el > 3.0 * er);
        else
            CHECK (std::abs (10.0 * std::log10 (el / er)) < 1.5);
    }
}

TEST (direction_detector_finds_a_binaural_source)
{
    // Render noise through the HRTF at a known direction, then detect it.
    for (float az : { -60.0f, 0.0f, 50.0f })
    {
        Rig pan ("panner_3d", 48000.0, 128, { true, false, false, false });
        pan.node->setParameter ("azimuth", az);
        pan.node->setParameter ("glide", 0.0f);
        std::mt19937 rng (9);
        std::vector<float> L, R;
        render (pan, [&rng] (int, float& l, float& r) { l = r = noise (rng); }, 400, L, R);

        Rig det ("direction_detect", 48000.0, 128);
        CHECK (det.node != nullptr);
        std::vector<float> oL, oR, azL, azR;
        int t = 0;
        float last = 0.0f;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < 128; ++i, ++t)
            {
                det.ins[0].l[(size_t) i] = L[(size_t) t];
                det.ins[0].r[(size_t) i] = R[(size_t) t];
            }
            det.block();
            last = det.outs[1].l[127];
            CHECK (det.outs[0].l[5] == L[(size_t) (t - 128 + 5)]);   // audio passes through
        }
        CHECK_NEAR (last, az, 15.0);
    }

    // A stereo mix panned hard left, level-balance method: clearly left.
    Rig det ("direction_detect", 48000.0, 128);
    det.node->setParameter ("method", (float) DirectionDetectorNode::levelBalance);
    std::mt19937 rng (3);
    float last = 0.0f;
    for (int b = 0; b < 300; ++b)
    {
        for (int i = 0; i < 128; ++i)
        {
            det.ins[0].l[(size_t) i] = noise (rng);
            det.ins[0].r[(size_t) i] = 0.05f * det.ins[0].l[(size_t) i];
        }
        det.block();
        last = det.outs[1].l[127];
    }
    CHECK (last < -45.0f);
}

TEST (direction_enhancer_at_100_percent_is_transparent)
{
    Rig e ("direction_enhance", 48000.0, 64);
    CHECK (e.node != nullptr);
    e.node->setParameter ("amount", 100.0f);
    e.node->setParameter ("width", 100.0f);
    std::mt19937 rng (1);
    std::vector<float> inL, inR, L, R;
    render (e, [&] (int, float& l, float& r)
            {
                l = noise (rng);
                r = 0.3f * l + 0.2f * noise (rng);
                inL.push_back (l);
                inR.push_back (r);
            }, 100, L, R);
    double err = 0.0;
    for (size_t i = 0; i < L.size(); ++i)
        err = std::max (err, (double) std::max (std::abs (L[i] - inL[i]), std::abs (R[i] - inR[i])));
    CHECK (err < 1e-4);

    // Amount 300 %: the louder (left) side gets relatively louder still.
    Rig e2 ("direction_enhance", 48000.0, 64);
    e2.node->setParameter ("amount", 300.0f);
    L.clear();
    R.clear();
    render (e2, [&] (int, float& l, float& r) { l = noise (rng); r = 0.5f * l; }, 200, L, R);
    CHECK (energy (L, 4800) / energy (R, 4800) > 4.0 * 1.2);
}

TEST (crossover_bands_add_back_up_to_the_input)
{
    Rig x ("crossover", 44100.0, 64);
    CHECK (x.node != nullptr);
    CHECK_EQ (x.node->getNumOutputPorts(), 3);
    std::mt19937 rng (2);
    std::vector<float> in;
    double err = 0.0, lowE = 0.0, highE = 0.0;
    int t = 0;
    for (int b = 0; b < 100; ++b)
    {
        for (int i = 0; i < 64; ++i, ++t)
        {
            const float s = noise (rng);
            x.ins[0].l[(size_t) i] = x.ins[0].r[(size_t) i] = s;
            in.push_back (s);
        }
        x.block();
        for (int i = 0; i < 64; ++i)
        {
            const float sum = x.outs[0].l[(size_t) i] + x.outs[1].l[(size_t) i] + x.outs[2].l[(size_t) i];
            err = std::max (err, (double) std::abs (sum - in[(size_t) (t - 64 + i)]));
            lowE += (double) x.outs[0].l[(size_t) i] * x.outs[0].l[(size_t) i];
            highE += (double) x.outs[2].l[(size_t) i] * x.outs[2].l[(size_t) i];
        }
    }
    CHECK (err < 1e-5);
    CHECK (highE > lowE);   // white noise: far more energy above 2 kHz than below 200 Hz
}

TEST (looper_records_then_plays_the_loop_back)
{
    Rig lp ("looper", 48000.0, 64);
    CHECK (lp.node != nullptr);
    lp.node->setParameter ("mode", (float) LooperNode::recordWhileOn);
    lp.node->setParameter ("pass", 0.0f);
    // Record 4800 samples (0.1 s) of a ramp-shaped tone.
    lp.evIn[1].push (0, 1.0f);
    int t = 0;
    std::vector<float> recorded;
    for (int b = 0; b < 75; ++b)
    {
        for (int i = 0; i < 64; ++i, ++t)
        {
            const float s = 0.5f * (float) std::sin (t * 0.01);
            lp.ins[0].l[(size_t) i] = lp.ins[0].r[(size_t) i] = s;
            recorded.push_back (s);
        }
        lp.block();
    }
    lp.evIn[1].push (0, 0.0f);   // stop recording: playback starts
    std::vector<float> played;
    for (int b = 0; b < 150; ++b)
    {
        for (int i = 0; i < 64; ++i)
            lp.ins[0].l[(size_t) i] = lp.ins[0].r[(size_t) i] = 0.0f;
        lp.block();
        played.insert (played.end(), lp.outs[0].l.begin(), lp.outs[0].l.end());
    }
    // It loops: the second pass matches the recording (away from the fades).
    double err = 0.0;
    for (size_t i = 1000; i < 3800; ++i)
        err = std::max (err, (double) std::abs (played[4800 + i] - recorded[i]));
    CHECK (err < 0.02);
    CHECK (energy (played, 4800) > 10.0);

    // Stop: silence.
    lp.evIn[2].push (0, 1.0f);
    for (int b = 0; b < 10; ++b)
        lp.block();
    CHECK (energy (lp.outs[0].l) < 1e-6);
}

TEST (reverse_plays_slices_backwards_with_the_stated_delay)
{
    Rig rv ("reverse", 48000.0, 64);
    CHECK (rv.node != nullptr);
    rv.node->setParameter ("slice", 100.0f);
    rv.node->setParameter ("mix", 100.0f);
    const int d = rv.node->getCreativeDelaySamples();
    CHECK (d > 4000 && d < 5600);
    std::vector<float> L, R;
    render (rv, [] (int t, float& l, float& r) { l = r = (float) (t % 4800) / 4800.0f; }, 600, L, R);   // rising ramps, one per slice
    // Backwards: mostly falling.
    int falling = 0, rising = 0;
    for (size_t i = 20000; i + 1 < L.size(); ++i)
    {
        if (L[i + 1] < L[i] - 1e-6f)
            ++falling;
        else if (L[i + 1] > L[i] + 1e-6f)
            ++rising;
    }
    CHECK (falling > 5 * rising);
}

TEST (new_nodes_survive_fuzz_and_stay_finite)
{
    const char* types[] = { "pan", "channels", "stereo_split", "stereo_join", "crossfeed", "panner_3d", "direction_detect",
                            "direction_enhance", "ducker", "auto_level", "crossover", "transient", "exciter", "expander",
                            "multiband", "octaver", "reverse", "granular", "looper", "doppler", "freeze", "ctl_value", "ctl_lfo",
                            "ctl_envelope", "ctl_pitch", "ctl_map", "ctl_math", "ctl_smooth", "ctl_from_trigger", "ctl_hold",
                            "ctl_random", "trig_value", "ctl_gain", "ctl_filter", "tone" };
    for (const char* type : types)
    {
        CHECK (builtinNodeRegistry().find (type) != nullptr);
        for (double sr : { 44100.0, 96000.0 })
        {
            Rig rig (type, sr, 256);
            if (rig.node == nullptr)
            {
                CHECK (false);
                continue;
            }
            std::mt19937 rng (17);
            std::uniform_real_distribution<float> u (0.0f, 1.0f);
            bool finite = true;
            for (int b = 0; b < 200; ++b)
            {
                for (auto& p : rig.ins)
                    for (int i = 0; i < 256; ++i)
                    {
                        p.l[(size_t) i] = (u (rng) - 0.5f) * (b % 40 == 7 ? 50.0f : 1.0f);
                        p.r[(size_t) i] = (u (rng) - 0.5f);
                    }
                if (b == 30 && ! rig.ins.empty())
                    rig.ins[0].l[3] = std::numeric_limits<float>::quiet_NaN();
                if (b == 31 && ! rig.ins.empty())
                    rig.ins[0].r[9] = std::numeric_limits<float>::infinity();
                for (auto& e : rig.evIn)
                    if (u (rng) < 0.2f)
                        e.push ((int) (u (rng) * 255.0f), u (rng) < 0.5f ? 1.0f : 0.0f);
                if (b % 50 == 25)
                    for (const auto& d : rig.node->getParameterDescriptors())
                        rig.node->setParameter (d.id, d.minValue + (d.maxValue - d.minValue) * u (rng));
                rig.block();
                if (b > 60)
                    for (auto& o : rig.outs)
                        for (int i = 0; i < 256; ++i)
                            finite = finite && std::isfinite (o.l[(size_t) i]) && std::isfinite (o.r[(size_t) i]);
            }
            if (! finite)
                std::printf ("    not finite: %s @ %g\n", type, sr);
            CHECK (finite);
            (void) rig.node->getReadout();
        }
    }
}

TEST (soundboard_input_is_ensured_once_and_old_soundboard_nodes_migrate)
{
    // An older main graph: a Soundboard node wired into out_1, and a voice
    // definition with its own Soundboard node.
    NodeGraph main = maingraph::buildDefault ({});
    // buildDefault already has the input...
    CHECK_EQ (maingraph::nodesOf (main, kSoundboardSourceId).size(), (size_t) 1);
    CHECK (maingraph::reachesAnOutput (main, kSoundboardSourceId));
    CHECK (! maingraph::ensureSoundboardInput (main));   // nothing to change

    // Remove it, add an old-style node: it is replaced, its wires kept.
    for (const auto& id : maingraph::nodesOf (main, kSoundboardSourceId))
        main.removeNode (id);
    main.addNode ("sb_old", "soundboard_source");
    const auto outs = maingraph::nodesOf (main, "out_1");
    CHECK (! outs.empty());
    if (outs.empty())
        return;
    CHECK (main.connect ("sb_old", 0, outs.front(), 0));
    CHECK (maingraph::ensureSoundboardInput (main));
    CHECK (main.findNode ("sb_old") == nullptr);
    CHECK_EQ (maingraph::nodesOf (main, kSoundboardSourceId).size(), (size_t) 1);
    CHECK (maingraph::reachesAnOutput (main, kSoundboardSourceId));
    CHECK (! maingraph::ensureSoundboardInput (main));   // idempotent

    // Two Soundboard inputs: merged into one.
    auto& extra = main.addNode ("soundboard_2", "input");
    extra.props["channel"] = kSoundboardSourceId;
    CHECK (maingraph::ensureSoundboardInput (main));
    CHECK_EQ (maingraph::nodesOf (main, kSoundboardSourceId).size(), (size_t) 1);
}

TEST (soundboard_input_node_plays_the_shared_soundboard_mix)
{
    NodeGraph g;
    auto& sb = g.addNode ("soundboard", "input");
    sb.props["channel"] = kSoundboardSourceId;
    g.addNode ("out", "output");
    CHECK (g.connect ("soundboard", 0, "out", 0));

    SoundboardMix mix;
    GraphRuntime rt (builtinNodeRegistry(), NodeContext { nullptr, nullptr, &mix });
    constexpr int n = 64;
    rt.prepare (48000.0, n);
    CHECK (rt.setGraph (g).empty());
    std::vector<float> sl (n, 0.25f), sr (n, -0.125f), inL (n, 0.7f), inR (n, 0.7f), outL (n), outR (n);
    const float* in[] = { inL.data(), inR.data() };
    float* out[] = { outL.data(), outR.data() };
    mix.left = sl.data();
    mix.right = sr.data();
    mix.numSamples = n;
    mix.silent = false;
    mix.valid = true;
    rt.process (in, 2, out, 2, n);
    CHECK_NEAR (outL[10], 0.25f, 1e-6);   // the soundboard, not the microphone
    CHECK_NEAR (outR[10], -0.125f, 1e-6);

    // No mix this block (and no engine): silence.
    mix.valid = false;
    rt.process (in, 2, out, 2, n);
    CHECK_NEAR (outL[10], 0.0f, 1e-7);
}
