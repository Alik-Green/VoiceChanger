#include "GraphPersistence.h"

#include "GraphRules.h"
#include "GraphRuntime.h"
#include "VoiceChain.h"
#include "core/SettingsStore.h"
#include "core/VersionedJson.h"

namespace vc {

namespace {
/** v1 -> v2: the fixed Input EQ ("in_eq") and Output EQ ("out_eq") became
    ordinary voice effects. An EQ with any band on is kept (with its bypass
    state) as "eq_1"/"eq_2" in that order; flat ones are dropped (they were
    skipped, bit-exact). Output EQ moves before the mixer: identical sound
    while there is no soundboard (Phase 5). */
void migrateV1ToV2 (juce::DynamicObject& o)
{
    const auto old = NodeGraph::fromVar (juce::var (&o));
    if (! old)
        return;

    std::vector<NodeSpec> fx;
    for (const char* oldId : { "in_eq", "out_eq" })
        if (const auto* n = old->findNode (oldId); n != nullptr && n->type == "eq" && voice::eqHasActiveBands (*n))
        {
            NodeSpec e = *n;
            e.id = voice::newEffectId (fx, "eq");
            fx.push_back (e);
        }

    auto g = voice::buildGraph (fx);
    GraphPersistence::mergeValues (g, *old);   // mixer / limiter values
    const auto v = g.toVar();
    o.setProperty ("nodes", v.getProperty ("nodes", {}));
    o.setProperty ("connections", v.getProperty ("connections", {}));
}

VersionedJsonFile makeFile (const juce::File& file)
{
    return VersionedJsonFile (file, NodeGraph::schemaVersion, { { 1, migrateV1ToV2 },
                                                                   // v3 (0.3.0) adds optional "props" and
                                                                   // "subgraphs"; the Delay's old default
                                                                   // repeats are reset (D22).
                                                                   { 2, [] (juce::DynamicObject& o)
                                                                     {
                                                                         juce::var v (&o);
                                                                         resetLegacyDelayRepeats (v);
                                                                     } } });
}
} // namespace

void resetLegacyDelayRepeats (juce::var& v)
{
    if (auto* arr = v.getArray())
    {
        for (auto& item : *arr)
            resetLegacyDelayRepeats (item);
        return;
    }
    auto* o = v.getDynamicObject();
    if (o == nullptr)
        return;
    if (o->getProperty ("type").toString() == "delay")
        if (auto* p = o->getProperty ("params").getDynamicObject(); p != nullptr && p->hasProperty ("feedback"))
            if (std::abs ((double) p->getProperty ("feedback") - 35.0) < 1.0e-3)
                p->setProperty ("feedback", 0.0);
    for (auto& prop : o->getProperties())
    {
        auto child = prop.value;   // shares the referenced object / array
        resetLegacyDelayRepeats (child);
    }
}

juce::File GraphPersistence::defaultFile()
{
    return SettingsStore::getAppDataDirectory().getChildFile ("graph.json");
}

void GraphPersistence::mergeValues (NodeGraph& target, const NodeGraph& saved)
{
    for (auto& node : target.nodes)
    {
        if (const auto* s = saved.findNode (node.id); s != nullptr && s->type == node.type)
        {
            node.params = s->params;
            node.bypassed = s->bypassed;
        }
    }
}

NodeGraph GraphPersistence::loadStageOne (const juce::File& file, const NodeRegistry& registry)
{
    auto graph = buildStageOneGraph (registry);
    const auto loaded = makeFile (file).load();
    if (! loaded.valid)
        return graph;

    if (auto saved = NodeGraph::fromVar (loaded.data))
    {
        // Rebuild from the saved effect list (normalises the structure and drops
        // unknown types), then restore the fixed nodes' values.
        graph = voice::buildGraph (voice::effects (*saved), registry);
        mergeValues (graph, *saved);
    }
    else if (loaded.newerThanApp)
    {
        // A newer format we can't parse fully: keep defaults, don't overwrite blindly
        // (VersionedJsonFile::save keeps a .bak before replacing it).
    }
    return graph;
}

NodeGraph GraphPersistence::failSafeGraph (const NodeGraph* saved, const NodeRegistry& registry)
{
    auto g = voice::buildGraph ({}, registry);
    if (saved != nullptr)
        mergeValues (g, *saved);
    g.disconnect ({ { chain::mic, 0 }, { chain::mixer, 0 } });
    return g;
}

GraphPersistence::LiveGraph GraphPersistence::loadLive (const juce::File& file, const NodeRegistry& registry)
{
    LiveGraph r;
    const auto loaded = makeFile (file).load();
    if (! loaded.exists)
    {
        r.graph = buildStageOneGraph (registry);
        return r;
    }
    auto failSafe = [&] (std::string why, const NodeGraph* saved)
    {
        r.graph = failSafeGraph (saved, registry);
        r.failSafe = true;
        r.problem = std::move (why);
        return r;
    };
    if (! loaded.valid)
        return failSafe ("the saved voice (graph.json) couldn't be read (" + loaded.error + ").", nullptr);

    auto saved = NodeGraph::fromVar (loaded.data);
    if (! saved)
        return failSafe (loaded.newerThanApp ? "the saved voice was made by a newer version of VoiceChanger."
                                             : "the saved voice (graph.json) is damaged.", nullptr);

    if (voice::isChainGraph (*saved, registry))
    {
        for (const auto& fx : voice::effects (*saved))
            if (const auto* info = registry.find (fx.type); info == nullptr || ! info->available || ! info->create)
                return failSafe ("the saved voice uses an effect this version doesn't have ("" + fx.type + "").", &*saved);
        r.graph = voice::buildGraph (voice::effects (*saved), registry);
        mergeValues (r.graph, *saved);
        return r;
    }

    const auto issues = GraphRules::check (*saved, registry);
    if (GraphRules::hasErrors (issues))
        return failSafe ("the saved custom graph can't run: " + GraphRules::firstError (issues), &*saved);
    r.graph = *saved;
    r.custom = true;
    return r;
}

bool GraphPersistence::save (const juce::File& file, const NodeGraph& graph)
{
    return makeFile (file).save (graph.toVar());
}

} // namespace vc
