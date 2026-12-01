#pragma once

#include "NodeGraph.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vc {

/**
    Subgraphs at run time (D24): before compiling, every "subgraph" instance
    is replaced by a copy of its definition's nodes, so the executor, latency
    alignment and the plan-swap logic see one flat graph and need no nesting.

    - Inner node ids become "<instance id>/<inner id>" (nested: "a/b/eq_1"),
      so node state survives edits exactly as for top-level nodes.
    - Subgraph Input / Output nodes stay in as pass-through nodes (zero cost
      for audio: they run in place). A wire into instance input K goes to the
      K-th Subgraph Input node; a wire from instance output K starts at the
      K-th Subgraph Output node.
    - Definitions may use other definitions up to kMaxDepth levels; a
      definition that (indirectly) uses itself is an error.
*/
struct FlattenResult
{
    NodeGraph graph;
    /** Definition id -> id prefixes of its instances in the flat graph
        ("voice_fx/", "a/b/"), in graph order. The first one is the instance
        the editor shows live values for. */
    std::map<std::string, std::vector<std::string>> instances;
};

inline constexpr int kMaxSubgraphDepth = 8;

std::optional<FlattenResult> flattenSubgraphs (const NodeGraph& graph, std::string* error = nullptr);

/** Next free definition id ("sg_1", "sg_2", ...). */
std::string newSubgraphId (const NodeGraph& graph);

} // namespace vc
