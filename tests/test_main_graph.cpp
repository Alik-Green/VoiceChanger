// VoiceChanger - the main graph (D38): channel nodes, routes, library voices
// as subgraph definitions, and several sources / outputs in one runtime.

#include "TestHarness.h"

#include "graph/GraphFlatten.h"
#include "graph/GraphMain.h"
#include "graph/GraphRules.h"
#include "graph/GraphRuntime.h"
#include "graph/NodeRegistry.h"
#include "graph/SharedBlock.h"
#include "graph/VoiceChain.h"

#include <algorithm>
#include <vector>

using namespace vc;

namespace {

bool hasRoute (const std::vector<maingraph::Route>& routes, const std::string& out, bool direct)
{
    return std::any_of (routes.begin(), routes.end(), [&] (const maingraph::Route& r) { return r.output == out && r.direct == direct; });
}

} // namespace

TEST (main_graph_ids_map_to_slots)
{
    CHECK_EQ (sourceSlotOf (""), 0);
    CHECK_EQ (sourceSlotOf ("in_1"), 0);
    CHECK_EQ (sourceSlotOf ("in_8"), 7);
    CHECK_EQ (sourceSlotOf ("master"), InputChannelTable::kMasterSlot);
    CHECK_EQ (sourceSlotOf ("app_2"), InputChannelTable::kMasterSlot + 1);
    CHECK_EQ (sourceSlotOf ("app_8"), InputChannelTable::kMaxChannels - 1);
    CHECK_EQ (sourceSlotOf ("in_9"), -1);
    CHECK_EQ (sourceSlotOf ("app_1"), -1);
    CHECK_EQ (sourceSlotOf ("out_1"), -1);
    for (int k = 0; k < InputChannelTable::kMaxChannels; ++k)
        CHECK_EQ (sourceSlotOf (sourceIdOf (k)), k);

    CHECK_EQ (outputSlotOf (""), 0);
    CHECK_EQ (outputSlotOf ("out_2"), 1);
    CHECK_EQ (outputSlotOf ("out_9"), -1);
    CHECK_EQ (outputSlotOf ("in_1"), -1);
    for (int k = 0; k < OutputTable::kMaxOutputs; ++k)
        CHECK_EQ (outputSlotOf (outputIdOf (k)), k);
}

TEST (main_graph_default_wiring_and_routes)
{
    const auto& reg = builtinNodeRegistry();
    auto g = maingraph::buildDefault ("out_1");
    CHECK (g.validate (reg).empty());
    CHECK (! GraphRules::hasErrors (GraphRules::check (g)));
    CHECK (g.findNode (maingraph::voiceNodeId) != nullptr);
    CHECK_EQ ((int) maingraph::nodesOf (g, "in_1").size(), 1);
    CHECK_EQ ((int) maingraph::nodesOf (g, "master").size(), 1);
    CHECK_EQ ((int) maingraph::nodesOf (g, "out_1").size(), 1);

    // Mic -> Voice -> out_1 (through the subgraph, not direct); Master -> out_1 direct.
    auto mic = maingraph::routesFrom (g, "in_1");
    CHECK (hasRoute (mic, "out_1", false));
    CHECK (maingraph::reachesAnOutput (g, "in_1"));
    CHECK (hasRoute (maingraph::routesFrom (g, "master"), "out_1", true));

    // A second output: Master to the headphones as well, then off the main output.
    CHECK (maingraph::setDirectRoute (g, "master", "out_2", true));
    CHECK_EQ ((int) maingraph::nodesOf (g, "out_2").size(), 1);
    auto routes = maingraph::routesFrom (g, "master");
    CHECK (hasRoute (routes, "out_1", true) && hasRoute (routes, "out_2", true));
    CHECK (maingraph::setDirectRoute (g, "master", "out_1", false));
    routes = maingraph::routesFrom (g, "master");
    CHECK (! hasRoute (routes, "out_1", true) && hasRoute (routes, "out_2", true));
    CHECK (g.validate (reg).empty());

    // An app channel without wires is heard nowhere (its apps aren't captured).
    const auto media = maingraph::addChannelNode (g, "app_2");
    CHECK (! media.empty());
    CHECK (! maingraph::reachesAnOutput (g, "app_2"));
    // Through an effect: a route, not a direct one.
    auto& rv = g.addNode ("reverb_1", "reverb");
    (void) rv;
    CHECK (g.connect (media, 0, "reverb_1", 0));
    CHECK (g.connect ("reverb_1", 0, maingraph::nodesOf (g, "out_2").front(), 0));
    CHECK (hasRoute (maingraph::routesFrom (g, "app_2"), "out_2", false));
    CHECK (maingraph::reachesAnOutput (g, "app_2"));

    // Removing the channel removes its nodes and wires.
    maingraph::removeChannelNodes (g, "app_2");
    CHECK (maingraph::nodesOf (g, "app_2").empty());
    CHECK (g.validate (reg).empty());
    for (const auto& c : g.connections)
        CHECK (c.from.node != media);
}

TEST (main_graph_library_voices_become_subgraph_definitions)
{
    const auto& reg = builtinNodeRegistry();
    auto g = maingraph::buildDefault ({});
    const auto defsBefore = g.subgraphs.size();

    // A My Library voice replaces the Voice subgraph's definition.
    const auto deep = voice::buildGraph ({ { "pitch_shift_1", "pitch_shift", { { "semitones", -5.0f } } } });
    CHECK (maingraph::replaceDefinition (g, maingraph::voiceNodeId, deep, "Deep Voice"));
    CHECK (g.validate (reg).empty());
    CHECK_EQ (g.subgraphs.size(), defsBefore);   // the old definition went with its last use
    CHECK (maingraph::reachesAnOutput (g, "in_1"));
    const auto flat = flattenSubgraphs (g);
    CHECK (flat.has_value());
    if (flat)
        CHECK (flat->graph.findNode (std::string (maingraph::voiceNodeId) + "/pitch_shift_1") != nullptr);
    CHECK (! maingraph::replaceDefinition (g, "in_1", deep, "x"));   // not an instance

    // Back out as a standalone graph (Save to My Library): same processing nodes.
    const auto* inst = g.findNode (maingraph::voiceNodeId);
    CHECK (inst != nullptr);
    if (inst != nullptr)
    {
        const auto back = maingraph::definitionAsGraph (g, inst->props.at ("def"));
        CHECK (back.validate (reg).empty());
        CHECK (back.findNode ("pitch_shift_1") != nullptr);
        CHECK (! GraphRules::hasErrors (GraphRules::check (back)));
    }

    // setVoice: replaces the voice; after Clear (no Voice node) it adds one
    // between the mic and the main output again, replacing the direct wire.
    CHECK (maingraph::setVoice (g, voice::buildGraph ({}), "Plain"));
    CHECK (g.validate (reg).empty());
    g.removeNode (maingraph::voiceNodeId);
    CHECK (maingraph::setDirectRoute (g, "in_1", "out_1", true));
    CHECK (maingraph::setVoice (g, deep, "Deep Voice"));
    CHECK (g.validate (reg).empty());
    CHECK (g.findNode (maingraph::voiceNodeId) != nullptr);
    auto micRoutes = maingraph::routesFrom (g, "in_1");
    CHECK (hasRoute (micRoutes, "out_1", false) && ! hasRoute (micRoutes, "out_1", true));
    // Fail-safe (mic unplugged from the voice): setVoice connects it again.
    g.connections.erase (std::remove_if (g.connections.begin(), g.connections.end(),
                                         [] (const Connection& c) { return c.to.node == maingraph::voiceNodeId; }),
                         g.connections.end());
    CHECK (! maingraph::reachesAnOutput (g, "in_1"));
    CHECK (maingraph::setVoice (g, deep, "Deep Voice"));
    CHECK (maingraph::reachesAnOutput (g, "in_1"));

    // Another library graph as a second definition (Import / insert).
    const auto defsNow = g.subgraphs.size();
    const auto defId = maingraph::addAsDefinition (g, voice::buildGraph ({ { "reverb_1", "reverb", {} } }), "Hall");
    CHECK (! defId.empty());
    CHECK_EQ (g.subgraphs.size(), defsNow + 1);
    CHECK (g.validate (reg).empty());
    const auto clip = maingraph::asSubgraphClip (voice::buildGraph ({}), "Plain");
    CHECK_EQ ((int) clip.nodes.size(), 1);
    CHECK_EQ ((int) clip.subgraphs.size() >= 1, true);
}

TEST (main_graph_runs_several_sources_into_several_outputs)
{
    // Mic -> out_1, Master -> out_1 AND out_2: out_1 is the sum, out_2 Master only.
    NodeGraph g;
    auto& mic = g.addNode ("in_1", "input");
    mic.props["channel"] = "in_1";
    auto& master = g.addNode ("master", "input");
    master.props["channel"] = "master";
    auto& o1 = g.addNode ("out_1", "output");
    o1.props["output"] = "out_1";
    auto& o2 = g.addNode ("out_2", "output");
    o2.props["output"] = "out_2";
    CHECK (g.connect ("in_1", 0, "out_1", 0));
    CHECK (g.connect ("master", 0, "out_1", 0));
    CHECK (g.connect ("master", 0, "out_2", 0));

    InputChannelTable inputs;
    OutputTable outputs;
    GraphRuntime rt (builtinNodeRegistry(), NodeContext { nullptr, nullptr, nullptr, &inputs, &outputs });
    constexpr int n = 64;
    rt.prepare (48000.0, n);
    CHECK (rt.setGraph (g).empty());

    std::vector<float> micL (n, 0.25f), micR (n, 0.25f), appL (n, 0.5f), appR (n, -0.5f);
    const float* micCh[] = { micL.data(), micR.data() };
    const float* appCh[] = { appL.data(), appR.data() };
    inputs.slots[0] = { micCh, 2, n, true };
    inputs.slots[(size_t) InputChannelTable::kMasterSlot] = { appCh, 2, n, true };

    std::vector<float> o1L (n, 9.0f), o1R (n, 9.0f), o2L (n, 9.0f), o2R (n, 9.0f);
    outputs.slots[0].channels[0] = o1L.data();
    outputs.slots[0].channels[1] = o1R.data();
    outputs.slots[1].channels[0] = o2L.data();
    outputs.slots[1].channels[1] = o2R.data();
    for (int k = 0; k < 2; ++k)
    {
        outputs.slots[(size_t) k].numSamples = n;
        outputs.slots[(size_t) k].valid = true;
    }

    std::vector<float> devL (n, 0.25f), devR (n, 0.25f), outL (n), outR (n);
    const float* devIn[] = { devL.data(), devR.data() };
    float* devOut[] = { outL.data(), outR.data() };
    for (int block = 0; block < 2; ++block)
    {
        for (auto& s : outputs.slots)
            s.written = false;
        rt.process (devIn, 2, devOut, 2, n);
    }
    CHECK (outputs.slots[0].written && outputs.slots[1].written);
    CHECK_NEAR (o1L[10], 0.75f, 1e-6);
    CHECK_NEAR (o1R[10], -0.25f, 1e-6);
    CHECK_NEAR (o2L[10], 0.5f, 1e-6);
    CHECK_NEAR (o2R[10], -0.5f, 1e-6);
    CHECK (! outputs.slots[2].written);   // nothing wired: silence

    // An app channel without audio this block (slot invalid) reads silence.
    auto g2 = g;
    auto& media = g2.addNode ("app_2", "input");
    media.props["channel"] = "app_2";
    CHECK (g2.connect ("app_2", 0, "out_2", 0));
    CHECK (rt.setGraph (g2).empty());
    for (int block = 0; block < 2; ++block)
    {
        for (auto& s : outputs.slots)
            s.written = false;
        rt.process (devIn, 2, devOut, 2, n);
    }
    CHECK_NEAR (o2L[10], 0.5f, 1e-6);
    CHECK_NEAR (o2R[10], -0.5f, 1e-6);
}
