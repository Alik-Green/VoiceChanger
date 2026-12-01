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

    /** What the engine runs at launch. */
    struct LiveGraph
    {
        NodeGraph graph;
        bool custom = false;     // not a simple chain: edit it in the Graph editor
        bool failSafe = false;   // the saved voice couldn't be used: mic disconnected
        std::string problem;     // why (failSafe only), plain language
    };

    /** The saved voice: a chain (normalised, values merged), a custom graph
        (must pass GraphRules), or - if the file is unreadable, from a newer
        version, or uses an effect this version doesn't have - the FAIL-SAFE
        graph. Never falls back to the unprocessed mic: a missing pitch shifter
        must not reveal the user's real voice. No file = the default chain. */
    static LiveGraph loadLive (const juce::File& file, const NodeRegistry& registry = builtinNodeRegistry());

    /** Default chain with the mic DISCONNECTED (the soundboard still plays);
        mixer / limiter values from `saved` when given. */
    static NodeGraph failSafeGraph (const NodeGraph* saved, const NodeRegistry& registry = builtinNodeRegistry());

    static bool save (const juce::File& file, const NodeGraph& graph);

    /** Copies params/bypass from `saved` into `target` for nodes with the same id and type. */
    static void mergeValues (NodeGraph& target, const NodeGraph& saved);
};

/** 0.3.0 (D22): the Delay's "Repeats" (feedback) default changed from 35 %
    to 0 (one echo). Files written by older versions stored the old default
    on every Delay, so a Delay whose repeats are exactly 35 % is reset to 0
    (anywhere in `v`: graph nodes, voice effects, graph voices). */
void resetLegacyDelayRepeats (juce::var& v);

} // namespace vc
