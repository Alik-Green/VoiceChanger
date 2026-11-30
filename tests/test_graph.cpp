// Graph core tests: compile/execute, in-place, bypass skipping, branching,
// critical-path latency, JSON round-trip, cycles, plan swap and RT safety.

#include "AllocationGuard.h"
#include "TestHarness.h"

#include "graph/GraphRuntime.h"
#include "graph/VoiceChain.h"
#include "nodes/BasicNodes.h"
#include "nodes/ParametricEqNode.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <thread>

using namespace vc;

namespace {

// A voice with two (flat) Equalizer effects - the shape of the old fixed
// Mic -> InEQ -> Mixer -> OutEQ chain's EQ count, now as ordinary effects.
const char* const kEq1 = "eq_1";
const char* const kEq2 = "eq_2";
NodeGraph twoEqVoice()
{
    return voice::buildGraph ({ { kEq1, "eq", {} }, { kEq2, "eq", {} } });
}

/** Test node: output = input * gain. Reports (but does not apply) a latency. */
class GainTestNode final : public IAudioNode
{
public:
    explicit GainTestNode (float g = 1.0f, int lat = 0) : gain (g), latency (lat) {}
    const char* getTypeId() const noexcept override { return "test_gain"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    bool isBypassable() const noexcept override { return true; }
    void prepare (double, int) override {}
    int getLatencySamples() const noexcept override { return latency; }
    void process (const std::vector<AudioView>& in, std::vector<AudioView>& out, int n) noexcept override
    {
        ++calls;
        out[0].copyFrom (in[0], n);
        for (int c = 0; c < out[0].numChannels; ++c)
            for (int i = 0; i < n; ++i)
                out[0].channels[c][i] *= gain;
    }
    float gain;
    int latency;
    int calls = 0;
};

NodeRegistry makeTestRegistry()
{
    NodeRegistry r;
    registerBuiltinNodes (r);
    r.add ({ "test_gain", "Gain (test)", "Internal", "", false, true,
             [] (const NodeContext&) -> std::unique_ptr<IAudioNode> { return std::make_unique<GainTestNode>(); } });
    return r;
}

struct Signal
{
    std::vector<float> l, r, ol, orr;
    const float* in[2];
    float* out[2];

    explicit Signal (int n, unsigned seed = 1, float amp = 0.5f) : l ((size_t) n), r ((size_t) n), ol ((size_t) n), orr ((size_t) n)
    {
        std::mt19937 rng (seed);
        std::uniform_real_distribution<float> d (-amp, amp);
        for (int i = 0; i < n; ++i)
        {
            l[(size_t) i] = d (rng);
            r[(size_t) i] = d (rng);
        }
        in[0] = l.data();
        in[1] = r.data();
        out[0] = ol.data();
        out[1] = orr.data();
    }

    bool bitExact() const { return l == ol && r == orr; }
};

double sineGainDb (GraphRuntime& rt, double freq, double sr = 48000.0)
{
    const int n = 512;
    std::vector<float> l (n), r (n), ol (n), orr (n);
    const float* in[] = { l.data(), r.data() };
    float* out[] = { ol.data(), orr.data() };
    double inE = 0, outE = 0;
    long t = 0;
    for (int block = 0; block < 60; ++block)
    {
        for (int i = 0; i < n; ++i, ++t)
            l[(size_t) i] = r[(size_t) i] = (float) (0.1 * std::sin (2.0 * 3.14159265358979 * freq * (double) t / sr));
        rt.process (in, 2, out, 2, n);
        if (block >= 30)
            for (int i = 0; i < n; ++i)
            {
                inE += (double) l[(size_t) i] * l[(size_t) i];
                outE += (double) ol[(size_t) i] * ol[(size_t) i];
            }
    }
    return 10.0 * std::log10 (outE / inE);
}

} // namespace

TEST (graph_stage_one_passthrough_is_bit_exact)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    // The default voice (no effects) and flat effects are both bit-exact.
    CHECK (rt.setGraph (buildStageOneGraph()).empty());
    CHECK (rt.getPlan()->aliasesDeviceOutput());
    CHECK (rt.setGraph (twoEqVoice()).empty());
    CHECK_EQ (rt.getLatencySamples(), 0);
    CHECK (rt.getPlan()->aliasesDeviceOutput());

    for (int block = 0; block < 20; ++block)
    {
        Signal s (256, (unsigned) block + 1);
        rt.process (s.in, 2, s.out, 2, 256);
        CHECK (s.bitExact());
    }

    // Variable block sizes below the prepared maximum.
    for (int n : { 1, 31, 32, 64, 255 })
    {
        Signal s (n, 77);
        rt.process (s.in, 2, s.out, 2, n);
        CHECK (s.bitExact());
    }
}

TEST (graph_linear_chain_runs_in_place_in_one_buffer)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    const auto* plan = rt.getPlan();
    // mic buffer + the soundboard's own buffer (mixer input 1).
    CHECK (plan->getNumBuffers() <= 2);
    for (int i = 1; i < plan->getNumSteps(); ++i)
        if (plan->getExecutionOrder()[(size_t) i] != chain::out
            && plan->getExecutionOrder()[(size_t) i] != chain::soundboard)   // a source: no input to reuse
            CHECK (plan->isStepInPlace (i));
}

TEST (graph_mono_input_is_duplicated_and_mono_output_downmixed)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    std::vector<float> mono (64, 0.25f), ol (64), orr (64), monoOut (64);
    const float* in[] = { mono.data() };
    float* out[] = { ol.data(), orr.data() };
    rt.process (in, 1, out, 2, 64);
    CHECK (ol == mono && orr == mono);
    float* out1[] = { monoOut.data() };
    rt.process (in, 1, out1, 1, 64);
    CHECK (monoOut == mono);
}

TEST (graph_bypassed_node_is_skipped_and_reports_no_latency)
{
    auto reg = makeTestRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 128);
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("fx", "test_gain");
    g.addNode ("out", "output");
    g.connect ("in", 0, "fx", 0);
    g.connect ("fx", 0, "out", 0);
    CHECK (rt.setGraph (g).empty());

    auto fx = rt.getNodeAs<GainTestNode> ("fx");
    fx->gain = 0.5f;
    fx->latency = 100;
    CHECK_EQ (rt.getLatencySamples(), 100);

    Signal s (128);
    rt.process (s.in, 2, s.out, 2, 128);
    CHECK_EQ (fx->calls, 1);
    CHECK_NEAR (s.ol[10], s.l[10] * 0.5f, 1e-7);

    fx->setBypassed (true);
    CHECK_EQ (rt.getLatencySamples(), 0);
    Signal s2 (128, 9);
    rt.process (s2.in, 2, s2.out, 2, 128);
    CHECK_EQ (fx->calls, 1); // not called
    CHECK (s2.bitExact());
}

TEST (graph_branching_sums_paths_and_uses_critical_path_latency)
{
    auto reg = makeTestRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 64);
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("a", "test_gain");
    g.addNode ("b", "test_gain");
    g.addNode ("sum", "add");
    g.addNode ("out", "output");
    CHECK (g.connect ("in", 0, "a", 0));
    CHECK (g.connect ("in", 0, "b", 0));
    CHECK (g.connect ("a", 0, "sum", 0));
    CHECK (g.connect ("b", 0, "sum", 1));
    CHECK (g.connect ("sum", 0, "out", 0));
    CHECK (rt.setGraph (g).empty());

    auto a = rt.getNodeAs<GainTestNode> ("a");
    auto b = rt.getNodeAs<GainTestNode> ("b");
    a->gain = 0.5f;
    b->gain = 0.25f;
    a->latency = 10;
    b->latency = 30;

    // Phase 5: the faster path (a, 10 smp) is delayed by 20 samples so both
    // paths arrive together (the test nodes only report latency).
    Signal s (64, 3);
    rt.process (s.in, 2, s.out, 2, 64);
    for (int i = 0; i < 64; ++i)
    {
        const float delayedA = i >= 20 ? s.l[(size_t) (i - 20)] * 0.5f : 0.0f;
        CHECK_NEAR (s.ol[(size_t) i], delayedA + s.l[(size_t) i] * 0.25f, 1e-6);
    }
    const auto applied = rt.getPlan()->getAppliedAlignment();
    CHECK_EQ (applied.size(), (size_t) 2);
    for (const auto& e : applied)
        CHECK_EQ (e.samples, e.connection.from.node == "a" ? 20 : 0);

    CHECK_EQ (rt.getLatencySamples(), 30); // max, not sum
    const auto report = rt.getPlan()->computeCompensationReport();
    CHECK_EQ (report.size(), (size_t) 1);
    if (report.size() == 1)
    {
        CHECK (report[0].nodeId == "sum");
        CHECK_EQ (report[0].mismatchSamples, 20);
    }

    // Fan-in: two connections into one port are summed.
    NodeGraph g2;
    g2.addNode ("in", "input");
    g2.addNode ("a", "test_gain");
    g2.addNode ("out", "output");
    g2.connect ("in", 0, "a", 0);
    g2.connect ("in", 0, "out", 0);
    g2.connect ("a", 0, "out", 0);
    CHECK (rt.setGraph (g2).empty());
    rt.getNodeAs<GainTestNode> ("a")->gain = 1.0f;
    rt.getNodeAs<GainTestNode> ("a")->latency = 0;
    {
        Signal settle (64, 9);   // old plan fades out, new plan fades in (3 ms)
        for (int k = 0; k < 6; ++k)
            rt.process (settle.in, 2, settle.out, 2, 64);
    }
    Signal s2 (64, 4);
    rt.process (s2.in, 2, s2.out, 2, 64);
    rt.collectGarbage();
    for (int i = 0; i < 64; ++i)
        CHECK_NEAR (s2.ol[(size_t) i], s2.l[(size_t) i] * 2.0f, 1e-6);
}

TEST (graph_json_round_trip)
{
    NodeGraph g = twoEqVoice();
    g.findNode (kEq1)->params["p1_gain"] = 4.5f;
    g.findNode (kEq1)->params["p1_on"] = 1.0f;
    g.findNode (kEq2)->bypassed = true;
    g.findNode (chain::limiter)->x = 12.5f;

    const auto json = g.toJson();
    std::string error;
    auto back = NodeGraph::fromJson (json, &error);
    CHECK (back.has_value());
    if (back)
        CHECK (*back == g);
    CHECK (json.contains ("\"schemaVersion\": 2") || json.contains ("\"schemaVersion\":2"));
    CHECK (json.contains ("mixer:out0"));

    // Live values are captured by snapshotGraph().
    GraphRuntime rt;
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (g).empty());
    rt.getNode (chain::mixer)->setParameter ("mic_db", -6.0f);
    const auto snap = rt.snapshotGraph();
    CHECK_NEAR (snap.findNode (chain::mixer)->params.at ("mic_db"), -6.0, 1e-6);
    CHECK_NEAR (snap.findNode (kEq1)->params.at ("p1_gain"), 4.5, 1e-6);
    CHECK (snap.findNode (kEq2)->bypassed);

    // Port strings.
    CHECK (NodeGraph::parsePort ("n1:out0", true) == (PortRef { "n1", 0 }));
    CHECK (NodeGraph::parsePort ("a:b:in12", false) == (PortRef { "a:b", 12 }));
    CHECK (! NodeGraph::parsePort ("n1:in0", true));
    CHECK (! NodeGraph::parsePort ("n1out0", true));
    CHECK (! NodeGraph::parsePort ("n1:out", true));
    CHECK (! NodeGraph::parsePort (":out0", true));

    // Rejections.
    CHECK (! NodeGraph::fromJson ("not json"));
    CHECK (! NodeGraph::fromJson ("{\"schemaVersion\": 999, \"nodes\": []}"));
    CHECK (! NodeGraph::fromJson ("{\"nodes\": [], \"connections\": [{\"from\": \"x\", \"to\": \"y:in0\"}]}"));
}

TEST (graph_cycles_and_invalid_graphs_are_rejected)
{
    auto reg = makeTestRegistry();
    NodeGraph g;
    g.addNode ("a", "test_gain");
    g.addNode ("b", "test_gain");
    g.addNode ("c", "test_gain");
    CHECK (g.connect ("a", 0, "b", 0));
    CHECK (g.connect ("b", 0, "c", 0));
    CHECK (! g.connect ("c", 0, "a", 0)); // would close a cycle
    CHECK (! g.connect ("a", 0, "a", 0)); // self loop
    CHECK (! g.connect ("a", 0, "b", 0)); // duplicate
    CHECK (! g.hasCycle());
    CHECK (g.validate (reg).empty());

    // A cycle injected directly is caught by validate, fromJson and compile.
    auto cyclic = g;
    cyclic.connections.push_back ({ { "c", 0 }, { "a", 0 } });
    CHECK (cyclic.hasCycle());
    CHECK (! cyclic.validate (reg).empty());
    CHECK (! NodeGraph::fromJson (cyclic.toJson()));
    GraphRuntime rt (reg);
    CHECK (! rt.setGraph (cyclic).empty());

    NodeGraph bad;
    bad.addNode ("x", "does_not_exist");
    CHECK (! bad.validate (reg).empty());

    NodeGraph badPort;
    badPort.addNode ("a", "test_gain");
    badPort.addNode ("b", "test_gain");
    badPort.connections.push_back ({ { "a", 1 }, { "b", 0 } });
    CHECK (! badPort.validate (reg).empty());

    NodeGraph dup;
    dup.addNode ("a", "test_gain");
    dup.addNode ("a", "test_gain");
    CHECK (! dup.validate (reg).empty());

    NodeGraph neural;
    neural.addNode ("n", "neural_voice");
    CHECK (! neural.validate (reg).empty()); // listed but unavailable
    CHECK (reg.find ("neural_voice") != nullptr && ! reg.find ("neural_voice")->available);

    // removeNode drops its connections.
    CHECK (g.removeNode ("b"));
    CHECK (g.connections.empty());
}

TEST (graph_plan_swap_and_processing_do_not_allocate)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    auto g = twoEqVoice();
    g.findNode (kEq1)->params = { { "p1_on", 1 }, { "p1_gain", 6 }, { "hpf_on", 1 } };
    CHECK (rt.setGraph (g).empty());
    Signal s (256);

    vctest::resetAudioThreadAllocationStats();
    for (int block = 0; block < 100; ++block)
    {
        if (block % 10 == 5)
        {
            // Message thread: change the graph (new plan) and the parameters.
            auto g2 = g;
            g2.findNode (kEq2)->params["p3_on"] = (block / 10) % 2 == 0 ? 1.0f : 0.0f;
            g2.findNode (kEq2)->params["p3_gain"] = -3.0f;
            CHECK (rt.setGraph (g2).empty());
            rt.getNode (chain::mixer)->setParameter ("mic_db", (float) -block * 0.1f);
        }
        {
            vctest::ScopedAudioThread audio;
            rt.process (s.in, 2, s.out, 2, 256);
        }
        rt.collectGarbage(); // old plans are freed here, never inside process()
    }
    const auto stats = vctest::getAudioThreadAllocationStats();
    CHECK_EQ (stats.allocations, (std::size_t) 0);
    CHECK_EQ (stats.deallocations, (std::size_t) 0);
}

TEST (eq_all_bands_off_is_bit_exact_and_returns_to_bit_exact)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    auto eq = rt.getNodeAs<ParametricEqNode> (kEq1);
    CHECK (eq->canSkip());

    // Enabled band with 0 dB gain is still a no-op.
    eq->setParameter ("p2_on", 1.0f);
    CHECK (eq->canSkip());

    eq->setParameter ("p2_gain", 6.0f);
    CHECK (! eq->canSkip());
    Signal s (256);
    rt.process (s.in, 2, s.out, 2, 256);
    CHECK (! s.bitExact());

    eq->setParameter ("p2_on", 0.0f);
    for (int i = 0; i < 40; ++i) // let the glide back to identity finish
        rt.process (s.in, 2, s.out, 2, 256);
    CHECK (eq->canSkip());
    Signal s2 (256, 5);
    rt.process (s2.in, 2, s2.out, 2, 256);
    CHECK (s2.bitExact());

    // Bypass also glides out and then skips.
    eq->setParameter ("p2_on", 1.0f);
    rt.process (s.in, 2, s.out, 2, 256);
    eq->setBypassed (true);
    for (int i = 0; i < 40; ++i)
        rt.process (s.in, 2, s.out, 2, 256);
    CHECK (eq->canSkip());
    CHECK_EQ (rt.getLatencySamples(), 0);
}

TEST (eq_bands_shape_the_response)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 512);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    auto eq = rt.getNodeAs<ParametricEqNode> (kEq1);
    eq->setParameter ("p2_on", 1);
    eq->setParameter ("p2_freq", 1000);
    eq->setParameter ("p2_gain", 6);
    eq->setParameter ("p2_q", 1);
    CHECK_NEAR (sineGainDb (rt, 1000.0), 6.0, 0.2);
    CHECK_NEAR (eq->responseDb (1000.0), 6.0, 0.01);
    CHECK_NEAR (sineGainDb (rt, 100.0), 0.0, 0.5);

    eq->setParameter ("p2_on", 0);
    eq->setParameter ("hpf_on", 1);
    eq->setParameter ("hpf_freq", 200);
    CHECK (sineGainDb (rt, 50.0) < -18.0);   // 12 dB/oct: ~-24 dB two octaves down
    CHECK_NEAR (sineGainDb (rt, 4000.0), 0.0, 0.2);

    eq->setParameter ("hpf_on", 0);
    eq->setParameter ("hs_on", 1);
    eq->setParameter ("hs_freq", 3000);
    eq->setParameter ("hs_gain", -9);
    CHECK_NEAR (sineGainDb (rt, 15000.0), -9.0, 0.6);
    eq->setParameter ("hs_on", 0);
    eq->setParameter ("ls_on", 1);
    eq->setParameter ("ls_freq", 200);
    eq->setParameter ("ls_gain", 6);
    CHECK_NEAR (sineGainDb (rt, 40.0), 6.0, 0.6);
}

TEST (eq_parameter_changes_are_smooth)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    auto eq = rt.getNodeAs<ParametricEqNode> (kEq1);
    eq->setParameter ("p1_on", 1);
    eq->setParameter ("p1_freq", 200);

    // Constant 200 Hz sine; jump the gain by 18 dB and check no sample-to-sample jump is huge.
    std::vector<float> l (64), r (64), ol (64), orr (64);
    const float* in[] = { l.data(), r.data() };
    float* out[] = { ol.data(), orr.data() };
    float prev = 0.0f, maxStep = 0.0f;
    long t = 0;
    for (int block = 0; block < 200; ++block)
    {
        if (block == 100)
            eq->setParameter ("p1_gain", 18.0f);
        for (int i = 0; i < 64; ++i, ++t)
            l[(size_t) i] = r[(size_t) i] = (float) (0.05 * std::sin (2.0 * 3.14159265358979 * 200.0 * (double) t / 48000.0));
        rt.process (in, 2, out, 2, 64);
        for (int i = 0; i < 64; ++i)
        {
            if (block > 2)
                maxStep = std::max (maxStep, std::abs (ol[(size_t) i] - prev));
            prev = ol[(size_t) i];
        }
    }
    // A 200 Hz sine at amplitude 0.05 * 7.9 (18 dB) moves at most ~0.0105 per sample.
    CHECK (maxStep < 0.02f);
}

TEST (limiter_never_exceeds_ceiling)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    rt.getNode (chain::mixer)->setParameter ("master_db", 12.0f);
    float peak = 0.0f;
    for (int block = 0; block < 50; ++block)
    {
        Signal s (256, (unsigned) block, 0.9f);
        rt.process (s.in, 2, s.out, 2, 256);
        for (int i = 0; i < 256; ++i)
            peak = std::max ({ peak, std::abs (s.ol[(size_t) i]), std::abs (s.orr[(size_t) i]) });
    }
    CHECK (peak <= dsp::dbToGain (-1.0f) + 1e-6f);
    CHECK (peak > 0.8f);
    CHECK (rt.getNodeAs<LimiterNode> (chain::limiter)->getGainReductionDb() < -1.0f);
}

TEST (mixer_mute_ramps_without_clicks)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    std::vector<float> l (64, 0.5f), r (64, 0.5f), ol (64), orr (64);
    const float* in[] = { l.data(), r.data() };
    float* out[] = { ol.data(), orr.data() };
    rt.process (in, 2, out, 2, 64);
    rt.getNode (chain::mixer)->setParameter ("mic_mute", 1.0f);
    float prev = ol[63], maxStep = 0.0f;
    for (int block = 0; block < 20; ++block)
    {
        rt.process (in, 2, out, 2, 64);
        for (float v : ol)
        {
            maxStep = std::max (maxStep, std::abs (v - prev));
            prev = v;
        }
    }
    CHECK (maxStep < 0.01f);
    CHECK_EQ (ol[63], 0.0f);
}

TEST (graph_oversized_callback_is_chunked)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (twoEqVoice()).empty());
    Signal s (1000, 11);
    rt.process (s.in, 2, s.out, 2, 1000);
    CHECK (s.bitExact());
}

TEST (graph_concurrent_plan_swaps_are_safe)
{
    // Audio thread processes continuously while the message thread swaps
    // plans and frees retired ones. Run under TSan in CI.
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (twoEqVoice()).empty());

    std::atomic<bool> stop { false };
    std::atomic<int> blocks { 0 };
    std::atomic<bool> finite { true };
    std::thread audio ([&]
    {
        Signal s (128, 21);
        while (! stop.load())
        {
            rt.process (s.in, 2, s.out, 2, 128);
            for (float v : s.ol)
                if (! std::isfinite (v))
                    finite = false;
            blocks.fetch_add (1);
        }
    });

    for (int i = 0; i < 200; ++i)
    {
        auto g = rt.snapshotGraph();
        g.findNode (kEq2)->params["p1_on"] = (float) (i % 2);
        g.findNode (kEq2)->params["p1_gain"] = 3.0f;
        CHECK (rt.setGraph (g).empty());
        rt.getNode (chain::mixer)->setParameter ("mic_db", (float) (i % 12) - 6.0f);
        rt.collectGarbage();
        std::this_thread::yield();
    }
    // Let the audio thread pick up the last plan.
    const int target = blocks.load() + 5;
    while (blocks.load() < target)
        std::this_thread::yield();
    stop = true;
    audio.join();
    rt.collectGarbage();
    CHECK (finite.load());
    CHECK (blocks.load() > 0);
}

TEST (global_bypass_suspends_effects_without_touching_their_own_state)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    CHECK (rt.setGraph (voice::buildGraph ({ { kEq1, "eq", { { "p2_on", 1 }, { "p2_gain", 9 }, { "p2_freq", 1000 } } } })).empty());
    auto eq = rt.getNode (kEq1);

    // Global bypass: suspended -> after the glide the EQ is skipped (bit-exact).
    eq->setSuspended (true);
    for (int block = 0; block < 200; ++block)
    {
        Signal s (256, (unsigned) block + 3);
        rt.process (s.in, 2, s.out, 2, 256);
    }
    Signal off (256, 999);
    rt.process (off.in, 2, off.out, 2, 256);
    CHECK (off.bitExact());
    CHECK (! eq->isBypassed());                         // its own switch is untouched
    CHECK (rt.snapshotGraph().findNode (kEq1)->bypassed == false);   // not persisted as "off"
    CHECK_EQ (rt.getLatencySamples(), 0);

    // Released: the effect is audible again with its settings.
    eq->setSuspended (false);
    CHECK (sineGainDb (rt, 1000.0) > 8.0);
}
