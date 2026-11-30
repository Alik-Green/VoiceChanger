#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <string>
#include <vector>

namespace vc {

/**
    A "voice" is an ordered list of effects on the mic path:

        Mic -> effect 1 -> ... -> effect N -> Mixer(+Soundboard) -> Limiter -> Out

    Every user effect is a normal graph node (the Equalizer included), so the
    same effect types can be placed in custom graphs (Stage 2 Part D). Effect
    ids are "<type>_<n>" (e.g. "eq_1"). Pure data, message thread only.
*/
namespace voice {

/** Builds the full graph for a voice. Effects whose type isn't registered are dropped. */
NodeGraph buildGraph (const std::vector<NodeSpec>& effects, const NodeRegistry& registry = builtinNodeRegistry());

/** The effects on the path from the mic to the mixer, in order (copies, with params). */
std::vector<NodeSpec> effects (const NodeGraph& graph);

/** Every adjustable node (not mic / output / mixer / soundboard / limiter) in
    signal order. For a chain this equals `effects`; it also covers graphs
    with branches. Empty if the graph has a cycle. */
std::vector<NodeSpec> adjustableNodes (const NodeGraph& graph);

/** A fresh "<type>_<n>" id not used in `existing`. */
std::string newEffectId (const std::vector<NodeSpec>& existing, const std::string& type);

/** True for node types offered in the effect catalogue (user effects, incl. "coming soon" ones). */
bool isCatalogueType (const NodeTypeInfo& info);

/** True if `graph` is exactly what buildGraph (effects (graph)) produces (same
    nodes and connections; values and positions ignored), i.e. the Voice view
    can show and edit it. Otherwise it is a custom graph (Graph editor). */
bool isChainGraph (const NodeGraph& graph, const NodeRegistry& registry = builtinNodeRegistry());

/** True if an EQ node has at least one band switched on. */
bool eqHasActiveBands (const NodeSpec& node);

} // namespace voice
} // namespace vc
