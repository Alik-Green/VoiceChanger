#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <string>
#include <vector>

namespace vc {

/** One problem found in a user graph. Errors block applying the graph (the
    running voice stays as it is); warnings are shown but allowed. */
struct GraphIssue
{
    enum class Level { error, warning };
    Level level = Level::error;
    std::string message;   // plain language, for the editor's status line
    std::string nodeId;    // node to highlight, "" = whole graph

    bool operator== (const GraphIssue&) const = default;
};

/**
    Rules for graphs the user builds (Graph editor, imported JSON, graph voices,
    graph.json). Pure, message thread.

    Errors: structure (NodeGraph::validate: ids, types, ports, cycles), a node
    type that isn't available in this version (e.g. "Neural Voice (coming
    soon)"), more than kMaxNodes nodes.

    Warnings: no Output; the microphone doesn't reach an Output; an input fed by more
    than one wire (the editor allows one per input; older or imported graphs
    are summed by the engine); a "dry" path carries the
    unprocessed voice to the Output alongside a voice-disguising effect (pitch,
    robot) - allowed (wet/dry blends are legitimate) but made visible, because
    the app never sends the raw voice unless the user asks for it.
*/
struct GraphRules
{
    static constexpr int kMaxNodes = 64;

    static std::vector<GraphIssue> check (const NodeGraph& graph, const NodeRegistry& registry = builtinNodeRegistry());
    static bool hasErrors (const std::vector<GraphIssue>& issues);
    static std::string firstError (const std::vector<GraphIssue>& issues);

    /** A Channel node set to a microphone (an input channel), not to apps. */
    static bool isMicrophone (const NodeSpec& n);

    /** Node types that disguise the voice (a path through one isn't "raw"). */
    static bool disguisesVoice (const std::string& type);
};

} // namespace vc
