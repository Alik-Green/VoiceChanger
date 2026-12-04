#include "GraphDocument.h"

#include "GraphMain.h"

#include "GraphFlatten.h"
#include "PortLayout.h"
#include "SharedBlock.h"
#include "VoiceChain.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace vc {

GraphDocument::GraphDocument (const NodeRegistry& r) : registry (r) {}

void GraphDocument::reset (const NodeGraph& g)
{
    root = g;
    undoStack.clear();
    redoStack.clear();
    gesture = false;
    rebuildView();
    ++revision;
}

void GraphDocument::changed()
{
    if (scope.empty())
    {
        root = doc;
    }
    else
    {
        root.subgraphs = doc.subgraphs;   // new definitions made inside this one
        if (auto* def = root.findSubgraph (scope.back()))
        {
            def->nodes = doc.nodes;
            def->connections = doc.connections;
        }
        doc.subgraphs = root.subgraphs;
    }
    ++revision;
}

void GraphDocument::rebuildView()
{
    while (! scope.empty() && root.findSubgraph (scope.back()) == nullptr)
        scope.pop_back();
    doc = scope.empty() ? root : root.subgraphView (*root.findSubgraph (scope.back()));
}

bool GraphDocument::syncValues (const NodeGraph& live)
{
    bool any = false;
    auto sync = [&any] (std::vector<NodeSpec>& nodes, const std::vector<NodeSpec>& liveNodes)
    {
        for (auto& n : nodes)
            for (const auto& l : liveNodes)
                if (l.id == n.id && l.type == n.type && (n.params != l.params || n.bypassed != l.bypassed))
                {
                    n.params = l.params;
                    n.bypassed = l.bypassed;
                    any = true;
                }
    };
    sync (root.nodes, live.nodes);
    for (auto& d : root.subgraphs)
        if (const auto* l = live.findSubgraph (d.id))
            sync (d.nodes, l->nodes);
    if (any)
    {
        rebuildView();
        ++revision;
    }
    return any;
}

void GraphDocument::record (std::string name)
{
    if (gesture)
        return;
    undoStack.push_back ({ std::move (name), root });
    if ((int) undoStack.size() > kMaxUndo)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

std::string GraphDocument::addNode (const std::string& type, float x, float y)
{
    const auto* info = registry.find (type);
    if (info == nullptr || ! info->available || ! info->create)
        return {};
    const bool port = type == "sub_in" || type == "sub_out";
    if ((type == "output" && inSubgraph()) || (port && ! inSubgraph()) || type == "subgraph")
        return {};   // outputs live in the main graph (D38); ports only inside a subgraph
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
        if (const auto* n = doc.findNode (id); n != nullptr)
            if (! (n->type == "input" && maingraph::sourceOf (*n) == kSoundboardSourceId && ! inSubgraph()))   // D41: fixed input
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
    // An Output adds up every wire into it (D38): several channels can play
    // on one output without an Add node.
    const bool sums = b->type == "output";
    const auto feedsInput = [&] (const Connection& e) { return e.to == to && ! sums; };
    const bool replacing = std::any_of (trial.connections.begin(), trial.connections.end(), feedsInput);
    trial.connections.erase (std::remove_if (trial.connections.begin(), trial.connections.end(), feedsInput),
                             trial.connections.end());
    if (! trial.connect (from.node, from.port, to.node, to.port))
        return fail ("That connection would create a loop (feedback isn't allowed).");
    if (auto err = validateView (trial); ! err.empty())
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
            if (info == nullptr || ! info->available || (n->type == "output" && inSubgraph()))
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
    gestureStart = { name, root };
    gesture = true;
}

void GraphDocument::endGesture()
{
    if (! gesture)
        return;
    gesture = false;
    if (! (gestureStart.before == root))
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
    scope.clear();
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
    redoStack.push_back ({ step.name, root });
    root = std::move (step.before);
    rebuildView();
    ++revision;
    return true;
}

bool GraphDocument::redo()
{
    if (gesture || redoStack.empty())
        return false;
    auto step = std::move (redoStack.back());
    redoStack.pop_back();
    undoStack.push_back ({ step.name, root });
    root = std::move (step.before);
    rebuildView();
    ++revision;
    return true;
}

//==============================================================================
int GraphDocument::countInstances (const std::string& defId) const
{
    int n = 0;
    auto count = [&] (const std::vector<NodeSpec>& nodes)
    {
        for (const auto& node : nodes)
            if (node.type == "subgraph")
                if (auto it = node.props.find ("def"); it != node.props.end() && it->second == defId)
                    ++n;
    };
    count (root.nodes);
    for (const auto& d : root.subgraphs)
        count (d.nodes);
    return n;
}

std::string GraphDocument::collapseToSubgraph (const std::vector<std::string>& ids, const std::string& name, std::string* why)
{
    auto fail = [&] (std::string msg)
    {
        if (why != nullptr)
            *why = std::move (msg);
        return std::string();
    };
    std::set<std::string> sel;
    for (const auto& id : ids)
        if (const auto* n = doc.findNode (id))
            if (n->type != "input" && n->type != "output" && n->type != "sub_in" && n->type != "sub_out")
                sel.insert (id);   // channels and outputs stay outside: their wires become the subgraph's ports
    if (sel.empty())
        return fail ("Select the nodes to put in the subgraph (channel and output nodes stay outside).");

    SubgraphDef def;
    def.id = newSubgraphId (root);
    def.name = name.empty() ? "Subgraph " + def.id.substr (3) : name;
    float minX = 1.0e9f, maxX = -1.0e9f, sumX = 0.0f, sumY = 0.0f, minY = 1.0e9f;
    for (const auto& n : doc.nodes)
        if (sel.count (n.id) != 0)
        {
            def.nodes.push_back (n);
            minX = std::min (minX, n.x);
            maxX = std::max (maxX, n.x);
            minY = std::min (minY, n.y);
            sumX += n.x;
            sumY += n.y;
        }
    const float cx = sumX / (float) sel.size(), cy = sumY / (float) sel.size();

    // Wires crossing the selection, grouped by their source port.
    auto yOf = [this] (const std::string& id) { const auto* n = doc.findNode (id); return n != nullptr ? n->y : 0.0f; };
    std::vector<PortRef> inSources, outSources;
    for (const auto& c : doc.connections)
    {
        const bool fromIn = sel.count (c.from.node) != 0, toIn = sel.count (c.to.node) != 0;
        auto& list = fromIn && ! toIn ? outSources : inSources;
        if (fromIn == toIn)
            continue;
        if (std::find (list.begin(), list.end(), c.from) == list.end())
            list.push_back (c.from);
    }
    // Port order = top to bottom of the sources (and so of the port nodes).
    auto byY = [&] (const PortRef& a, const PortRef& b)
    { return yOf (a.node) != yOf (b.node) ? yOf (a.node) < yOf (b.node) : a.port < b.port; };
    std::stable_sort (inSources.begin(), inSources.end(), byY);
    std::stable_sort (outSources.begin(), outSources.end(), byY);

    auto kindOf = [this] (const PortRef& p)
    {
        const auto* n = doc.findNode (p.node);
        const auto layout = portLayoutOf (doc, *n, registry);
        return p.port < (int) layout.outputs.size() ? layout.outputs[(size_t) p.port].kind : PortKind::audio;
    };
    std::vector<std::string> inIds, outIds;
    for (size_t k = 0; k < inSources.size(); ++k)
    {
        auto& port = def.nodes.emplace_back();
        port.id = voice::newEffectId (def.nodes, "sub_in");
        port.type = "sub_in";
        port.x = minX - 200.0f;
        port.y = minY + 110.0f * (float) k;
        if (const auto kind = kindOf (inSources[k]); kind != PortKind::audio)
            port.params["signal"] = kind == PortKind::control ? 2.0f : 1.0f;
        if (const auto* src = doc.findNode (inSources[k].node))
            port.props["name"] = displayName (doc, *src, registry);
        inIds.push_back (port.id);
    }
    for (size_t k = 0; k < outSources.size(); ++k)
    {
        auto& port = def.nodes.emplace_back();
        port.id = voice::newEffectId (def.nodes, "sub_out");
        port.type = "sub_out";
        port.x = maxX + 200.0f;
        port.y = minY + 110.0f * (float) k;
        if (const auto kind = kindOf (outSources[k]); kind != PortKind::audio)
            port.params["signal"] = kind == PortKind::control ? 2.0f : 1.0f;
        outIds.push_back (port.id);
    }

    auto trial = doc;
    const auto instanceId = voice::newEffectId (trial.nodes, "subgraph");
    std::vector<Connection> outside;
    for (const auto& c : doc.connections)
    {
        const bool fromIn = sel.count (c.from.node) != 0, toIn = sel.count (c.to.node) != 0;
        if (fromIn && toIn)
        {
            def.connections.push_back (c);
        }
        else if (! fromIn && toIn)
        {
            const int k = (int) (std::find (inSources.begin(), inSources.end(), c.from) - inSources.begin());
            def.connections.push_back ({ { inIds[(size_t) k], 0 }, c.to });
            const Connection e { c.from, { instanceId, k } };
            if (std::find (outside.begin(), outside.end(), e) == outside.end())
                outside.push_back (e);
        }
        else if (fromIn && ! toIn)
        {
            const int k = (int) (std::find (outSources.begin(), outSources.end(), c.from) - outSources.begin());
            const Connection inner { c.from, { outIds[(size_t) k], 0 } };
            if (std::find (def.connections.begin(), def.connections.end(), inner) == def.connections.end())
                def.connections.push_back (inner);
            outside.push_back ({ { instanceId, k }, c.to });
        }
    }
    for (const auto& id : sel)
        trial.removeNode (id);
    trial.subgraphs.push_back (def);
    auto& inst = trial.addNode (instanceId, "subgraph", cx, cy);
    inst.props["def"] = def.id;
    for (const auto& c : outside)
        trial.connections.push_back (c);
    if (auto err = validateView (trial); ! err.empty())
        return fail ("Can't make a subgraph from these nodes: " + err);
    record ("Make subgraph");
    doc = std::move (trial);
    changed();
    return instanceId;
}

bool GraphDocument::expandSubgraph (const std::string& instanceId)
{
    const auto* inst = doc.findNode (instanceId);
    if (inst == nullptr || inst->type != "subgraph")
        return false;
    const auto defIt = inst->props.find ("def");
    const auto* def = defIt != inst->props.end() ? doc.findSubgraph (defIt->second) : nullptr;
    if (def == nullptr)
        return false;
    const auto defCopy = *def;
    const float ix = inst->x, iy = inst->y;

    auto trial = doc;
    const auto ins = subgraphPortNodes (defCopy.nodes, true);
    const auto outs = subgraphPortNodes (defCopy.nodes, false);
    auto portIndex = [] (const std::vector<const NodeSpec*>& list, const std::string& id)
    {
        for (size_t k = 0; k < list.size(); ++k)
            if (list[k]->id == id)
                return (int) k;
        return -1;
    };

    float sx = 0.0f, sy = 0.0f;
    int count = 0;
    for (const auto& n : defCopy.nodes)
        if (n.type != "sub_in" && n.type != "sub_out")
        {
            sx += n.x;
            sy += n.y;
            ++count;
        }
    const float ox = count > 0 ? ix - sx / (float) count : ix, oy = count > 0 ? iy - sy / (float) count : iy;
    std::map<std::string, std::string> renamed;
    for (const auto& n : defCopy.nodes)
        if (n.type != "sub_in" && n.type != "sub_out")
        {
            auto copy = n;
            copy.id = voice::newEffectId (trial.nodes, n.type);
            copy.x += ox;
            copy.y += oy;
            renamed[n.id] = copy.id;
            trial.nodes.push_back (std::move (copy));
        }

    // Sources feeding each instance input / targets of each instance output.
    std::map<int, std::vector<PortRef>> feeds, targets;
    for (const auto& c : doc.connections)
    {
        if (c.to.node == instanceId)
            feeds[c.to.port].push_back (c.from);
        if (c.from.node == instanceId)
            targets[c.from.port].push_back (c.to);
    }
    // What each inner source becomes outside (a renamed node, or - for a
    // Subgraph Input - whatever fed that instance input).
    auto sourcesOf = [&] (const PortRef& inner) -> std::vector<PortRef>
    {
        if (const int k = portIndex (ins, inner.node); k >= 0)
            return feeds[k];
        if (auto it = renamed.find (inner.node); it != renamed.end())
            return { { it->second, inner.port } };
        return {};
    };
    std::vector<Connection> add;
    for (const auto& c : defCopy.connections)
    {
        const auto from = sourcesOf (c.from);
        if (const int k = portIndex (outs, c.to.node); k >= 0)
        {
            for (const auto& f : from)
                for (const auto& t : targets[k])
                    add.push_back ({ f, t });
        }
        else if (auto it = renamed.find (c.to.node); it != renamed.end())
        {
            for (const auto& f : from)
                add.push_back ({ f, { it->second, c.to.port } });
        }
    }
    trial.removeNode (instanceId);
    for (const auto& c : add)
        if (std::find (trial.connections.begin(), trial.connections.end(), c) == trial.connections.end())
            trial.connections.push_back (c);

    // Drop the definition if this was its last use.
    int uses = 0;
    for (const auto& n : trial.nodes)
        if (n.type == "subgraph" && n.props.count ("def") != 0 && n.props.at ("def") == defCopy.id)
            ++uses;
    for (const auto& d : trial.subgraphs)
        if (! scope.empty() && d.id == scope.back())
            continue;   // its nodes are `trial.nodes` (counted above)
        else
            for (const auto& n : d.nodes)
                if (n.type == "subgraph" && n.props.count ("def") != 0 && n.props.at ("def") == defCopy.id)
                    ++uses;
    if (uses == 0 && std::find (scope.begin(), scope.end(), defCopy.id) == scope.end())
        trial.subgraphs.erase (std::remove_if (trial.subgraphs.begin(), trial.subgraphs.end(),
                                               [&] (const SubgraphDef& d) { return d.id == defCopy.id; }),
                               trial.subgraphs.end());
    if (! validateView (trial).empty())
        return false;
    record ("Expand " + defCopy.name);
    doc = std::move (trial);
    changed();
    return true;
}

std::string GraphDocument::addSubgraphInstance (const std::string& defId, float x, float y, std::string* why)
{
    const auto* def = doc.findSubgraph (defId);
    if (def == nullptr)
    {
        if (why != nullptr)
            *why = "That subgraph no longer exists.";
        return {};
    }
    auto trial = doc;
    const auto id = voice::newEffectId (trial.nodes, "subgraph");
    trial.addNode (id, "subgraph", x, y).props["def"] = defId;
    if (auto err = validateView (trial); ! err.empty())
    {
        if (why != nullptr)
            *why = err.find ("contains itself") != std::string::npos ? "A subgraph can't contain itself." : "Can't add it: " + err;
        return {};
    }
    record ("Add " + def->name);
    doc = std::move (trial);
    changed();
    return id;
}

std::string GraphDocument::validateView (const NodeGraph& trial) const
{
    if (scope.empty())
        return trial.validate (registry);
    auto whole = root;
    whole.subgraphs = trial.subgraphs;
    if (auto* d = whole.findSubgraph (scope.back()))
    {
        d->nodes = trial.nodes;
        d->connections = trial.connections;
    }
    if (auto err = whole.validate (registry); ! err.empty())
        return err;
    return trial.validate (registry);
}

std::string GraphDocument::insertSubgraph (const SubgraphDef& def, float x, float y, std::string* why)
{
    auto trial = doc;
    auto copy = def;
    copy.id = newSubgraphId (root);
    trial.subgraphs.push_back (copy);
    const auto id = voice::newEffectId (trial.nodes, "subgraph");
    trial.addNode (id, "subgraph", x, y).props["def"] = copy.id;
    if (auto err = validateView (trial); ! err.empty())
    {
        if (why != nullptr)
            *why = "Can't add it: " + err;
        return {};
    }
    record ("Add " + def.name);
    doc = std::move (trial);
    changed();
    return id;
}

std::string GraphDocument::copyNodes (const std::vector<std::string>& ids) const
{
    NodeGraph clip;
    std::set<std::string> sel;
    for (const auto& id : ids)
        if (const auto* n = doc.findNode (id))
        {
            clip.nodes.push_back (*n);
            sel.insert (id);
        }
    if (clip.nodes.empty())
        return {};
    for (const auto& c : doc.connections)
        if (sel.count (c.from.node) != 0 && sel.count (c.to.node) != 0)
            clip.connections.push_back (c);
    // Definitions used, directly or through other definitions.
    std::vector<std::string> todo;
    auto use = [&] (const std::vector<NodeSpec>& nodes)
    {
        for (const auto& n : nodes)
            if (n.type == "subgraph")
                if (auto it = n.props.find ("def"); it != n.props.end())
                    todo.push_back (it->second);
    };
    use (clip.nodes);
    while (! todo.empty())
    {
        const auto id = todo.back();
        todo.pop_back();
        if (clip.findSubgraph (id) != nullptr)
            continue;
        if (const auto* d = doc.findSubgraph (id))
        {
            clip.subgraphs.push_back (*d);
            use (d->nodes);
        }
    }
    return clip.toJson().toStdString();
}

std::vector<std::string> GraphDocument::paste (const std::string& json, float x, float y, std::string* why)
{
    auto fail = [&] (std::string msg)
    {
        if (why != nullptr)
            *why = std::move (msg);
        return std::vector<std::string>();
    };
    auto clip = NodeGraph::fromJson (juce::String (json));
    if (! clip || clip->nodes.empty())
        return fail ("The clipboard doesn't contain VoiceChanger nodes.");

    auto trial = doc;
    // Definitions: reuse an identical one, otherwise add under a fresh id.
    std::map<std::string, std::string> defIds;
    for (const auto& d : clip->subgraphs)
    {
        std::string target;
        for (const auto& mine : trial.subgraphs)
            if (mine.name == d.name && mine.nodes == d.nodes && mine.connections == d.connections)
                target = mine.id;
        if (target.empty())
        {
            auto whole = root;
            whole.subgraphs = trial.subgraphs;
            target = newSubgraphId (whole);
            auto copy = d;
            copy.id = target;
            trial.subgraphs.push_back (copy);
        }
        defIds[d.id] = target;
    }
    auto relink = [&defIds] (std::vector<NodeSpec>& nodes)
    {
        for (auto& n : nodes)
            if (n.type == "subgraph")
                if (auto it = n.props.find ("def"); it != n.props.end() && defIds.count (it->second) != 0)
                    it->second = defIds[it->second];
    };
    for (const auto& [from, to] : defIds)
    {
        juce::ignoreUnused (from);
        if (auto* d = trial.findSubgraph (to))
            relink (d->nodes);
    }

    float minX = 1.0e9f, minY = 1.0e9f;
    for (const auto& n : clip->nodes)
    {
        minX = std::min (minX, n.x);
        minY = std::min (minY, n.y);
    }
    std::map<std::string, std::string> renamed;
    std::vector<std::string> fresh;
    for (auto n : clip->nodes)
    {
        // Channels, Outputs and Soundboards can be repeated (D38); Outputs
        // only at the top level, where the Mixer's routing can see them.
        if (n.type == "output" && inSubgraph())
            continue;
        if ((n.type == "sub_in" || n.type == "sub_out") && ! inSubgraph())
            continue;
        const auto* info = registry.find (n.type);
        if (info == nullptr || ! info->available)
            continue;
        const auto oldId = n.id;
        n.id = voice::newEffectId (trial.nodes, n.type);
        n.x = x + (n.x - minX);
        n.y = y + (n.y - minY);
        std::vector<NodeSpec> one { n };
        relink (one);
        renamed[oldId] = n.id;
        fresh.push_back (n.id);
        trial.nodes.push_back (one[0]);
    }
    if (fresh.empty())
        return fail ("Nothing to paste here (Microphone, Output and Soundboard exist only once).");
    for (const auto& c : clip->connections)
        if (renamed.count (c.from.node) != 0 && renamed.count (c.to.node) != 0)
            trial.connections.push_back ({ { renamed[c.from.node], c.from.port }, { renamed[c.to.node], c.to.port } });
    if (auto err = validateView (trial); ! err.empty())
        return fail ("Can't paste: " + err);
    record (fresh.size() == 1 ? "Paste" : "Paste " + std::to_string (fresh.size()) + " nodes");
    doc = std::move (trial);
    changed();
    return fresh;
}

bool GraphDocument::renameSubgraph (const std::string& defId, const std::string& name)
{
    auto* def = doc.findSubgraph (defId);
    if (def == nullptr || name.empty() || def->name == name)
        return false;
    record ("Rename subgraph");
    def->name = name;
    changed();
    return true;
}

bool GraphDocument::enterSubgraph (const std::string& instanceOrDefId)
{
    std::string defId = instanceOrDefId;
    if (const auto* n = doc.findNode (instanceOrDefId); n != nullptr && n->type == "subgraph")
        if (auto it = n->props.find ("def"); it != n->props.end())
            defId = it->second;
    if (root.findSubgraph (defId) == nullptr || gesture)
        return false;
    scope.push_back (defId);
    rebuildView();
    ++revision;
    return true;
}

bool GraphDocument::exitSubgraph()
{
    if (scope.empty() || gesture)
        return false;
    scope.pop_back();
    rebuildView();
    ++revision;
    return true;
}

void GraphDocument::exitToTop()
{
    while (exitSubgraph()) {}
}

bool GraphDocument::setTextProperty (const std::string& nodeId, const std::string& prop, const std::string& value)
{
    auto* n = doc.findNode (nodeId);
    if (n == nullptr)
        return false;
    auto it = n->props.find (prop);
    if (it != n->props.end() ? it->second == value : value.empty())
        return false;
    record ("Edit " + displayName (doc, *n, registry));
    doc.findNode (nodeId)->props[prop] = value;
    changed();
    return true;
}

bool GraphDocument::setParameters (const std::string& nodeId, const std::map<std::string, float>& values, const std::string& stepName)
{
    auto* n = doc.findNode (nodeId);
    if (n == nullptr || n->params == values)
        return false;
    record (stepName.empty() ? "Change " + displayName (doc, *n, registry) : stepName);
    doc.findNode (nodeId)->params = values;
    changed();
    return true;
}

std::string GraphDocument::displayName (const NodeGraph& g, const NodeSpec& n, const NodeRegistry& registry)
{
    const auto* info = registry.find (n.type);
    std::string name = info != nullptr ? info->displayName : n.type;
    if (n.type == "soundboard_source")
        name = "Soundboard";
    // Channel / Output nodes (D38): the channel's name; numbered only when the
    // same channel has several nodes.
    std::string channel;
    if (n.type == "input" || n.type == "output")
    {
        channel = n.type == "input" ? maingraph::sourceOf (n) : maingraph::outputOf (n);
        const auto custom = channelNames ? channelNames (channel) : std::string();
        if (! custom.empty())
            name = custom;
        else if (n.type == "input")
            name = channel == kSoundboardSourceId ? std::string ("Soundboard")
                 : channel == "in_1" ? std::string ("Microphone")
                 : channel == "master" ? std::string ("Master")
                 : channel.rfind ("app_", 0) == 0 ? "Apps " + channel.substr (4)
                                                  : "Input " + channel.substr (3);
        else
            name = channel == "out_1" ? std::string ("Output") : "Output " + channel.substr (4);
    }
    // A Button with a label (templates: "Record", "Stop"): "Button: Record".
    if (n.type == "trig_button")
        if (auto it = n.props.find ("name"); it != n.props.end() && ! it->second.empty())
            return name + ": " + it->second;
    int sameType = 0, index = 0;
    for (const auto& other : g.nodes)
        if (other.type == n.type
            && (channel.empty() || (n.type == "input" ? maingraph::sourceOf (other) : maingraph::outputOf (other)) == channel))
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
    if (type == "add" || type == "blend" || type == "subtract")
        return port == 0 ? "A" : "B";
    return {};
}

} // namespace vc
