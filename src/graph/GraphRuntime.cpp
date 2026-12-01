#include "GraphRuntime.h"
#include "GraphFlatten.h"
#include "VoiceChain.h"

#include <algorithm>
#include <cmath>

namespace vc {

GraphRuntime::GraphRuntime (const NodeRegistry& r, NodeContext ctx) : registry (r), context (ctx) {}

bool GraphRuntime::sameStructure (const NodeGraph& a, const NodeGraph& b)
{
    return NodeGraph::sameStructure (a, b);
}

void GraphRuntime::prepare (double sr, int maxBlockSize)
{
    sampleRate = sr;
    engine.setSwapFadeSamples ((int) std::lround (sr * 0.003));
    maxBlock = std::max (1, maxBlockSize);
    prepared = true;
    for (auto& [id, node] : instances)
        node->prepare (sampleRate, maxBlock);

    // Buffers are sized by block size, so a new plan is needed.
    if (! graph.nodes.empty())
    {
        std::string error;
        if (auto plan = CompiledPlan::compile (flat, instances, maxBlock, &error))
            engine.installWhileStopped (std::move (plan));
    }
}

namespace {
void applyValues (IAudioNode& node, const NodeSpec& spec)
{
    for (const auto& d : node.getParameterDescriptors())
    {
        auto p = spec.params.find (d.id);
        node.setParameter (d.id, p != spec.params.end() ? p->second : d.defaultValue);
    }
    for (const auto& id : node.getTextPropertyIds())
    {
        auto p = spec.props.find (id);
        const std::string value = p != spec.props.end() ? p->second : std::string();
        if (node.getTextProperty (id) != value)
            node.setTextProperty (id, value);
    }
    node.setBypassed (spec.bypassed);
}
} // namespace

std::string GraphRuntime::setGraph (const NodeGraph& newGraph)
{
    if (auto err = newGraph.validate (registry); ! err.empty())
        return err;
    std::string flattenError;
    auto flattened = flattenSubgraphs (newGraph, &flattenError);
    if (! flattened)
        return flattenError;
    const NodeGraph& newFlat = flattened->graph;
    if (! newGraph.subgraphs.empty())
        if (auto err = newFlat.validate (registry, true); ! err.empty())
            return err;

    // Same nodes and wires (only values / positions differ): update in place,
    // no new plan, no swap fade.
    if (prepared || ! flat.nodes.empty())
        if (sameStructure (flat, newFlat) && engine.getLatestPlan() != nullptr)
        {
            for (const auto& spec : newFlat.nodes)
                if (auto node = getNode (spec.id))
                    applyValues (*node, spec);
            graph = newGraph;
            flat = newFlat;
            subgraphInstances = std::move (flattened->instances);
            return {};
        }

    std::map<std::string, std::shared_ptr<IAudioNode>> next;
    for (const auto& spec : newFlat.nodes)
    {
        std::shared_ptr<IAudioNode> node;
        const bool reuse = [&]
        {
            auto it = instances.find (spec.id);
            if (it == instances.end() || spec.type != it->second->getTypeId())
                return false;
            node = it->second;
            return true;
        }();

        if (! reuse)
        {
            node = registry.create (spec.type, context);
            if (node == nullptr)
                return "cannot create node type '" + spec.type + "'";
        }

        // The graph is authoritative: (re)apply params. Parameter writes are
        // atomic, so this is safe on a live node. Callers editing the running
        // graph should start from snapshotGraph() so live tweaks are kept.
        applyValues (*node, spec);

        if (! reuse && prepared)
            node->prepare (sampleRate, maxBlock); // not yet visible to the audio thread
        next[spec.id] = std::move (node);
    }

    std::string error;
    auto plan = CompiledPlan::compile (newFlat, next, maxBlock, &error);
    if (plan == nullptr)
        return error;

    // Tell nodes which outputs are wired (Play Sound sends its sound to its
    // port only when something listens, else to the soundboard mix).
    for (const auto& spec : newFlat.nodes)
    {
        std::uint32_t mask = 0;
        for (const auto& c : newFlat.connections)
            if (c.from.node == spec.id && c.from.port >= 0 && c.from.port < 32)
                mask |= 1u << c.from.port;
        next[spec.id]->setConnectedOutputs (mask);
    }

    graph = newGraph;
    flat = newFlat;
    subgraphInstances = std::move (flattened->instances);
    instances = std::move (next);   // old nodes stay alive inside the old plan until it is retired
    engine.submit (std::move (plan));
    return {};
}

void GraphRuntime::syncSubgraphInstances()
{
    for (const auto& [def, prefixes] : subgraphInstances)
    {
        if (prefixes.size() < 2)
            continue;
        const auto* d = graph.findSubgraph (def);
        if (d == nullptr)
            continue;
        for (const auto& inner : d->nodes)
        {
            auto first = getNode (prefixes[0] + inner.id);
            if (first == nullptr)
                continue;
            for (size_t i = 1; i < prefixes.size(); ++i)
                if (auto other = getNode (prefixes[i] + inner.id); other != nullptr && other != first)
                {
                    for (const auto& desc : first->getParameterDescriptors())
                    {
                        const float v = first->getParameter (desc.id);
                        if (other->getParameter (desc.id) != v)
                            other->setParameter (desc.id, v);
                    }
                    for (const auto& id : first->getTextPropertyIds())
                        if (auto v = first->getTextProperty (id); other->getTextProperty (id) != v)
                            other->setTextProperty (id, v);
                    other->setBypassed (first->isBypassed());
                }
        }
    }
}

std::string GraphRuntime::firstInstancePrefix (const std::string& defId) const
{
    auto it = subgraphInstances.find (defId);
    return it == subgraphInstances.end() || it->second.empty() ? std::string() : it->second.front();
}

std::shared_ptr<IAudioNode> GraphRuntime::getNode (const std::string& id) const
{
    auto it = instances.find (id);
    return it == instances.end() ? nullptr : it->second;
}

NodeGraph GraphRuntime::snapshotGraph() const
{
    NodeGraph g = graph;
    auto capture = [this] (NodeSpec& spec, const std::string& liveId)
    {
        auto node = getNode (liveId);
        if (node == nullptr || spec.type != node->getTypeId())
            return;
        spec.params.clear();
        for (const auto& d : node->getParameterDescriptors())
        {
            const float v = node->getParameter (d.id);
            if (v != d.defaultValue)
                spec.params[d.id] = v;
        }
        for (const auto& id : node->getTextPropertyIds())
        {
            auto v = node->getTextProperty (id);
            if (v.empty())
                spec.props.erase (id);
            else
                spec.props[id] = std::move (v);
        }
        spec.bypassed = node->isBypassed();
    };
    for (auto& spec : g.nodes)
        capture (spec, spec.id);
    // Definitions: the values of their first instance (all instances share them).
    for (auto& def : g.subgraphs)
        if (const auto prefix = firstInstancePrefix (def.id); ! prefix.empty())
            for (auto& spec : def.nodes)
                capture (spec, prefix + spec.id);
    return g;
}

int GraphRuntime::getLatencySamples() const noexcept
{
    const auto* plan = engine.getLatestPlan();
    return plan != nullptr ? plan->computeLatencySamples() : 0;
}

NodeGraph buildStageOneGraph (const NodeRegistry& registry)
{
    return voice::buildGraph ({}, registry);
}

} // namespace vc
