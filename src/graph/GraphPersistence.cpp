#include "GraphPersistence.h"

#include "GraphRuntime.h"
#include "core/SettingsStore.h"
#include "core/VersionedJson.h"

namespace vc {

namespace {
VersionedJsonFile makeFile (const juce::File& file)
{
    // No migrations yet: schemaVersion 1 is the first graph format.
    return VersionedJsonFile (file, NodeGraph::schemaVersion);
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
        mergeValues (graph, *saved);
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
