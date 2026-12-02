// Phase 5 graph engine tests: latency alignment of parallel paths, click-free
// plan swaps, the NaN fail-safe, GraphRules, templates, graph-voice loading
// (fail-safe for graph.json), utility nodes, the overload policy.

#include "AllocationGuard.h"
#include "TestHarness.h"

#include "core/OverloadPolicy.h"
#include "graph/GraphDocument.h"
#include "graph/GraphPersistence.h"
#include "graph/GraphRules.h"
#include "graph/GraphRuntime.h"
#include "graph/GraphTemplates.h"
#include "graph/VoiceChain.h"
#include "nodes/BasicNodes.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <set>

using namespace vc;

namespace {

/** Test node: output = input * gain, delayed by `latency` samples (a real,
    applied delay, unlike test_graph's GainTestNode). Optionally emits NaN. */
class DelayTestNode final : public IAudioNode
{
public:
    const char* getTypeId() const noexcept override { return "test_delay"; }
    int getNumInputPorts() const noexcept override { return 1; }
    int getNumOutputPorts() const noexcept override { return 1; }
    bool isBypassable() const noexcept override { return true; }
    bool canSkip() const noexcept override { return isBypassActive(); }
    void prepare (double, int) override { std::fill (&hist[0][0], &hist[0][0] + 2 * 1024, 0.0f); }
    int getLatencySamples() const noexcept override { return latency; }
    void process (const std::vector<AudioView>& in, std::vector<AudioView>& out, int n) noexcept override
    {
        out[0].copyFrom (in[0], n);
        for (int c = 0; c < out[0].numChannels; ++c)
            for (int i = 0; i < n; ++i)
            {
                float* h = hist[c];
                const float x = out[0].channels[c][i];
                out[0].channels[c][i] = (latency > 0 ? h[(pos[c] - latency) & 1023] : x) * gain;
                h[pos[c] & 1023] = x;
                ++pos[c];
                if (emitNaN)
                    out[0].channels[c][i] = std::numeric_limits<float>::quiet_NaN();
            }
        out[0].silent = false;
    }
    float gain = 1.0f;
    int latency = 0;
    bool emitNaN = false;

private:
    float hist[2][1024] {};
    int pos[2] {};
};

NodeRegistry makeRegistry()
{
    NodeRegistry r;
    registerBuiltinNodes (r);
    r.add ({ "test_delay", "Delay (test)", "Internal", "", false, true,
             [] (const NodeContext&) -> std::unique_ptr<IAudioNode> { return std::make_unique<DelayTestNode>(); } });
    return r;
}

/** Impulse at sample `at` on both channels, `n` samples long. */
struct Buffers
{
    std::vector<float> l, r, ol, orr;
    const float* in[2];
    float* out[2];
    explicit Buffers (int n) : l ((size_t) n), r ((size_t) n), ol ((size_t) n), orr ((size_t) n)
    {
        in[0] = l.data();
        in[1] = r.data();
        out[0] = ol.data();
        out[1] = orr.data();
    }
};

/** in -> (dry) ---------------\
       -> wet (latency L) ---- add -> out           */
NodeGraph dryWetGraph()
{
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("wet", "test_delay");
    g.addNode ("sum", "add");
    g.addNode ("out", "output");
    g.connect ("in", 0, "sum", 0);
    g.connect ("in", 0, "wet", 0);
    g.connect ("wet", 0, "sum", 1);
    g.connect ("sum", 0, "out", 0);
    return g;
}

/** Runs `blocks` x 64 samples of an impulse train (one impulse per block at
    sample 8) and returns the left output. */
std::vector<float> runImpulses (GraphRuntime& rt, int blocks, int n = 64)
{
    std::vector<float> all;
    Buffers b (n);
    for (int k = 0; k < blocks; ++k)
    {
        std::fill (b.l.begin(), b.l.end(), 0.0f);
        std::fill (b.r.begin(), b.r.end(), 0.0f);
        b.l[8] = b.r[8] = 1.0f;
        rt.process (b.in, 2, b.out, 2, n);
        rt.collectGarbage();
        all.insert (all.end(), b.ol.begin(), b.ol.end());
    }
    return all;
}

} // namespace

//==============================================================================
TEST (graph_parallel_paths_are_latency_aligned)
{
    auto reg = makeRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (dryWetGraph()).empty());
    auto wet = rt.getNodeAs<DelayTestNode> ("wet");
    wet->latency = 30;
    wet->gain = 0.5f;

    // The dry impulse is delayed 30 samples to meet the wet one: per block a
    // single combined impulse of 1.5 at 8 + 30 (the plan was fresh: no fade).
    const auto out = runImpulses (rt, 4);
    for (int k = 1; k < 4; ++k)   // block 0 has no wet history yet
        for (int i = 0; i < 64; ++i)
        {
            const int abs = k * 64 + i;
            const float want = i == 38 ? 1.5f : 0.0f;
            CHECK_NEAR (out[(size_t) abs], want, 1e-6);
        }
    CHECK_EQ (rt.getLatencySamples(), 30);
    CHECK_EQ (rt.getPlan()->getNumAlignedConnections(), 2);
    for (const auto& e : rt.getPlan()->getAppliedAlignment())
        CHECK_EQ (e.samples, e.connection.from.node == "in" ? 30 : 0);
}

TEST (graph_alignment_follows_latency_changes_and_bypass)
{
    auto reg = makeRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (dryWetGraph()).empty());
    auto wet = rt.getNodeAs<DelayTestNode> ("wet");
    wet->latency = 30;
    runImpulses (rt, 3);

    // Bypassing the wet node: no latency, the dry delay goes to 0 (crossfaded).
    wet->setBypassed (true);
    runImpulses (rt, 6);   // > 128-sample fade
    CHECK_EQ (rt.getLatencySamples(), 0);
    for (const auto& e : rt.getPlan()->getAppliedAlignment())
        CHECK_EQ (e.samples, 0);
    const auto out = runImpulses (rt, 2);
    for (int i = 0; i < 128; ++i)
        CHECK_NEAR (out[(size_t) i], (i % 64) == 8 ? 2.0f : 0.0f, 1e-6);   // dry + bypassed wet, aligned

    // Back on with a different latency: the dry path follows.
    wet->setBypassed (false);
    wet->latency = 12;
    runImpulses (rt, 6);
    for (const auto& e : rt.getPlan()->getAppliedAlignment())
        CHECK_EQ (e.samples, e.connection.from.node == "in" ? 12 : 0);
    CHECK_EQ (rt.getLatencySamples(), 12);
}

TEST (graph_alignment_follows_sample_rate_changes)
{
    // Phase 8 multi-rate review: a node whose latency depends on the rate
    // (Noise Reduction: 511 samples at 44.1 / 48 kHz, 1023 at 88.2 / 96 kHz,
    // 2047 at 192 kHz). After prepare() at a new rate the dry path is
    // re-aligned and the reported total follows; the output stays aligned.
    auto reg = makeRegistry();
    GraphRuntime rt (reg);
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("nr", "noise_reduction");
    g.addNode ("sum", "add");
    g.addNode ("out", "output");
    g.connect ("in", 0, "sum", 0);
    g.connect ("in", 0, "nr", 0);
    g.connect ("nr", 0, "sum", 1);
    g.connect ("sum", 0, "out", 0);
    g.findNode ("nr")->params["reduction_db"] = 0.0f;   // exact delayed copy
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (g).empty());
    for (const double sr : { 48000.0, 96000.0, 44100.0, 192000.0, 48000.0 })
    {
        rt.prepare (sr, 64);
        const int want = sr >= 176400.0 ? 2047 : sr >= 88200.0 ? 1023 : 511;
        CHECK_EQ (rt.getNode ("nr")->getLatencySamples(), want);
        const int blocks = (want + (int) (sr * 0.05)) / 64 + 8;   // latency + fade-in + margin
        runImpulses (rt, blocks);
        CHECK_EQ (rt.getLatencySamples(), want);
        for (const auto& e : rt.getPlan()->getAppliedAlignment())
            CHECK_EQ (e.samples, e.connection.from.node == "in" ? want : 0);
        // Dry (delayed) + wet impulse coincide: one impulse of 2.0 per block.
        const auto out = runImpulses (rt, 4);
        const int at = (8 + want) % 64;
        for (size_t i = 0; i < out.size(); ++i)
            CHECK_NEAR (out[i], (int) (i % 64) == at ? 2.0f : 0.0f, 1e-4);
    }
}

TEST (graph_alignment_crossfade_is_bounded_and_glitch_free)
{
    // A latency change mid-stream must not produce a jump bigger than the
    // signal itself (no zipper / click from the read-position change).
    auto reg = makeRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 64);
    CHECK (rt.setGraph (dryWetGraph()).empty());
    auto wet = rt.getNodeAs<DelayTestNode> ("wet");
    wet->gain = 0.0f;   // only the aligned dry path is audible
    wet->latency = 200;

    Buffers b (64);
    double phase = 0.0;
    float prev = 0.0f, maxStep = 0.0f;
    for (int k = 0; k < 40; ++k)
    {
        if (k == 20)
            wet->latency = 20;   // dry delay 200 -> 20
        for (int i = 0; i < 64; ++i)
        {
            b.l[(size_t) i] = b.r[(size_t) i] = (float) (0.5 * std::sin (phase));
            phase += 2.0 * juce::MathConstants<double>::pi * 220.0 / 48000.0;
        }
        rt.process (b.in, 2, b.out, 2, 64);
        if (k >= 5)
            for (int i = 0; i < 64; ++i)
            {
                maxStep = std::max (maxStep, std::abs (b.ol[(size_t) i] - prev));
                prev = b.ol[(size_t) i];
            }
        else
            prev = b.ol[63];
    }
    // A 220 Hz sine at 0.5 changes by at most ~0.0144 per sample; a hard
    // jump between two read positions would be up to 1.0.
    CHECK (maxStep < 0.03f);
}

TEST (graph_default_chain_has_no_alignment_and_stays_bit_exact)
{
    // Mic and soundboard are independent sources: never aligned against each
    // other. The default voice must remain a bit-exact passthrough.
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    CHECK (rt.setGraph (voice::buildGraph ({})).empty());
    CHECK_EQ (rt.getPlan()->getNumAlignedConnections(), 0);
    std::mt19937 rng (5);
    std::uniform_real_distribution<float> d (-0.5f, 0.5f);
    Buffers b (256);
    for (int i = 0; i < 256; ++i)
        b.l[(size_t) i] = b.r[(size_t) i] = d (rng);
    rt.process (b.in, 2, b.out, 2, 256);
    CHECK (b.ol == b.l && b.orr == b.r);
}

TEST (graph_plan_swap_fades_without_clicks_and_keeps_node_state)
{
    auto reg = makeRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 64);
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("a", "test_delay");
    g.addNode ("out", "output");
    g.connect ("in", 0, "a", 0);
    g.connect ("a", 0, "out", 0);
    CHECK (rt.setGraph (g).empty());
    const auto nodeBefore = rt.getNode ("a");

    // Constant DC input: the output must never jump by more than one fade step.
    Buffers b (64);
    std::fill (b.l.begin(), b.l.end(), 0.5f);
    std::fill (b.r.begin(), b.r.end(), 0.5f);
    rt.process (b.in, 2, b.out, 2, 64);
    const int swapsBefore = rt.getEngine().getSwapCount();

    auto g2 = g;
    g2.addNode ("b", "gain");
    g2.disconnect ({ { "a", 0 }, { "out", 0 } });
    g2.connect ("a", 0, "b", 0);
    g2.connect ("b", 0, "out", 0);
    CHECK (rt.setGraph (g2).empty());
    CHECK (rt.getNode ("a") == nodeBefore);   // same instance: state preserved

    std::vector<float> all;
    for (int k = 0; k < 10; ++k)
    {
        rt.process (b.in, 2, b.out, 2, 64);
        rt.collectGarbage();
        all.insert (all.end(), b.ol.begin(), b.ol.end());
    }
    CHECK_EQ (rt.getEngine().getSwapCount(), swapsBefore + 1);
    const float fadeStep = 0.5f / (float) rt.getEngine().getSwapFadeSamples();
    float maxStep = 0.0f, minLevel = 1.0f;
    float prev = 0.5f;
    for (float v : all)
    {
        maxStep = std::max (maxStep, std::abs (v - prev));
        minLevel = std::min (minLevel, v);
        prev = v;
    }
    CHECK (maxStep <= fadeStep * 1.01f + 1e-6f);
    CHECK (minLevel < 0.05f);                 // it did dip (fade out, fade in)
    CHECK_NEAR (all.back(), 0.5f, 1e-6);      // and fully recovered
}

TEST (graph_value_only_edits_do_not_swap_plans)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 64);
    auto g = voice::buildGraph ({ { "gain_1", "gain", {} } });
    CHECK (rt.setGraph (g).empty());
    Buffers b (64);
    rt.process (b.in, 2, b.out, 2, 64);
    const int swaps = rt.getEngine().getSwapCount();
    g.findNode ("gain_1")->params["gain_db"] = -6.0f;
    g.findNode ("gain_1")->x = 999.0f;
    CHECK (rt.setGraph (g).empty());
    rt.process (b.in, 2, b.out, 2, 64);
    CHECK_EQ (rt.getEngine().getSwapCount(), swaps);
    CHECK_NEAR (rt.getNode ("gain_1")->getParameter ("gain_db"), -6.0f, 1e-6);
    CHECK (rt.getGraph() == g);
}

TEST (graph_non_finite_output_is_muted)
{
    auto reg = makeRegistry();
    GraphRuntime rt (reg);
    rt.prepare (48000.0, 64);
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("a", "test_delay");
    g.addNode ("out", "output");
    g.connect ("in", 0, "a", 0);
    g.connect ("a", 0, "out", 0);
    CHECK (rt.setGraph (g).empty());
    rt.getNodeAs<DelayTestNode> ("a")->emitNaN = true;
    Buffers b (64);
    std::fill (b.l.begin(), b.l.end(), 0.5f);
    rt.process (b.in, 2, b.out, 2, 64);
    for (int i = 0; i < 64; ++i)
        CHECK (b.ol[(size_t) i] == 0.0f && b.orr[(size_t) i] == 0.0f);
    CHECK_EQ (rt.getEngine().getInvalidBlockCount(), 1);
}

TEST (graph_alignment_and_swaps_do_not_allocate)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    const auto* harmony = findGraphTemplate ("harmony");
    CHECK (harmony != nullptr);
    if (harmony == nullptr)
        return;
    auto g = harmony->graph;
    CHECK (rt.setGraph (g).empty());
    CHECK (rt.getPlan()->getNumAlignedConnections() >= 2);
    Buffers b (256);
    for (int i = 0; i < 256; ++i)
        b.l[(size_t) i] = b.r[(size_t) i] = (float) std::sin (i * 0.05) * 0.3f;

    vctest::resetAudioThreadAllocationStats();
    for (int block = 0; block < 60; ++block)
    {
        if (block % 10 == 5)
        {
            // Structural change (new plan + swap) and a latency change (pitch mode).
            auto g2 = g;
            if ((block / 10) % 2 == 0)
            {
                g2.addNode ("gain_9", "gain");
                g2.disconnect ({ { chain::mixer, 0 }, { chain::limiter, 0 } });
                g2.connect (chain::mixer, 0, "gain_9", 0);
                g2.connect ("gain_9", 0, chain::limiter, 0);
            }
            CHECK (rt.setGraph (g2).empty());
            rt.getNode ("pitch_shift_1")->setParameter ("mode", (float) ((block / 10) % 3));
        }
        {
            vctest::ScopedAudioThread audio;
            rt.process (b.in, 2, b.out, 2, 256);
        }
        rt.collectGarbage();
    }
    const auto stats = vctest::getAudioThreadAllocationStats();
    CHECK_EQ (stats.allocations, (std::size_t) 0);
    CHECK_EQ (stats.deallocations, (std::size_t) 0);
}

//==============================================================================
TEST (graph_rules_report_errors_and_warnings)
{
    // Default chain: clean.
    CHECK (GraphRules::check (voice::buildGraph ({})).empty());

    // No output: a warning (D38: nothing is heard, but it is a valid graph).
    auto g = voice::buildGraph ({});
    g.removeNode (chain::out);
    CHECK (! GraphRules::hasErrors (GraphRules::check (g)));
    CHECK (! GraphRules::check (g).empty());

    // Two outputs are fine (the virtual mic and headphones).
    g = voice::buildGraph ({});
    g.addNode ("out_2", "output").props["output"] = "out_2";
    g.connect (chain::limiter, 0, "out_2", 0);
    CHECK (! GraphRules::hasErrors (GraphRules::check (g)));

    // Unavailable node type (Neural Voice).
    g = voice::buildGraph ({ { "neural_voice_1", "neural_voice", {} } });
    const auto nv = GraphRules::check (g);
    CHECK (GraphRules::hasErrors (nv));
    CHECK (std::any_of (nv.begin(), nv.end(), [] (const GraphIssue& i) { return i.nodeId == "neural_voice_1"; }));

    // Mic not connected: warning only.
    g = voice::buildGraph ({});
    g.disconnect ({ { chain::mic, 0 }, { chain::mixer, 0 } });
    auto issues = GraphRules::check (g);
    CHECK (! GraphRules::hasErrors (issues));
    CHECK_EQ (issues.size(), (size_t) 1);

    // Dry path next to a pitch shift: warning; through the pitch shift only: none.
    issues = GraphRules::check (findGraphTemplate ("harmony")->graph);
    CHECK (! GraphRules::hasErrors (issues));
    CHECK (issues.size() == 1 && issues[0].level == GraphIssue::Level::warning);
    CHECK (GraphRules::check (findGraphTemplate ("monster")->graph).empty());

    // Too many nodes.
    g = voice::buildGraph ({});
    for (int i = 0; i < GraphRules::kMaxNodes; ++i)
        g.addNode ("gain_" + std::to_string (i + 1), "gain");
    CHECK (GraphRules::hasErrors (GraphRules::check (g)));
}

TEST (graph_inputs_take_one_wire_and_older_fan_in_is_a_warning)
{
    // The editor: a second wire into a fed input REPLACES the first (one
    // undo step); undo brings the old wire back.
    GraphDocument doc;
    doc.reset (voice::buildGraph ({}));
    const auto gain = doc.addNode ("gain", 100.0f, 200.0f);
    CHECK (doc.connect ({ chain::mic, 0 }, { gain, 0 }));
    auto wiresInto = [&] (const std::string& node, int port)
    {
        return std::count_if (doc.graph().connections.begin(), doc.graph().connections.end(),
                              [&] (const Connection& c) { return c.to.node == node && c.to.port == port; });
    };
    CHECK_EQ (wiresInto (chain::mixer, 0), 1);
    CHECK (doc.connect ({ gain, 0 }, { chain::mixer, 0 }));
    CHECK_EQ (wiresInto (chain::mixer, 0), 1);
    CHECK (doc.undoName() == "Replace connection");
    const auto& cs = doc.graph().connections;
    CHECK (std::find (cs.begin(), cs.end(), Connection { { gain, 0 }, { chain::mixer, 0 } }) != cs.end());
    CHECK (std::find (cs.begin(), cs.end(), Connection { { chain::mic, 0 }, { chain::mixer, 0 } }) == cs.end());
    CHECK (GraphRules::check (doc.graph()).empty());
    CHECK (doc.undo());
    CHECK_EQ (wiresInto (chain::mixer, 0), 1);
    const auto& back = doc.graph().connections;
    CHECK (std::find (back.begin(), back.end(), Connection { { chain::mic, 0 }, { chain::mixer, 0 } }) != back.end());

    // A refused replacement (it would close a loop) leaves the old wire alone.
    std::string why;
    CHECK (! doc.connect ({ chain::limiter, 0 }, { chain::mixer, 0 }, &why));
    CHECK (why.find ("loop") != std::string::npos);
    CHECK_EQ (wiresInto (chain::mixer, 0), 1);

    // Graphs from older versions / imported JSON may have several wires into
    // one input: they still load and run (summed) but get a warning.
    auto g = voice::buildGraph ({});
    g.addNode ("gain_1", "gain");
    g.connect (chain::mic, 0, "gain_1", 0);
    g.connect ("gain_1", 0, chain::mixer, 0);
    const auto issues = GraphRules::check (g);
    CHECK (! GraphRules::hasErrors (issues));
    CHECK (std::any_of (issues.begin(), issues.end(), [] (const GraphIssue& i)
                        { return i.level == GraphIssue::Level::warning && i.nodeId == chain::mixer
                                 && i.message.find ("several wires") != std::string::npos; }));
    GraphRuntime rt;
    rt.prepare (48000.0, 256);
    CHECK (rt.setGraph (g).empty());

    // Built-in templates and the blank graph use one wire per input.
    std::vector<NodeGraph> builtins { blankGraph() };
    for (const auto& t : graphTemplates())
        builtins.push_back (t.graph);
    for (const auto& b : builtins)
    {
        std::set<std::pair<std::string, int>> fed;
        for (const auto& c : b.connections)
            CHECK (fed.insert ({ c.to.node, c.to.port }).second);
    }
}

TEST (graph_new_clear_is_valid_and_undoable)
{
    const auto blank = blankGraph();
    CHECK (GraphRules::check (blank).empty());   // mic reaches the output: no warnings either
    CHECK_EQ (blank.nodes.size(), (size_t) 2);
    GraphDocument doc;
    doc.reset (findGraphTemplate ("harmony")->graph);
    const auto before = doc.graph();
    CHECK (doc.importJson (blank.toJson().toStdString()));
    CHECK (NodeGraph::sameStructure (doc.graph(), blank));
    CHECK (doc.undo());
    CHECK (NodeGraph::sameStructure (doc.graph(), before));
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (blank).empty());
    CHECK_EQ (rt.getLatencySamples(), 0);
}

TEST (graph_templates_are_valid_and_run)
{
    CHECK (graphTemplates().size() >= 6);
    for (const auto& t : graphTemplates())
    {
        CHECK (! t.name.empty() && ! t.description.empty());
        CHECK (! GraphRules::hasErrors (GraphRules::check (t.graph)));
        // A plain effect chain (also editable in the Voice view) or a real graph.
        CHECK_EQ (voice::isChainGraph (t.graph), t.id == "chain" || t.id == "clean_voice" || t.id == "left_ear");
        GraphRuntime rt;
        rt.prepare (48000.0, 256);
        CHECK (rt.setGraph (t.graph).empty());
        Buffers b (256);
        for (int i = 0; i < 256; ++i)
            b.l[(size_t) i] = b.r[(size_t) i] = (float) std::sin (i * 0.07) * 0.3f;
        for (int k = 0; k < 20; ++k)
            rt.process (b.in, 2, b.out, 2, 256);
        for (float v : b.ol)
            CHECK (std::isfinite (v) && std::abs (v) <= 1.0f);
        // Template JSON round-trips.
        const auto back = NodeGraph::fromJson (t.graph.toJson());
        CHECK (back.has_value() && *back == t.graph);
    }
}

TEST (graph_custom_topology_persists_and_bad_files_fail_safe)
{
    const auto dir = juce::File::createTempFile ("vc_graph_live");
    dir.createDirectory();
    const auto file = dir.getChildFile ("graph.json");

    // No file: the default chain.
    auto live = GraphPersistence::loadLive (file);
    CHECK (! live.custom && ! live.failSafe);
    CHECK (voice::isChainGraph (live.graph));

    // A custom graph is kept as it is (not flattened to a chain).
    const auto custom = findGraphTemplate ("harmony")->graph;
    CHECK (GraphPersistence::save (file, custom));
    live = GraphPersistence::loadLive (file);
    CHECK (live.custom && ! live.failSafe);
    CHECK (live.graph == custom);

    // A chain is normalised and stays a chain.
    CHECK (GraphPersistence::save (file, voice::buildGraph ({ { "gain_1", "gain", { { "gain_db", -3.0f } } } })));
    live = GraphPersistence::loadLive (file);
    CHECK (! live.custom && ! live.failSafe);
    CHECK_EQ (voice::effects (live.graph).size(), (size_t) 1);

    // An effect this version doesn't have -> fail-safe (mic disconnected), never raw mic.
    auto unknown = voice::buildGraph ({ { "pitch_shift_1", "pitch_shift", {} } });
    unknown.findNode ("pitch_shift_1")->type = "neural_voice";
    CHECK (GraphPersistence::save (file, unknown));
    live = GraphPersistence::loadLive (file);
    CHECK (live.failSafe);
    CHECK (! live.problem.empty());
    auto micReaches = [] (const NodeGraph& g)
    {
        for (const auto& c : g.connections)
            if (c.from.node == chain::mic)
                return true;
        return false;
    };
    CHECK (! micReaches (live.graph));
    CHECK (live.graph.findNode (chain::mixer) != nullptr);   // the soundboard still plays: it's the main graph's input (D41)

    // Damaged JSON -> fail-safe too.
    CHECK (file.replaceWithText ("{ not json"));
    live = GraphPersistence::loadLive (file);
    CHECK (live.failSafe && ! micReaches (live.graph));

    // A custom graph that breaks the rules (a node this version lacks) -> fail-safe.
    auto broken = custom;
    broken.addNode ("neural_voice_1", "neural_voice");
    CHECK (GraphPersistence::save (file, broken));
    live = GraphPersistence::loadLive (file);
    CHECK (live.failSafe && ! micReaches (live.graph));

    dir.deleteRecursively();
}

TEST (blend_and_offset_nodes_behave)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 64);

    // Blend at 0 % passes A bit-exact; at 100 % passes B.
    NodeGraph g;
    g.addNode ("in", "input");
    g.addNode ("gain_1", "gain");
    g.findNode ("gain_1")->params["gain_db"] = -6.0f;
    g.addNode ("blend_1", "blend");
    g.findNode ("blend_1")->params["mix"] = 0.0f;
    g.addNode ("out", "output");
    g.connect ("in", 0, "blend_1", 0);
    g.connect ("in", 0, "gain_1", 0);
    g.connect ("gain_1", 0, "blend_1", 1);
    g.connect ("blend_1", 0, "out", 0);
    CHECK (rt.setGraph (g).empty());
    Buffers b (64);
    for (int i = 0; i < 64; ++i)
        b.l[(size_t) i] = b.r[(size_t) i] = (float) std::sin (i * 0.3) * 0.5f;
    for (int k = 0; k < 3; ++k)
        rt.process (b.in, 2, b.out, 2, 64);
    CHECK (b.ol == b.l);
    rt.getNode ("blend_1")->setParameter ("mix", 100.0f);
    for (int k = 0; k < 40; ++k)   // smoother settles
        rt.process (b.in, 2, b.out, 2, 64);
    for (int i = 0; i < 64; ++i)
        CHECK_NEAR (b.ol[(size_t) i], b.l[(size_t) i] * std::pow (10.0f, -6.0f / 20.0f), 1e-3);

    // Subtract: effects on A minus the dry voice on B leaves only what the
    // effects changed. A = the voice through Gain 0 dB, B = the voice: silence.
    {
        NodeGraph d;
        d.addNode ("in", "input");
        d.addNode ("gain_1", "gain");
        d.findNode ("gain_1")->params["gain_db"] = 0.0f;
        d.addNode ("subtract_1", "subtract");
        d.addNode ("out", "output");
        d.connect ("in", 0, "gain_1", 0);
        d.connect ("gain_1", 0, "subtract_1", 0);
        d.connect ("in", 0, "subtract_1", 1);
        d.connect ("subtract_1", 0, "out", 0);
        CHECK (rt.setGraph (d).empty());
        for (int k = 0; k < 40; ++k)
            rt.process (b.in, 2, b.out, 2, 64);
        for (int i = 0; i < 64; ++i)
            CHECK_NEAR (b.ol[(size_t) i], 0.0f, 1e-4);
        // Gain -6 dB on A: what is left is the difference (A - B).
        rt.getNode ("gain_1")->setParameter ("gain_db", -6.0f);
        for (int k = 0; k < 40; ++k)
            rt.process (b.in, 2, b.out, 2, 64);
        for (int i = 0; i < 64; ++i)
            CHECK_NEAR (b.ol[(size_t) i], b.l[(size_t) i] * (std::pow (10.0f, -6.0f / 20.0f) - 1.0f), 1e-3);
        // B gain 0 %: A passes untouched.
        rt.getNode ("subtract_1")->setParameter ("amount", 0.0f);
        for (int k = 0; k < 40; ++k)
            rt.process (b.in, 2, b.out, 2, 64);
        for (int i = 0; i < 64; ++i)
            CHECK_NEAR (b.ol[(size_t) i], b.l[(size_t) i] * std::pow (10.0f, -6.0f / 20.0f), 1e-4);
        CHECK (GraphDocument::inputPortName ("subtract", 1) == "B");
    }

    // The removed Time offset node loads as a Delay at Repeats 0 / Mix 100 %:
    // the same plain delayed copy, creative delay, never latency.
    const auto legacy = NodeGraph::fromJson (R"({"schemaVersion":3,"nodes":[
        {"id":"in","type":"input"},{"id":"offset_1","type":"offset","params":{"time_ms":1.0}},
        {"id":"out","type":"output"}],
        "connections":[{"from":"in:out0","to":"offset_1:in0"},{"from":"offset_1:out0","to":"out:in0"}]})");
    CHECK (legacy.has_value());
    if (! legacy)
        return;
    const auto* migrated = legacy->findNode ("offset_1");
    CHECK (migrated != nullptr && migrated->type == "delay");
    CHECK_NEAR (migrated->params.at ("mix"), 100.0, 0.0);
    CHECK_NEAR (migrated->params.at ("feedback"), 0.0, 0.0);
    CHECK (builtinNodeRegistry().find ("offset") == nullptr);
    GraphRuntime rt2;
    rt2.prepare (48000.0, 64);
    CHECK (rt2.setGraph (*legacy).empty());
    CHECK_EQ (rt2.getLatencySamples(), 0);
    CHECK_EQ (rt2.getNode ("offset_1")->getCreativeDelaySamples(), 48);
    runImpulses (rt2, 40);   // settle (the first plan's start-up)
    const auto out = runImpulses (rt2, 3);
    for (int i = 64; i < 192; ++i)
        CHECK_NEAR (out[(size_t) i], ((i - 48) % 64) == 8 ? 1.0f : 0.0f, 1e-4);
}

TEST (overload_policy_flags_sustained_load_and_recovers_with_hysteresis)
{
    OverloadPolicy p;
    double t = 0.0;
    auto run = [&] (double seconds, double load, int xruns = 0)
    {
        for (double end = t + seconds; t < end; t += 0.05)
            p.update (t, load, xruns);
        return p.getState();
    };
    CHECK (run (2.0, 0.3) == OverloadPolicy::State::ok);
    CHECK (run (4.0, 0.85) == OverloadPolicy::State::high);
    CHECK (run (0.3, 1.0) != OverloadPolicy::State::overloaded);   // a short spike isn't overload
    CHECK (run (4.0, 1.0) == OverloadPolicy::State::overloaded);
    CHECK_EQ (p.getOverloadEvents(), 1);
    CHECK (run (1.5, 0.5) == OverloadPolicy::State::overloaded);   // hysteresis: not yet
    CHECK (run (4.0, 0.5) == OverloadPolicy::State::ok);

    // Dropouts with moderate load also count.
    OverloadPolicy q;
    for (double s = 0.0; s < 2.0; s += 0.05)
        q.update (s, 0.75, (int) (s * 2.0));   // 4 dropouts in 2 s
    CHECK (q.getState() == OverloadPolicy::State::overloaded);
    // NaN load is treated as 0.
    OverloadPolicy r;
    r.update (0.0, std::nan (""), 0);
    CHECK (r.getState() == OverloadPolicy::State::ok);
}

//==============================================================================
TEST (graph_document_edits_undo_redo_and_gestures)
{
    GraphDocument doc;
    doc.reset (voice::buildGraph ({}));
    CHECK (! doc.canUndo());

    // Add + connect: insert a gain between mic and mixer.
    const auto id = doc.addNode ("gain", 100.0f, 50.0f);
    CHECK (id == "gain_1");
    CHECK (doc.addNode ("neural_voice", 0, 0).empty());   // unavailable
    CHECK (doc.addNode ("nonsense", 0, 0).empty());
    CHECK (doc.disconnect ({ { chain::mic, 0 }, { chain::mixer, 0 } }));
    CHECK (doc.connect ({ chain::mic, 0 }, { id, 0 }));
    CHECK (doc.connect ({ id, 0 }, { chain::mixer, 0 }));
    std::string why;
    CHECK (! doc.connect ({ chain::limiter, 0 }, { id, 0 }, &why));   // loop
    CHECK (why.find ("loop") != std::string::npos);
    CHECK (! doc.connect ({ id, 0 }, { chain::mixer, 0 }, &why));     // duplicate
    CHECK (! doc.connect ({ id, 0 }, { id, 0 }, &why));               // itself
    CHECK (! doc.connect ({ id, 3 }, { chain::mixer, 1 }, &why));     // no such port
    CHECK (voice::isChainGraph (doc.graph()));
    CHECK_EQ (voice::effects (doc.graph()).size(), (size_t) 1);
    CHECK (doc.undoName() == "Connect");

    // Undo everything back to the start, then redo.
    const auto full = doc.graph();
    int steps = 0;
    while (doc.undo())
        ++steps;
    CHECK_EQ (steps, 4);
    CHECK (doc.graph() == voice::buildGraph ({}));
    while (doc.redo())
        --steps;
    CHECK_EQ (steps, 0);
    CHECK (doc.graph() == full);

    // A drag is one step, however many moves it has.
    doc.beginGesture ("Move");
    for (int i = 0; i < 10; ++i)
        doc.moveNodes ({ { id, { 100.0f + (float) i * 5.0f, 50.0f } } });
    CHECK (! doc.undo());   // not during a gesture
    doc.endGesture();
    CHECK_NEAR (doc.graph().findNode (id)->x, 145.0f, 1e-6);
    CHECK (doc.undo());
    CHECK_NEAR (doc.graph().findNode (id)->x, 100.0f, 1e-6);
    CHECK (doc.redo());

    // An empty gesture records nothing.
    const auto before = doc.undoName();
    doc.beginGesture ("Move");
    doc.endGesture();
    CHECK (doc.undoName() == before);

    // Duplicate copies values and internal wires; outputs and limiters too (D38).
    CHECK (doc.syncValues ([&] { auto g = doc.graph(); g.findNode (id)->params["gain_db"] = -4.0f; return g; }()));
    const auto copies = doc.duplicate ({ id, chain::out, chain::limiter });
    CHECK_EQ (copies.size(), (size_t) 3);
    CHECK (doc.removeNodes ({ copies[1], copies[2] }));
    CHECK_NEAR (doc.graph().findNode (copies[0])->params.at ("gain_db"), -4.0f, 1e-6);

    // Remove (with its wires), bypass, disconnect-all.
    CHECK (doc.removeNodes ({ copies[0] }));
    CHECK (doc.graph().findNode (copies[0]) == nullptr);
    CHECK (doc.setBypassed (id, true));
    CHECK (! doc.setBypassed (id, true));
    CHECK (doc.disconnectAll (id));
    CHECK (std::none_of (doc.graph().connections.begin(), doc.graph().connections.end(),
                         [&] (const Connection& c) { return c.from.node == id || c.to.node == id; }));

    // History is capped.
    for (int i = 0; i < GraphDocument::kMaxUndo + 20; ++i)
        doc.moveNodes ({ { id, { (float) i, 0.0f } } });
    int count = 0;
    while (doc.undo())
        ++count;
    CHECK_EQ (count, GraphDocument::kMaxUndo);

    // syncValues never touches structure.
    auto live = doc.graph();
    live.addNode ("x_1", "gain");
    const auto rev = doc.getRevision();
    CHECK (! doc.syncValues (live));
    CHECK (doc.graph().findNode ("x_1") == nullptr);
    CHECK_EQ (doc.getRevision(), rev);
}

TEST (graph_document_import_export_and_arrange)
{
    GraphDocument doc;
    doc.reset (voice::buildGraph ({}));
    const auto harmony = findGraphTemplate ("harmony")->graph;
    std::string err;
    CHECK (doc.importJson (harmony.toJson().toStdString(), &err));
    CHECK (doc.graph() == harmony);
    CHECK (doc.undoName() == "Import");
    CHECK (NodeGraph::fromJson (juce::String (doc.exportJson())) == std::optional<NodeGraph> (harmony));

    // Hostile / invalid input is rejected and leaves the document unchanged.
    for (const char* bad : { "", "{", "[]", "{}", "{\"schemaVersion\": 99, \"nodes\": [], \"connections\": []}",
                             "{\"schemaVersion\": 2, \"nodes\": [{\"id\": \"a\", \"type\": \"warp_drive\"}], \"connections\": []}" })
    {
        err.clear();
        CHECK (! doc.importJson (bad, &err));
        CHECK (! err.empty());
        CHECK (doc.graph() == harmony);
    }
    auto nv = voice::buildGraph ({ { "neural_voice_1", "neural_voice", {} } });
    CHECK (! doc.importJson (nv.toJson().toStdString(), &err));
    CHECK (err.find ("available") != std::string::npos);

    // A graph with rule problems (no output) still imports: the editor shows them.
    auto noOut = harmony;
    noOut.removeNode (chain::out);
    CHECK (doc.importJson (noOut.toJson().toStdString(), &err));

    // Arrange: columns by depth, sources first.
    doc.reset (harmony);
    CHECK (doc.autoArrange (200.0f, 100.0f));
    const auto& g = doc.graph();
    CHECK_NEAR (g.findNode (chain::mic)->x, 0.0f, 1e-6);
    CHECK (g.findNode ("blend_1")->x > g.findNode ("pitch_shift_1")->x);
    CHECK (g.findNode (chain::out)->x > g.findNode (chain::limiter)->x);

    CHECK (GraphDocument::displayName (g, *g.findNode (chain::mic)) == "Microphone");
    CHECK (GraphDocument::inputPortName ("mixer", 1) == "Soundboard");
    CHECK (GraphDocument::inputPortName ("blend", 0) == "A");
}

TEST (voice_adjustable_nodes_cover_branches)
{
    // A chain: identical to the mic -> mixer walk.
    const auto chainGraph = voice::buildGraph ({ { "eq_1", "eq", {} }, { "gain_1", "gain", {} } });
    const auto a = voice::adjustableNodes (chainGraph), b = voice::effects (chainGraph);
    CHECK (a.size() == 2 && b.size() == 2);
    CHECK (a[0].id == b[0].id && a[1].id == b[1].id);

    // Harmony branches after the mic: the walk stops, the listing doesn't.
    const auto* harmony = findGraphTemplate ("harmony");
    CHECK (harmony != nullptr);
    const auto all = voice::adjustableNodes (harmony->graph);
    CHECK (voice::effects (harmony->graph).empty());
    CHECK (all.size() == 2);
    auto pos = [&] (const char* id)
    {
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].id == id)
                return (int) i;
        return -1;
    };
    CHECK (pos ("pitch_shift_1") >= 0 && pos ("blend_1") > pos ("pitch_shift_1"));
    for (const auto& n : all)
        CHECK (n.type != "input" && n.type != "output" && n.type != "mixer" && n.type != "limiter" && n.type != "soundboard_source");
}
