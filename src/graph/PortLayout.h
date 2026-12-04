#pragma once

#include "IAudioNode.h"
#include "NodeGraph.h"

#include <string>
#include <vector>

namespace vc {

class NodeRegistry;

struct PortDesc
{
    PortKind kind = PortKind::audio;
    std::string name;   // "" = no label
};

/** A node's ports as the editor and the validator see them. */
struct PortLayout
{
    std::vector<PortDesc> inputs, outputs;
    /** Subgraph Input nodes have an (internal) input the editor doesn't show;
        Subgraph Output nodes likewise an output. */
    bool hideInputs = false, hideOutputs = false;
};

/** Ports of `node` inside `graph` (subgraph instances take theirs from the
    definition; Subgraph Input / Output nodes from their Signal setting).
    Other types are probed once per type and cached. Message thread (the
    cache is guarded, so tests on other threads are fine too). */
PortLayout portLayoutOf (const NodeGraph& graph, const NodeSpec& node, const NodeRegistry& registry);

/** The Subgraph Input ("sub_in") or Output ("sub_out") nodes of a definition
    in port order (top to bottom, then left to right, then id). */
std::vector<const NodeSpec*> subgraphPortNodes (const std::vector<NodeSpec>& nodes, bool inputs);

/** Kind of a Subgraph Input / Output node ("signal" param: 0 audio, 1 trigger, 2 control). */
PortKind subgraphPortKind (const NodeSpec& portNode);
/** Its label: the "name" property, or "In 1" / "Out 2". */
std::string subgraphPortName (const NodeSpec& portNode, int index, bool input);

} // namespace vc
