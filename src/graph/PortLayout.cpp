#include "PortLayout.h"

#include "NodeRegistry.h"

#include <algorithm>
#include <map>
#include <mutex>

namespace vc {

std::vector<const NodeSpec*> subgraphPortNodes (const std::vector<NodeSpec>& nodes, bool inputs)
{
    std::vector<const NodeSpec*> out;
    for (const auto& n : nodes)
        if (n.type == (inputs ? "sub_in" : "sub_out"))
            out.push_back (&n);
    std::stable_sort (out.begin(), out.end(), [] (const NodeSpec* a, const NodeSpec* b)
    {
        if (a->y != b->y) return a->y < b->y;
        if (a->x != b->x) return a->x < b->x;
        return a->id < b->id;
    });
    return out;
}

PortKind subgraphPortKind (const NodeSpec& n)
{
    const auto it = n.params.find ("signal");
    const float v = it != n.params.end() ? it->second : 0.0f;
    return v >= 1.5f ? PortKind::control : v >= 0.5f ? PortKind::event : PortKind::audio;
}

std::string subgraphPortName (const NodeSpec& n, int index, bool input)
{
    const auto it = n.props.find ("name");
    if (it != n.props.end() && ! it->second.empty())
        return it->second;
    return (input ? "In " : "Out ") + std::to_string (index + 1);
}

PortLayout portLayoutOf (const NodeGraph& graph, const NodeSpec& node, const NodeRegistry& registry)
{
    PortLayout l;
    if (node.type == "subgraph")
    {
        const auto def = node.props.find ("def");
        if (const auto* d = def != node.props.end() ? graph.findSubgraph (def->second) : nullptr)
        {
            int i = 0;
            for (const auto* p : subgraphPortNodes (d->nodes, true))
                l.inputs.push_back ({ subgraphPortKind (*p), subgraphPortName (*p, i++, true) });
            i = 0;
            for (const auto* p : subgraphPortNodes (d->nodes, false))
                l.outputs.push_back ({ subgraphPortKind (*p), subgraphPortName (*p, i++, false) });
        }
        return l;
    }
    if (node.type == "sub_in" || node.type == "sub_out")
    {
        const auto k = subgraphPortKind (node);
        l.inputs.push_back ({ k, {} });
        l.outputs.push_back ({ k, {} });
        l.hideInputs = node.type == "sub_in";
        l.hideOutputs = node.type == "sub_out";
        return l;
    }

    static std::mutex lock;
    static std::map<std::pair<const void*, std::string>, PortLayout> cache;
    std::lock_guard<std::mutex> g (lock);
    const auto key = std::make_pair ((const void*) &registry, node.type);
    if (auto it = cache.find (key); it != cache.end())
        return it->second;
    if (const auto* info = registry.find (node.type); info != nullptr && info->create)
        if (auto probe = info->create (NodeContext {}))
        {
            for (int i = 0; i < probe->getNumInputPorts(); ++i)
                l.inputs.push_back ({ probe->getInputPortKind (i), probe->getInputPortName (i) });
            for (int i = 0; i < probe->getNumOutputPorts(); ++i)
                l.outputs.push_back ({ probe->getOutputPortKind (i), probe->getOutputPortName (i) });
        }
    cache.emplace (key, l);
    return l;
}

} // namespace vc
