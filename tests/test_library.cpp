// My Library: starter presets, user voices, persistence, hostile input.

#include "TestHarness.h"

#include "graph/GraphPersistence.h"
#include "graph/GraphRuntime.h"
#include "graph/VoiceChain.h"
#include "graph/GraphRules.h"
#include "graph/VoiceLibrary.h"
#include "nodes/PitchShiftNode.h"

#include <algorithm>
#include <cmath>
#include <set>

using namespace vc;

namespace {

struct TempFile
{
    juce::File f = juce::File::getSpecialLocation (juce::File::tempDirectory)
                       .getChildFile ("vc_lib_" + juce::String (juce::Random::getSystemRandom().nextInt64()) + ".json");
    ~TempFile()
    {
        f.deleteFile();
        for (const auto* v : { ".v0.bak", ".v1.bak", ".v2.bak" })
            f.getSiblingFile (f.getFileName() + v).deleteFile();
    }
};

} // namespace

TEST (starter_presets_exist_build_valid_graphs_and_report_their_latency)
{
    const auto& presets = VoiceLibrary::starterPresets();
    for (auto name : { "Clean", "Deep Voice", "Chipmunk", "Subtle Shift", "Off-pitch", "Harmony" })
        CHECK (std::any_of (presets.begin(), presets.end(), [&] (const VoicePreset& p) { return p.name == name; }));

    for (const auto& p : presets)
    {
        CHECK (p.builtin);
        CHECK (p.id.rfind ("starter:", 0) == 0);
        GraphRuntime rt;
        rt.prepare (48000.0, 256);
        const auto g = p.graph ? *p.graph : voice::buildGraph (p.effects);
        CHECK (! GraphRules::hasErrors (GraphRules::check (g)));
        CHECK (g.validate (builtinNodeRegistry()).empty());
        CHECK (rt.setGraph (g).empty());
        if (! p.graph)
            CHECK_EQ (voice::effects (rt.getGraph()).size(), p.effects.size());   // no effect was dropped
        else
            CHECK (rt.getGraph() == *p.graph);

        // Every preset's parameters are within range (the node keeps them unchanged).
        for (const auto& e : p.effects)
            if (auto node = rt.getNode (e.id))
                for (const auto& [k, v] : e.params)
                {
                    CHECK (node->indexOf (k) >= 0);
                    CHECK_NEAR (node->getParameter (k), v, 1e-6);
                }

        // Latency: 0 for Clean, 20 ms (Lowest latency pitch) for the others.
        const double ms = rt.getLatencySamples() * 1000.0 / 48000.0;
        const bool hasPitch = std::any_of (g.nodes.begin(), g.nodes.end(), [] (const NodeSpec& e) { return e.type == "pitch_shift"; });
        CHECK_NEAR (ms, hasPitch ? 20.0 : 0.0, 0.05);
        CHECK (p.description.contains (hasPitch ? "20 ms" : "Zero"));
    }
}

TEST (library_user_voices_add_rename_duplicate_remove_and_protect_starters)
{
    TempFile tmp;
    VoiceLibrary lib (tmp.f);
    const auto& deep = VoiceLibrary::starterPresets()[1];

    // Starter presets are read-only.
    CHECK (! lib.rename (deep.id, "Mine"));
    CHECK (! lib.remove (deep.id));
    CHECK (! lib.updateVoice (deep.id, {}));

    const auto copy = lib.duplicate (deep.id);
    CHECK (copy == "user_1");
    CHECK (lib.find (copy)->name == "Deep Voice 2");   // unique, case-insensitive
    CHECK (lib.sameEffects (lib.find (copy)->effects, deep.effects));
    CHECK (! lib.find (copy)->builtin);

    const auto mine = lib.addChainVoice ("  Radio host  ", { });
    CHECK (lib.find (mine)->name == "Radio host");
    CHECK (lib.rename (mine, "deep voice"));
    CHECK (lib.find (mine)->name == "deep voice 3");    // "Deep Voice" and "Deep Voice 2" are taken
    CHECK (lib.addChainVoice ("", {}) != "");
    CHECK (lib.find ("user_3")->name == "My voice");

    // Unknown effect types and out-of-range values never get in.
    NodeSpec bogus;
    bogus.id = "x_1";
    bogus.type = "flux_capacitor";
    NodeSpec loud;
    loud.id = "gain_1";
    loud.type = "gain";
    loud.params = { { "gain_db", 999.0f }, { "nonsense", 1.0f }, { "gain_db_nan", NAN } };
    CHECK (lib.updateVoice (mine, { bogus, loud }));
    const auto& saved = lib.find (mine)->effects;
    CHECK_EQ (saved.size(), (size_t) 1);
    CHECK (saved[0].params.size() == 1 && saved[0].params.at ("gain_db") <= 36.0f);

    lib.setActiveId (mine);
    CHECK (lib.remove (mine));
    CHECK (lib.getActiveId().empty());
    CHECK (lib.find (mine) == nullptr);
}

TEST (library_same_effects_ignores_ids_and_default_values)
{
    VoiceLibrary lib (juce::File {});
    NodeSpec a;
    a.id = "pitch_shift_1";
    a.type = "pitch_shift";
    a.params = { { "semitones", -5.0f } };
    NodeSpec b = a;
    b.id = "pitch_shift_7";
    b.params["mix"] = 100.0f;   // the default
    CHECK (lib.sameEffects ({ a }, { b }));
    b.params["semitones"] = -4.0f;
    CHECK (! lib.sameEffects ({ a }, { b }));
    b = a;
    b.bypassed = true;
    CHECK (! lib.sameEffects ({ a }, { b }));
    CHECK (! lib.sameEffects ({ a }, { a, a }));
}

TEST (library_json_round_trip_graph_voices_and_hostile_input)
{
    TempFile tmp;
    {
        VoiceLibrary lib (tmp.f);
        const auto id = lib.duplicate ("starter:chipmunk");
        lib.rename (id, "Squeaky");
        auto g = voice::buildGraph (VoiceLibrary::starterPresets()[2].effects);
        const auto gid = lib.addGraphVoice ("Two pitches", g);
        CHECK (! gid.empty());
        lib.setActiveId (id);
        CHECK (lib.save());
    }
    CHECK (tmp.f.loadFileAsString().contains ("\"schemaVersion\": 2"));
    VoiceLibrary back (tmp.f);
    back.load();
    CHECK_EQ (back.getUserVoices().size(), (size_t) 2);
    CHECK (back.find ("user_1")->name == "Squeaky");
    CHECK (back.sameEffects (back.find ("user_1")->effects, VoiceLibrary::starterPresets()[2].effects));
    CHECK (back.find ("user_2")->isGraphVoice());
    CHECK (back.getActiveId() == "user_1");
    CHECK (back.addChainVoice ("x", {}) == "user_3");

    // Hostile: wrong types, duplicate / foreign ids, invalid graphs, huge names.
    const auto hostile = juce::JSON::parse (juce::String (R"({"schemaVersion":1,"active":"starter:nope","voices":[
        {"id":"user_5","name":"A","effects":[{"id":"g","type":"gain","params":{"gain_db":"x"}},{"type":"robot"},7]},
        {"id":"user_5","name":"A"},
        {"id":"starter:deep_voice","name":"Fake starter"},
        {"id":"user_9","name":")") + juce::String::repeatedString ("n", 5000) + R"(","graph":{"nodes":[{"id":"a","type":"bogus"}]}},
        12, null, "voice", {"effects":"not a list"}]})");
    VoiceLibrary h (juce::File {});
    h.fromVar (hostile);
    const auto& voices = h.getUserVoices();
    CHECK_EQ (voices.size(), (size_t) 5);
    std::set<std::string> ids;
    for (const auto& v : voices)
    {
        CHECK (v.id.rfind ("user_", 0) == 0);
        CHECK (ids.insert (v.id).second);
        CHECK (v.name.length() <= VoiceLibrary::kMaxNameLength + 3);
        CHECK (! v.isGraphVoice());          // the invalid graph was dropped
    }
    CHECK (voices[0].effects.size() == 2);   // gain + robot; the bare 7 is skipped
    CHECK (voices[1].name == "A 2");
    CHECK (h.getActiveId().empty());
}

TEST (old_files_reset_the_delays_previous_default_repeats)
{
    // v0.2.0 saved the Delay's old default (35 % feedback: the voice kept
    // repeating). Loading resets exactly that value to 0 = one echo (D22);
    // a different, deliberately chosen amount is kept.
    TempFile graphFile, libFile;
    {
        auto old = voice::buildGraph ({ { "delay_1", "delay", { { "time_ms", 5000.0f }, { "feedback", 35.0f }, { "mix", 35.0f } } },
                                        { "delay_2", "delay", { { "time_ms", 300.0f }, { "feedback", 60.0f } } } });
        auto v = old.toVar();
        v.getDynamicObject()->setProperty ("schemaVersion", 2);
        graphFile.f.replaceWithText (juce::JSON::toString (v));
    }
    const auto live = GraphPersistence::loadLive (graphFile.f);
    const auto* d1 = live.graph.findNode ("delay_1");
    const auto* d2 = live.graph.findNode ("delay_2");
    CHECK (d1 != nullptr && d2 != nullptr);
    if (d1 != nullptr && d2 != nullptr)
    {
        CHECK_NEAR (d1->params.at ("feedback"), 0.0, 0.0);
        CHECK_NEAR (d1->params.at ("time_ms"), 5000.0, 0.0);
        CHECK_NEAR (d2->params.at ("feedback"), 60.0, 0.0);
    }

    libFile.f.replaceWithText (R"({"schemaVersion":1,"active":"user_1","voices":[
        {"id":"user_1","name":"Echo","effects":[{"id":"delay_1","type":"delay","params":{"feedback":35}}]}]})");
    VoiceLibrary lib (libFile.f);
    lib.load();
    const auto* v = lib.find ("user_1");
    CHECK (v != nullptr && v->effects.size() == 1);
    if (v != nullptr && v->effects.size() == 1)
        CHECK_NEAR (v->effects[0].params.at ("feedback"), 0.0, 0.0);

    juce::var plain (new juce::DynamicObject());
    resetLegacyDelayRepeats (plain);   // harmless on unrelated objects
    juce::var nothing;
    resetLegacyDelayRepeats (nothing);
}
