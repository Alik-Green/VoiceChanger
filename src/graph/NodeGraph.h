#pragma once

#include <juce_core/juce_core.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vc {

class NodeRegistry;

/** One node in the graph data model (no audio state). */
struct NodeSpec
{
    std::string id;
    std::string type;                      // NodeRegistry type id
    std::map<std::string, float> params;   // overrides of parameter defaults
    float x = 0.0f, y = 0.0f;              // editor position (Stage 2 graph editor)
    bool bypassed = false;

    bool operator== (const NodeSpec&) const = default;
};

struct PortRef
{
    std::string node;
    int port = 0;
    bool operator== (const PortRef&) const = default;
};

/** Directed edge fromNode:outN -> toNode:inM. The editor allows one wire per
    input (GraphDocument::connect replaces); graphs from older versions or
    imported JSON may still have several, which the executor sums and
    GraphRules reports as a warning. */
struct Connection
{
    PortRef from, to;
    bool operator== (const Connection&) const = default;
};

/**
    The voice graph data model: nodes + connections. Pure data, message thread
    only. CompiledPlan turns it into something the audio thread can run.

    JSON format (schemaVersion 2; v1 had fixed "in_eq"/"out_eq" nodes, migrated
    by GraphPersistence into voice effects):
      {"schemaVersion":2,
       "nodes":[{"id":"n1","type":"eq","params":{"p1_gain":3},"pos":[x,y],"bypassed":false}],
       "connections":[{"from":"n1:out0","to":"n2:in0"}]}
*/
class NodeGraph
{
public:
    static constexpr int schemaVersion = 2;

    std::vector<NodeSpec> nodes;
    std::vector<Connection> connections;

    NodeSpec& addNode (std::string id, std::string type, float x = 0.0f, float y = 0.0f);
    bool removeNode (const std::string& id);          // also removes its connections
    const NodeSpec* findNode (const std::string& id) const;
    NodeSpec* findNode (const std::string& id);
    int indexOf (const std::string& id) const;

    /** Adds a connection unless it already exists or would create a cycle. */
    bool connect (const std::string& fromNode, int fromPort, const std::string& toNode, int toPort);
    bool disconnect (const Connection& c);

    /** Kahn topological order (indices into `nodes`), or nullopt if there is a cycle. */
    std::optional<std::vector<int>> topologicalOrder() const;
    bool hasCycle() const { return ! topologicalOrder().has_value(); }

    /** Checks ids, types, port ranges and cycles. Empty string = valid. */
    std::string validate (const NodeRegistry& registry) const;

    juce::var toVar() const;
    static std::optional<NodeGraph> fromVar (const juce::var& v, std::string* error = nullptr);
    juce::String toJson() const;
    static std::optional<NodeGraph> fromJson (const juce::String& json, std::string* error = nullptr);

    bool operator== (const NodeGraph&) const = default;

    /** Same node ids/types and the same connections (values and positions ignored). */
    static bool sameStructure (const NodeGraph& a, const NodeGraph& b);

    /** "n1:out0" / "n2:in3" helpers. */
    static std::string formatPort (const PortRef& p, bool output);
    static std::optional<PortRef> parsePort (const std::string& s, bool output);
};

} // namespace vc
