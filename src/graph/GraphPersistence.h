#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <juce_core/juce_core.h>

namespace vc {

/**
    Persistence for the voice graph (graph.json, schemaVersion = NodeGraph::schemaVersion).

    Stage 1 has a hard-wired chain, so loading MERGES the saved node params and
    bypass flags into the current default chain by node id + type. A file saved
    before a node existed (e.g. before the soundboard) still loads; nodes it
    doesn't know keep their defaults; unknown saved nodes are ignored.

    Message thread only (file I/O).
*/
struct GraphPersistence
{
    static juce::File defaultFile();

    /** Default Stage 1 graph with saved values applied (or plain defaults). */
    static NodeGraph loadStageOne (const juce::File& file, const NodeRegistry& registry = builtinNodeRegistry());

    static bool save (const juce::File& file, const NodeGraph& graph);

    /** Copies params/bypass from `saved` into `target` for nodes with the same id and type. */
    static void mergeValues (NodeGraph& target, const NodeGraph& saved);
};

} // namespace vc
