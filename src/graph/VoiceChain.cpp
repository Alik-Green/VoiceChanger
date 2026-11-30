#include "VoiceChain.h"

#include "GraphRuntime.h"

#include <algorithm>

namespace vc::voice {

NodeGraph buildGraph (const std::vector<NodeSpec>& fx, const NodeRegistry& registry)
{
    NodeGraph g;
    const bool hasSoundboard = registry.find ("soundboard_source") != nullptr;

    g.addNode (chain::mic, "input", 0, 0);
    std::string previous = chain::mic;
    float x = 160.0f;
    for (const auto& e : fx)
    {
        const auto* info = registry.find (e.type);
        if (info == nullptr || e.id.empty() || g.findNode (e.id) != nullptr)
            continue;
        auto& n = g.addNode (e.id, e.type, x, 0.0f);
        n.params = e.params;
        n.bypassed = e.bypassed;
        g.connect (previous, 0, e.id, 0);
        previous = e.id;
        x += 160.0f;
    }

    g.addNode (chain::mixer, "mixer", x, 0);
    g.connect (previous, 0, chain::mixer, 0);
    if (hasSoundboard)
    {
        g.addNode (chain::soundboard, "soundboard_source", x - 160.0f, 140);
        g.connect (chain::soundboard, 0, chain::mixer, 1);
    }
    g.addNode (chain::limiter, "limiter", x + 160.0f, 0);
    g.addNode (chain::out, "output", x + 320.0f, 0);
    g.connect (chain::mixer, 0, chain::limiter, 0);
    g.connect (chain::limiter, 0, chain::out, 0);
    return g;
}

std::vector<NodeSpec> effects (const NodeGraph& g)
{
    std::vector<NodeSpec> result;
    std::string current = chain::mic;
    for (size_t guard = 0; guard <= g.nodes.size(); ++guard)
    {
        // Single successor of `current` (its output 0).
        const Connection* next = nullptr;
        for (const auto& c : g.connections)
            if (c.from.node == current && c.from.port == 0)
            {
                if (next != nullptr)
                    return result;   // branches: not a simple voice chain
                next = &c;
            }
        if (next == nullptr || next->to.node == chain::mixer)
            break;
        const auto* n = g.findNode (next->to.node);
        if (n == nullptr)
            break;
        result.push_back (*n);
        current = n->id;
    }
    return result;
}

std::string newEffectId (const std::vector<NodeSpec>& existing, const std::string& type)
{
    for (int i = 1;; ++i)
    {
        const auto id = type + "_" + std::to_string (i);
        if (std::none_of (existing.begin(), existing.end(), [&] (const NodeSpec& n) { return n.id == id; }))
            return id;
    }
}

bool isCatalogueType (const NodeTypeInfo& info)
{
    return info.isUserEffect;
}

bool eqHasActiveBands (const NodeSpec& node)
{
    for (const auto& [id, v] : node.params)
        if (id.size() > 3 && id.compare (id.size() - 3, 3, "_on") == 0 && v >= 0.5f)
            return true;
    return false;
}

} // namespace vc::voice
