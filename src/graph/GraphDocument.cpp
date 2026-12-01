#include "GraphDocument.h"

#include "VoiceChain.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace vc {

GraphDocument::GraphDocument (const NodeRegistry& r) : registry (r) {}

void GraphDocument::reset (const NodeGraph& g)
{
    doc = g;
    undoStack.clear();
    redoStack.clear();
    gesture = false;
    changed();
}

bool GraphDocument::syncValues (const NodeGraph& live)
{
    bool any = false;
    for (auto& n : doc.nodes)
        if (const auto* l = live.findNode (n.id); l != nullptr && l->type == n.type)
            if (n.params != l->params || n.bypassed != l->bypassed)
            {
                n.params = l->params;
                n.bypassed = l->bypassed;
                any = true;
            }
    if (any)
        changed();
    return any;
}

void GraphDocument::record (std::string name)
{
    if (gesture)
        return;
    undoStack.push_back ({ std::move (name), doc });
    if ((int) undoStack.size() > kMaxUndo)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

std::string GraphDocument::addNode (const std::string& type, float x, float y)
{
    const auto* info = registry.find (type);
    if (info == nullptr || ! info->available || ! info->create)
        return {};
    record ("Add " + info->displayName);
    const auto id = voice::newEffectId (doc.nodes, type);
    doc.addNode (id, type, x, y);
    changed();
    return id;
}

bool GraphDocument::removeNodes (const std::vector<std::string>& ids)
{
    std::vector<std::string> present;
    for (const auto& id : ids)
        if (doc.findNode (id) != nullptr)
            present.push_back (id);
    if (present.empty())
        return false;
    record (present.size() == 1 ? "Delete " + displayName (doc, *doc.findNode (present[0]), registry)
                                : "Delete " + std::to_string (present.size()) + " nodes");
    for (const auto& id : present)
        doc.removeNode (id);
    changed();
    return true;
}

bool GraphDocument::connect (const PortRef& from, const PortRef& to, std::string* why)
{
    auto fail = [&] (std::string msg)
    {
        if (why != nullptr)
            *why = std::move (msg);
        return false;
    };
    const auto* a = doc.findNode (from.node);
    const auto* b = doc.findNode (to.node);
    if (a == nullptr || b == nullptr)
        return fail ("That node no longer exists.");
    if (from.node == to.node)
        return fail ("A node can't feed itself.");
    const Connection c { from, to };
    if (std::find (doc.connections.begin(), doc.connections.end(), c) != doc.connections.end())
        return fail ("Those ports are already connected.");
    // One wire per input: a new wire REPLACES whatever fed that input (to
    // mix several signals the user adds an Add / Blend / Mixer node). The
    // engine can still sum several wires (older or imported graphs), but the
    // editor never creates them.
    auto trial = doc;
    const auto feedsInput = [&] (const Connection& e) { return e.to == to; };
    const bool replacing = std::any_of (trial.connections.begin(), trial.connections.end(), feedsInput);
    trial.connections.erase (std::remove_if (trial.connections.begin(), trial.connections.end(), feedsInput),
                             trial.connections.end());
    if (! trial.connect (from.node, from.port, to.node, to.port))
        return fail ("That connection would create a loop (feedback isn't allowed).");
    if (auto err = trial.validate (registry); ! err.empty())
        return fail ("Can't connect: " + err);
    record (replacing ? "Replace connection" : "Connect");
    doc = std::move (trial);
    changed();
    return true;
}

bool GraphDocument::disconnect (const Connection& c)
{
    const auto it = std::find (doc.connections.begin(), doc.connections.end(), c);
    if (it == doc.connections.end())
        return false;
    record ("Disconnect");
    doc.connections.erase (std::find (doc.connections.begin(), doc.connections.end(), c));
    changed();
    return true;
}

bool GraphDocument::disconnectAll (const std::string& id)
{
    const auto touches = [&] (const Connection& c) { return c.from.node == id || c.to.node == id; };
    if (std::none_of (doc.connections.begin(), doc.connections.end(), touches))
        return false;
    record ("Disconnect all");
    doc.connections.erase (std::remove_if (doc.connections.begin(), doc.connections.end(), touches), doc.connections.end());
    changed();
    return true;
}

bool GraphDocument::setBypassed (const std::string& id, bool bypassed)
{
    auto* n = doc.findNode (id);
    if (n == nullptr || n->bypassed == bypassed)
        return false;
    record (bypassed ? "Switch off" : "Switch on");
    doc.findNode (id)->bypassed = bypassed;
    changed();
    return true;
}

std::vector<std::string> GraphDocument::duplicate (const std::vector<std::string>& ids, float offset)
{
    std::vector<std::string> fresh;
    std::map<std::string, std::string> renamed;
    std::vector<NodeSpec> sources;
    for (const auto& id : ids)
        if (const auto* n = doc.findNode (id))
        {
            const auto* info = registry.find (n->type);
            // Unique by nature: duplicating would only produce a rule error.
            if (info == nullptr || ! info->available || n->type == "output" || n->type == "soundboard_source")
                continue;
            sources.push_back (*n);
        }
    if (sources.empty())
        return fresh;
    record (sources.size() == 1 ? "Duplicate " + displayName (doc, sources[0], registry) : "Duplicate nodes");
    for (const auto& n : sources)
    {
        auto copy = n;
        copy.id = voice::newEffectId (doc.nodes, n.type);
        copy.x += offset;
        copy.y += offset;
        renamed[n.id] = copy.id;
        fresh.push_back (copy.id);
        doc.nodes.push_back (std::move (copy));
    }
    const auto conns = doc.connections;
    for (const auto& c : conns)
        if (renamed.count (c.from.node) != 0 && renamed.count (c.to.node) != 0)
            doc.connect (renamed[c.from.node], c.from.port, renamed[c.to.node], c.to.port);
    changed();
    return fresh;
}

bool GraphDocument::autoArrange (float colW, float rowH)
{
    const auto order = doc.topologicalOrder();
    if (! order || doc.nodes.empty())
        return false;
    std::map<std::string, int> depth;
    for (int idx : *order)
    {
        const auto& id = doc.nodes[(size_t) idx].id;
        int d = 0;
        for (const auto& c : doc.connections)
            if (c.to.node == id && depth.count (c.from.node) != 0)
                d = std::max (d, depth[c.from.node] + 1);
        depth[id] = d;
    }
    std::map<int, int> perColumn, placed;
    for (const auto& [id, d] : depth)
        perColumn[d]++;
    record ("Arrange");
    for (int idx : *order)
    {
        auto& n = doc.nodes[(size_t) idx];
        const int d = depth[n.id];
        const int k = placed[d]++;
        n.x = colW * (float) d;
        n.y = rowH * ((float) k - (float) (perColumn[d] - 1) * 0.5f);
    }
    changed();
    return true;
}

bool GraphDocument::moveNodes (const std::map<std::string, std::pair<float, float>>& positions)
{
    bool any = false;
    for (const auto& [id, p] : positions)
        if (const auto* n = doc.findNode (id); n != nullptr && (n->x != p.first || n->y != p.second))
            any = true;
    if (! any)
        return false;
    record ("Move");
    for (const auto& [id, p] : positions)
        if (auto* n = doc.findNode (id))
        {
            n->x = std::isfinite (p.first) ? p.first : 0.0f;
            n->y = std::isfinite (p.second) ? p.second : 0.0f;
        }
    changed();
    return true;
}

void GraphDocument::beginGesture (const std::string& name)
{
    if (gesture)
        return;
    gestureStart = { name, doc };
    gesture = true;
}

void GraphDocument::endGesture()
{
    if (! gesture)
        return;
    gesture = false;
    if (! (gestureStart.before == doc))
    {
        undoStack.push_back (std::move (gestureStart));
        if ((int) undoStack.size() > kMaxUndo)
            undoStack.erase (undoStack.begin());
        redoStack.clear();
    }
    gestureStart = {};
}

bool GraphDocument::importJson (const std::string& json, std::string* error)
{
    auto fail = [&] (std::string msg)
    {
        if (error != nullptr)
            *error = std::move (msg);
        return false;
    };
    auto g = NodeGraph::fromJson (juce::String (json));
    if (! g)
        return fail ("This isn't a VoiceChanger graph file (or it was made by a newer version).");
    if (g->nodes.empty())
        return fail ("The file contains no nodes.");
    if (auto err = g->validate (registry); ! err.empty())
        return fail ("The graph can't be used: " + err);
    for (const auto& n : g->nodes)
        if (const auto* info = registry.find (n.type); info == nullptr || ! info->available)
            return fail ("The graph uses \"" + n.type + "\", which isn't available in this version.");
    record ("Import");
    doc = std::move (*g);
    changed();
    return true;
}

bool GraphDocument::undo()
{
    if (gesture || undoStack.empty())
        return false;
    auto step = std::move (undoStack.back());
    undoStack.pop_back();
    redoStack.push_back ({ step.name, doc });
    doc = std::move (step.before);
    changed();
    return true;
}

bool GraphDocument::redo()
{
    if (gesture || redoStack.empty())
        return false;
    auto step = std::move (redoStack.back());
    redoStack.pop_back();
    undoStack.push_back ({ step.name, doc });
    doc = std::move (step.before);
    changed();
    return true;
}

std::string GraphDocument::displayName (const NodeGraph& g, const NodeSpec& n, const NodeRegistry& registry)
{
    const auto* info = registry.find (n.type);
    std::string name = info != nullptr ? info->displayName : n.type;
    if (n.type == "soundboard_source")
        name = "Soundboard";
    else if (n.type == "input")
        name = "Microphone";
    int sameType = 0, index = 0;
    for (const auto& other : g.nodes)
        if (other.type == n.type)
        {
            ++sameType;
            if (other.id == n.id)
                index = sameType;
        }
    return sameType > 1 ? name + " " + std::to_string (index) : name;
}

std::string GraphDocument::inputPortName (const std::string& type, int port)
{
    if (type == "mixer")
        return port == 0 ? "Voice" : "Soundboard";
    if (type == "add" || type == "blend")
        return port == 0 ? "A" : "B";
    return {};
}

} // namespace vc
