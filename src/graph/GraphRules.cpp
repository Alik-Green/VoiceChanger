#include "GraphRules.h"

#include <functional>
#include <set>

namespace vc {

bool GraphRules::disguisesVoice (const std::string& type)
{
    return type == "pitch_shift" || type == "robot" || type == "neural_voice";
}

bool GraphRules::hasErrors (const std::vector<GraphIssue>& issues)
{
    for (const auto& i : issues)
        if (i.level == GraphIssue::Level::error)
            return true;
    return false;
}

std::string GraphRules::firstError (const std::vector<GraphIssue>& issues)
{
    for (const auto& i : issues)
        if (i.level == GraphIssue::Level::error)
            return i.message;
    return {};
}

std::vector<GraphIssue> GraphRules::check (const NodeGraph& g, const NodeRegistry& registry)
{
    std::vector<GraphIssue> issues;
    auto error = [&] (std::string msg, std::string node = {})
    { issues.push_back ({ GraphIssue::Level::error, std::move (msg), std::move (node) }); };
    auto warning = [&] (std::string msg, std::string node = {})
    { issues.push_back ({ GraphIssue::Level::warning, std::move (msg), std::move (node) }); };

    if ((int) g.nodes.size() > kMaxNodes)
        error ("Too many nodes (" + std::to_string (g.nodes.size()) + "). The limit is " + std::to_string (kMaxNodes) + ".");

    int outputs = 0, soundboards = 0;
    for (const auto& n : g.nodes)
    {
        const auto* info = registry.find (n.type);
        if (info != nullptr && ! info->available)
            error ("\"" + info->displayName + "\" isn't available in this version.", n.id);
        if (n.type == "output")
            ++outputs;
        if (n.type == "soundboard_source")
            ++soundboards;
    }
    if (outputs == 0)
        error ("Add an Output node: nothing reaches your output device.");
    if (outputs > 1)
        error ("Only one Output node is allowed.");
    if (soundboards > 1)
        error ("Only one Soundboard node is allowed.");

    if (auto structural = g.validate (registry); ! structural.empty())
    {
        error ("Invalid graph: " + structural);
        return issues;   // the reachability checks below need a valid graph
    }
    if (GraphRules::hasErrors (issues))
        return issues;

    // Reachability from the microphone(s) to the output, and whether some
    // mic -> output path avoids every disguising node.
    std::function<void (const std::string&, bool)> walk;
    std::set<std::pair<std::string, bool>> seen;
    bool reaches = false, rawReaches = false, anyDisguise = false;
    for (const auto& n : g.nodes)
        if (disguisesVoice (n.type) && ! n.bypassed)
            anyDisguise = true;

    walk = [&] (const std::string& id, bool raw)
    {
        if (! seen.insert ({ id, raw }).second)
            return;
        const auto* n = g.findNode (id);
        if (n == nullptr)
            return;
        const bool stillRaw = raw && ! (disguisesVoice (n->type) && ! n->bypassed);
        if (n->type == "output")
        {
            reaches = true;
            rawReaches = rawReaches || stillRaw;
            return;
        }
        for (const auto& c : g.connections)
            if (c.from.node == id)
                walk (c.to.node, stillRaw);
    };
    bool hasMic = false;
    for (const auto& n : g.nodes)
        if (n.type == "input")
        {
            hasMic = true;
            walk (n.id, true);
        }

    // One wire per input (the editor enforces it; older / imported graphs can
    // still have several, which the engine sums). Shown, not blocking.
    std::set<std::pair<std::string, int>> fed, reported;
    for (const auto& c : g.connections)
        if (! fed.insert ({ c.to.node, c.to.port }).second && reported.insert ({ c.to.node, c.to.port }).second)
        {
            const auto* n = g.findNode (c.to.node);
            const auto* info = n != nullptr ? registry.find (n->type) : nullptr;
            const std::string name = info != nullptr ? info->displayName : c.to.node;
            warning ("\"" + name + "\" has several wires into one input; they are added together. "
                     "Use an Add or Blend node to mix signals.", c.to.node);
        }

    if (! hasMic || ! reaches)
        warning ("Your voice doesn't reach the Output: only the soundboard (if connected) will be heard.");
    else if (anyDisguise && rawReaches)
        warning ("A dry path sends your unprocessed voice to the Output alongside the effects.");
    return issues;
}

} // namespace vc
