#include "GraphPersistence.h"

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
    return VersionedJsonFile (file, NodeGraph::schemaVersion, { { 1, migrateV1ToV2 } });
}
} // namespace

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

bool GraphPersistence::save (const juce::File& file, const NodeGraph& graph)
{
    return makeFile (file).save (graph.toVar());
}

} // namespace vc
