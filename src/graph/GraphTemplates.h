#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <string>
#include <vector>

namespace vc {

/** A ready-made graph to start from in the Graph editor ("New from template"). */
struct GraphTemplate
{
    std::string id;
    std::string name;
    std::string description;
    NodeGraph graph;
};

/**
    Built-in templates. Each one passes GraphRules without errors and uses the
    standard fixed node ids (mic, mixer, sb, limiter, out) so mixer / limiter
    values carry over. Parameter values are estimates (like the starter voices).

      chain        Simple chain: Mic -> Mixer (+ Soundboard) -> Limiter -> Out
      harmony      Dry voice + a fifth above, blended (dry path auto-aligned)
      monster      Two pitch shifts (-5 and -12 st) summed: thick, low voice
      robot_blend  Robot and a slightly lowered voice, blended
      slapback     Voice + a 90 ms slapback copy (Time offset)
      reverb_send  Dry voice + 100 % wet reverb, blended
*/
const std::vector<GraphTemplate>& graphTemplates (const NodeRegistry& registry = builtinNodeRegistry());
/** The Graph editor's "New > Clear" graph: just Microphone -> Output (ids
    mic / out). Passes GraphRules without errors. */
NodeGraph blankGraph();

const GraphTemplate* findGraphTemplate (const std::string& id, const NodeRegistry& registry = builtinNodeRegistry());

} // namespace vc
