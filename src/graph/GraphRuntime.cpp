#include "GraphRuntime.h"

namespace vc {

GraphRuntime::GraphRuntime (const NodeRegistry& r, NodeContext ctx) : registry (r), context (ctx) {}

void GraphRuntime::prepare (double sr, int maxBlockSize)
{
    sampleRate = sr;
    maxBlock = std::max (1, maxBlockSize);
    prepared = true;
    for (auto& [id, node] : instances)
        node->prepare (sampleRate, maxBlock);

    // Buffers are sized by block size, so a new plan is needed.
    if (! graph.nodes.empty())
    {
        std::string error;
        if (auto plan = CompiledPlan::compile (graph, instances, maxBlock, &error))
            engine.installWhileStopped (std::move (plan));
    }
}

std::string GraphRuntime::setGraph (const NodeGraph& newGraph)
{
    if (auto err = newGraph.validate (registry); ! err.empty())
        return err;

    std::map<std::string, std::shared_ptr<IAudioNode>> next;
    for (const auto& spec : newGraph.nodes)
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
        for (const auto& d : node->getParameterDescriptors())
        {
            auto p = spec.params.find (d.id);
            node->setParameter (d.id, p != spec.params.end() ? p->second : d.defaultValue);
        }
        node->setBypassed (spec.bypassed);

        if (! reuse && prepared)
            node->prepare (sampleRate, maxBlock); // not yet visible to the audio thread
        next[spec.id] = std::move (node);
    }

    std::string error;
    auto plan = CompiledPlan::compile (newGraph, next, maxBlock, &error);
    if (plan == nullptr)
        return error;

    graph = newGraph;
    instances = std::move (next);   // old nodes stay alive inside the old plan until it is retired
    engine.submit (std::move (plan));
    return {};
}

std::shared_ptr<IAudioNode> GraphRuntime::getNode (const std::string& id) const
{
    auto it = instances.find (id);
    return it == instances.end() ? nullptr : it->second;
}

NodeGraph GraphRuntime::snapshotGraph() const
{
    NodeGraph g = graph;
    for (auto& spec : g.nodes)
    {
        if (auto node = getNode (spec.id))
        {
            spec.params.clear();
            for (const auto& d : node->getParameterDescriptors())
            {
                const float v = node->getParameter (d.id);
                if (v != d.defaultValue)
                    spec.params[d.id] = v;
            }
            spec.bypassed = node->isBypassed();
        }
    }
    return g;
}

int GraphRuntime::getLatencySamples() const noexcept
{
    const auto* plan = engine.getLatestPlan();
    return plan != nullptr ? plan->computeLatencySamples() : 0;
}

NodeGraph buildStageOneGraph (const NodeRegistry& registry)
{
    NodeGraph g;
    const bool hasEffect = registry.find ("pitch_shift") != nullptr;
    const bool hasSoundboard = registry.find ("soundboard_source") != nullptr;

    g.addNode (chain::mic, "input", 0, 0);
    g.addNode (chain::inEq, "eq", 160, 0);
    if (hasEffect)
        g.addNode (chain::effect, "pitch_shift", 320, 0).bypassed = true;
    g.addNode (chain::mixer, "mixer", 480, 0);
    if (hasSoundboard)
        g.addNode (chain::soundboard, "soundboard_source", 320, 140);
    g.addNode (chain::outEq, "eq", 640, 0);
    g.addNode (chain::limiter, "limiter", 800, 0);
    g.addNode (chain::out, "output", 960, 0);

    if (hasEffect)
    {
        g.connect (chain::mic, 0, chain::inEq, 0);
        g.connect (chain::inEq, 0, chain::effect, 0);
        g.connect (chain::effect, 0, chain::mixer, 0);
    }
    else
    {
        g.connect (chain::mic, 0, chain::inEq, 0);
        g.connect (chain::inEq, 0, chain::mixer, 0);
    }
    if (hasSoundboard)
        g.connect (chain::soundboard, 0, chain::mixer, 1);
    g.connect (chain::mixer, 0, chain::outEq, 0);
    g.connect (chain::outEq, 0, chain::limiter, 0);
    g.connect (chain::limiter, 0, chain::out, 0);
    return g;
}

} // namespace vc
