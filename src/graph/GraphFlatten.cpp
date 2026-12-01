#include "GraphFlatten.h"

#include "PortLayout.h"

#include <algorithm>

namespace vc {

namespace {

struct Flattener
{
    const NodeGraph& root;
    FlattenResult result;
    std::string error;

    struct Ports
    {
        std::vector<std::string> inputs, outputs;   // flat ids of the sub_in / sub_out nodes
    };

    bool expand (const std::vector<NodeSpec>& nodes, const std::vector<Connection>& connections,
                 const std::string& prefix, std::vector<std::string>& stack)
    {
        std::map<std::string, Ports> instancePorts;
        for (const auto& n : nodes)
        {
            if (n.type != "subgraph")
            {
                auto copy = n;
                copy.id = prefix + n.id;
                result.graph.nodes.push_back (std::move (copy));
                continue;
            }
            const auto defIt = n.props.find ("def");
            const auto* def = defIt != n.props.end() ? root.findSubgraph (defIt->second) : nullptr;
            if (def == nullptr)
            {
                error = "subgraph node '" + n.id + "' has no definition";
                return false;
            }
            if (std::find (stack.begin(), stack.end(), def->id) != stack.end())
            {
                error = "subgraph \"" + def->name + "\" uses itself";
                return false;
            }
            if ((int) stack.size() >= kMaxSubgraphDepth)
            {
                error = "subgraphs are nested more than " + std::to_string (kMaxSubgraphDepth) + " levels deep";
                return false;
            }
            const auto innerPrefix = prefix + n.id + "/";
            result.instances[def->id].push_back (innerPrefix);
            stack.push_back (def->id);
            if (! expand (def->nodes, def->connections, innerPrefix, stack))
                return false;
            stack.pop_back();
            Ports p;
            for (const auto* in : subgraphPortNodes (def->nodes, true))
                p.inputs.push_back (innerPrefix + in->id);
            for (const auto* out : subgraphPortNodes (def->nodes, false))
                p.outputs.push_back (innerPrefix + out->id);
            instancePorts[n.id] = std::move (p);
        }

        for (const auto& c : connections)
        {
            PortRef from { prefix + c.from.node, c.from.port }, to { prefix + c.to.node, c.to.port };
            if (auto it = instancePorts.find (c.from.node); it != instancePorts.end())
            {
                if (c.from.port < 0 || c.from.port >= (int) it->second.outputs.size())
                    continue;   // the definition lost that port: the wire is dropped
                from = { it->second.outputs[(size_t) c.from.port], 0 };
            }
            if (auto it = instancePorts.find (c.to.node); it != instancePorts.end())
            {
                if (c.to.port < 0 || c.to.port >= (int) it->second.inputs.size())
                    continue;
                to = { it->second.inputs[(size_t) c.to.port], 0 };
            }
            result.graph.connections.push_back ({ from, to });
        }
        return true;
    }
};

} // namespace

std::optional<FlattenResult> flattenSubgraphs (const NodeGraph& graph, std::string* error)
{
    Flattener f { graph, {}, {} };
    std::vector<std::string> stack;
    if (! f.expand (graph.nodes, graph.connections, {}, stack))
    {
        if (error != nullptr)
            *error = f.error;
        return std::nullopt;
    }
    return std::move (f.result);
}

std::string newSubgraphId (const NodeGraph& graph)
{
    for (int i = 1;; ++i)
    {
        auto id = "sg_" + std::to_string (i);
        if (graph.findSubgraph (id) == nullptr)
            return id;
    }
}

} // namespace vc
