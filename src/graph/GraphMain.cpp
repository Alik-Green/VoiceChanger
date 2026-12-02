#include "GraphMain.h"

#include "GraphFlatten.h"
#include "GraphRules.h"
#include "SharedBlock.h"
#include "VoiceChain.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace vc::maingraph {

namespace {

constexpr float kSourceX = 0.0f, kMiddleX = 240.0f, kOutputX = 480.0f, kRowY = 120.0f;

std::string prop (const NodeSpec& n, const char* key)
{
    const auto it = n.props.find (key);
    return it != n.props.end() ? it->second : std::string();
}

bool isOutputId (const std::string& id) { return id.rfind ("out_", 0) == 0; }

std::string uniqueInDef (const std::vector<NodeSpec>& nodes, const std::string& preferred)
{
    auto taken = [&] (const std::string& id)
    { return std::any_of (nodes.begin(), nodes.end(), [&] (const NodeSpec& n) { return n.id == id; }); };
    if (! taken (preferred))
        return preferred;
    for (int i = 2;; ++i)
        if (auto id = preferred + "_" + std::to_string (i); ! taken (id))
            return id;
}

/** Copies `defs` (a standalone graph's definitions) into `main` under fresh ids. */
std::map<std::string, std::string> copyDefinitions (NodeGraph& main, const std::vector<SubgraphDef>& defs)
{
    std::map<std::string, std::string> ids;
    for (const auto& d : defs)
    {
        auto copy = d;
        copy.id = newSubgraphId (main);
        ids[d.id] = copy.id;
        main.subgraphs.push_back (std::move (copy));
    }
    for (auto& d : main.subgraphs)
        if (std::any_of (ids.begin(), ids.end(), [&d] (const auto& kv) { return kv.second == d.id; }))
            for (auto& n : d.nodes)
                if (n.type == "subgraph")
                    if (auto it = n.props.find ("def"); it != n.props.end() && ids.count (it->second) != 0)
                        it->second = ids[it->second];
    return ids;
}

} // namespace

std::string sourceOf (const NodeSpec& n)
{
    const auto s = prop (n, "channel");
    return s.empty() ? std::string ("in_1") : s;
}

std::string outputOf (const NodeSpec& n)
{
    const auto s = prop (n, "output");
    return s.empty() ? std::string ("out_1") : s;
}

NodeGraph defaultVoiceGraph()
{
    return voice::buildGraph ({});
}

NodeGraph buildDefault (const std::string& appsOutput)
{
    NodeGraph g;
    g.addNode ("in_1", "input", kSourceX, 0.0f).props["channel"] = "in_1";
    auto& out1 = g.addNode ("out_1", "output", kOutputX, 0.0f);
    out1.props["output"] = "out_1";
    const auto def = addAsDefinition (g, defaultVoiceGraph(), "Voice");
    g.addNode (voiceNodeId, "subgraph", kMiddleX, 0.0f).props["def"] = def;
    g.connect ("in_1", 0, voiceNodeId, 0);
    g.connect (voiceNodeId, 0, "out_1", 0);
    g.addNode ("master", "input", kSourceX, kRowY * 1.5f).props["channel"] = "master";
    g.addNode (kSoundboardSourceId, "input", kSourceX, kRowY * 3.0f).props["channel"] = kSoundboardSourceId;
    g.connect (kSoundboardSourceId, 0, "out_1", 0);   // into the virtual mic, as the voice's Soundboard node was
    if (! appsOutput.empty())
    {
        if (g.findNode (appsOutput) == nullptr)
            g.addNode (appsOutput, "output", kOutputX, kRowY * 1.5f).props["output"] = appsOutput;
        g.connect ("master", 0, appsOutput, 0);
    }
    return g;
}

bool setVoice (NodeGraph& g, const NodeGraph& standalone, const std::string& name)
{
    if (g.findNode (voiceNodeId) == nullptr)
    {
        auto mics = nodesOf (g, "in_1");
        auto outs = nodesOf (g, "out_1");
        if (mics.empty())
            mics.push_back (addChannelNode (g, "in_1"));
        if (outs.empty())
            outs.push_back (addChannelNode (g, "out_1"));
        const auto* mic = g.findNode (mics.front());
        const auto* out = g.findNode (outs.front());
        const float x = (mic->x + out->x) * 0.5f, y = mic->y;
        const auto def = addAsDefinition (g, standalone, name);
        g.addNode (voiceNodeId, "subgraph", x, y).props["def"] = def;
        setDirectRoute (g, "in_1", "out_1", false);
        g.connect (mics.front(), 0, voiceNodeId, 0);
        g.connect (voiceNodeId, 0, outs.front(), 0);
        return true;
    }
    if (! replaceDefinition (g, voiceNodeId, standalone, name))
        return false;
    const bool fed = std::any_of (g.connections.begin(), g.connections.end(), [] (const Connection& c)
                                  { return c.to.node == voiceNodeId && c.to.port == 0; });
    if (! fed)
    {
        auto mics = nodesOf (g, "in_1");
        if (mics.empty())
            mics.push_back (addChannelNode (g, "in_1"));
        g.connect (mics.front(), 0, voiceNodeId, 0);
    }
    return true;
}

std::string addAsDefinition (NodeGraph& main, const NodeGraph& standalone, const std::string& name)
{
    const auto nested = copyDefinitions (main, standalone.subgraphs);
    SubgraphDef d;
    d.id = newSubgraphId (main);
    d.name = name.empty() ? std::string ("Subgraph") : name;

    // The microphone node(s) become ONE Subgraph Input, the Output(s) ONE Subgraph Output.
    std::string inId, outId;
    std::map<std::string, std::string> renamed;
    float minX = 1.0e9f, maxX = -1.0e9f, firstInY = 0.0f, firstOutY = 0.0f;
    for (const auto& n : standalone.nodes)
    {
        minX = std::min (minX, n.x);
        maxX = std::max (maxX, n.x);
    }
    for (const auto& n : standalone.nodes)
    {
        if (n.type == "input" && GraphRules::isMicrophone (n) && sourceOf (n) == "in_1")
        {
            if (inId.empty())
            {
                inId = uniqueInDef (d.nodes, "sub_in_1");
                firstInY = n.y;
                d.nodes.push_back ({ inId, "sub_in", {}, { { "name", "In" } }, n.x, n.y });
            }
            renamed[n.id] = inId;
            continue;
        }
        if (n.type == "output")
        {
            if (outId.empty())
            {
                outId = uniqueInDef (d.nodes, "sub_out_1");
                firstOutY = n.y;
                d.nodes.push_back ({ outId, "sub_out", {}, { { "name", "Out" } }, n.x, n.y });
            }
            renamed[n.id] = outId;
            continue;
        }
        if (n.type == "soundboard_source")
            continue;   // D41: the soundboard is the main graph's Soundboard input, not part of a voice
        auto copy = n;   // incl. Channel nodes for other inputs ("in_2"): they keep reading that channel
        if (copy.type == "subgraph")
            if (auto it = copy.props.find ("def"); it != copy.props.end() && nested.count (it->second) != 0)
                it->second = nested.at (it->second);
        d.nodes.push_back (std::move (copy));
    }
    if (minX > maxX)
        minX = maxX = 0.0f;
    if (inId.empty())
    {
        inId = uniqueInDef (d.nodes, "sub_in_1");
        d.nodes.push_back ({ inId, "sub_in", {}, { { "name", "In" } }, minX - 160.0f, firstOutY });
    }
    if (outId.empty())
    {
        outId = uniqueInDef (d.nodes, "sub_out_1");
        d.nodes.push_back ({ outId, "sub_out", {}, { { "name", "Out" } }, maxX + 160.0f, firstInY });
    }
    std::set<std::string> kept;
    for (const auto& n : d.nodes)
        kept.insert (n.id);
    for (auto c : standalone.connections)
    {
        if (auto it = renamed.find (c.from.node); it != renamed.end())
            c.from.node = it->second;
        if (auto it = renamed.find (c.to.node); it != renamed.end())
            c.to.node = it->second;
        if (kept.count (c.from.node) == 0 || kept.count (c.to.node) == 0)
            continue;
        if (std::find (d.connections.begin(), d.connections.end(), c) == d.connections.end())
            d.connections.push_back (c);
    }
    main.subgraphs.push_back (d);
    return d.id;
}

NodeGraph asSubgraphClip (const NodeGraph& standalone, const std::string& name)
{
    NodeGraph clip;
    const auto def = addAsDefinition (clip, standalone, name);
    clip.addNode ("subgraph", "subgraph", 0.0f, 0.0f).props["def"] = def;
    return clip;
}

NodeGraph definitionAsGraph (const NodeGraph& main, const std::string& defId)
{
    NodeGraph g;
    const auto* d = main.findSubgraph (defId);
    if (d == nullptr)
        return g;
    // Audio ports only: the first input by height is the microphone, the first output the Output.
    std::vector<const NodeSpec*> ins, outs;
    for (const auto& n : d->nodes)
    {
        const bool audio = n.params.count ("signal") == 0 || n.params.at ("signal") < 0.5f;
        if (n.type == "sub_in" && audio)
            ins.push_back (&n);
        if (n.type == "sub_out" && audio)
            outs.push_back (&n);
    }
    auto byY = [] (const NodeSpec* a, const NodeSpec* b) { return a->y < b->y; };
    std::sort (ins.begin(), ins.end(), byY);
    std::sort (outs.begin(), outs.end(), byY);
    std::set<std::string> dropped;
    for (const auto& n : d->nodes)
    {
        if (n.type == "sub_in" || n.type == "sub_out")
        {
            const bool first = (! ins.empty() && ins.front() == &n) || (! outs.empty() && outs.front() == &n);
            if (! first)
            {
                dropped.insert (n.id);
                continue;
            }
            g.nodes.push_back ({ n.id, n.type == "sub_in" ? "input" : "output", {}, {}, n.x, n.y });
            continue;
        }
        g.nodes.push_back (n);
    }
    for (const auto& c : d->connections)
        if (dropped.count (c.from.node) == 0 && dropped.count (c.to.node) == 0)
            g.connections.push_back (c);
    // Definitions it uses, directly or nested (same ids).
    std::vector<std::string> todo;
    std::set<std::string> have;
    auto use = [&] (const std::vector<NodeSpec>& nodes)
    {
        for (const auto& n : nodes)
            if (n.type == "subgraph")
                if (auto def = prop (n, "def"); ! def.empty() && have.insert (def).second)
                    todo.push_back (def);
    };
    use (g.nodes);
    while (! todo.empty())
    {
        const auto id = todo.back();
        todo.pop_back();
        if (const auto* nd = main.findSubgraph (id))
        {
            g.subgraphs.push_back (*nd);
            use (nd->nodes);
        }
    }
    return g;
}

bool replaceDefinition (NodeGraph& main, const std::string& nodeId, const NodeGraph& standalone, const std::string& name)
{
    auto* n = main.findNode (nodeId);
    if (n == nullptr || n->type != "subgraph")
        return false;
    const auto old = prop (*n, "def");
    const auto def = addAsDefinition (main, standalone, name);
    main.findNode (nodeId)->props["def"] = def;
    // Drop the old definition if nothing uses it any more, then whatever only it used.
    std::vector<std::string> candidates { old };
    while (! candidates.empty())
    {
        const auto id = candidates.back();
        candidates.pop_back();
        bool used = false;
        for (const auto& m : main.nodes)
            used = used || (m.type == "subgraph" && prop (m, "def") == id);
        for (const auto& d : main.subgraphs)
            for (const auto& m : d.nodes)
                used = used || (d.id != id && m.type == "subgraph" && prop (m, "def") == id);
        if (used)
            continue;
        for (auto it = main.subgraphs.begin(); it != main.subgraphs.end(); ++it)
            if (it->id == id)
            {
                for (const auto& m : it->nodes)
                    if (m.type == "subgraph")
                        candidates.push_back (prop (m, "def"));
                main.subgraphs.erase (it);
                break;
            }
    }
    return true;
}

std::vector<Route> routesFrom (const NodeGraph& main, const std::string& sourceId)
{
    std::vector<Route> out;
    auto note = [&out] (const std::string& output, bool direct)
    {
        for (auto& r : out)
            if (r.output == output)
            {
                r.direct = r.direct || direct;
                return;
            }
        out.push_back ({ output, direct });
    };
    std::set<std::string> seen;
    std::function<void (const std::string&, bool)> walk = [&] (const std::string& id, bool first)
    {
        for (const auto& c : main.connections)
        {
            if (c.from.node != id)
                continue;
            const auto* to = main.findNode (c.to.node);
            if (to == nullptr)
                continue;
            if (to->type == "output")
            {
                note (outputOf (*to), first);
                continue;
            }
            if (seen.insert (to->id).second)
                walk (to->id, false);
        }
    };
    for (const auto& id : nodesOf (main, sourceId))
        walk (id, true);
    return out;
}

bool reachesAnOutput (const NodeGraph& main, const std::string& sourceId)
{
    return ! routesFrom (main, sourceId).empty();
}

bool ensureSoundboardInput (NodeGraph& main)
{
    bool changed = false;
    auto ids = nodesOf (main, kSoundboardSourceId);
    if (ids.size() > 1)
    {
        // One Soundboard input: the others' wires move to the first.
        for (size_t i = 1; i < ids.size(); ++i)
        {
            for (auto& c : main.connections)
                if (c.from.node == ids[i])
                    c.from.node = ids.front();
            main.removeNode (ids[i]);
        }
        ids.resize (1);
        changed = true;
    }
    std::string sb;
    if (ids.empty())
    {
        sb = addChannelNode (main, kSoundboardSourceId);
        changed = true;
    }
    else
    {
        sb = ids.front();
    }
    auto wire = [&main, &sb, &changed] (const std::string& to, int port)
    {
        const Connection c { { sb, 0 }, { to, port } };
        if (std::find (main.connections.begin(), main.connections.end(), c) == main.connections.end())
        {
            main.connections.push_back (c);
            changed = true;
        }
    };

    // Top-level Soundboard nodes (D30..D40) -> the input.
    std::vector<std::string> old;
    for (const auto& n : main.nodes)
        if (n.type == "soundboard_source")
            old.push_back (n.id);
    for (const auto& id : old)
    {
        std::vector<Connection> outgoing;
        for (const auto& c : main.connections)
            if (c.from.node == id)
                outgoing.push_back (c);
        main.removeNode (id);
        for (const auto& c : outgoing)
            wire (c.to.node, c.to.port);
        changed = true;
    }

    // Soundboard nodes inside definitions: removed; the input feeds the outputs
    // reached by the subgraphs that used them (directly or nested).
    std::set<std::string> affected;
    for (auto& d : main.subgraphs)
    {
        std::vector<std::string> gone;
        for (const auto& n : d.nodes)
            if (n.type == "soundboard_source")
                gone.push_back (n.id);
        for (const auto& id : gone)
        {
            d.nodes.erase (std::remove_if (d.nodes.begin(), d.nodes.end(), [&id] (const NodeSpec& n) { return n.id == id; }), d.nodes.end());
            d.connections.erase (std::remove_if (d.connections.begin(), d.connections.end(),
                                                 [&id] (const Connection& c) { return c.from.node == id || c.to.node == id; }),
                                 d.connections.end());
        }
        if (! gone.empty())
        {
            affected.insert (d.id);
            changed = true;
        }
    }
    for (bool grew = ! affected.empty(); grew;)
    {
        grew = false;
        for (const auto& d : main.subgraphs)
            if (affected.count (d.id) == 0)
                for (const auto& n : d.nodes)
                    if (n.type == "subgraph" && affected.count (prop (n, "def")) != 0 && affected.insert (d.id).second)
                        grew = true;
    }
    if (! affected.empty())
    {
        std::set<std::string> reached;
        std::set<std::string> seen;
        std::function<void (const std::string&)> walk = [&] (const std::string& id)
        {
            for (const auto& c : main.connections)
            {
                if (c.from.node != id)
                    continue;
                const auto* to = main.findNode (c.to.node);
                if (to == nullptr)
                    continue;
                if (to->type == "output")
                    reached.insert (to->id);
                else if (seen.insert (to->id).second)
                    walk (to->id);
            }
        };
        for (const auto& n : main.nodes)
            if (n.type == "subgraph" && affected.count (prop (n, "def")) != 0)
                walk (n.id);
        for (const auto& out : reached)
            wire (out, 0);
    }
    return changed;
}

std::vector<std::string> nodesOf (const NodeGraph& main, const std::string& channelId)
{
    std::vector<std::string> ids;
    const bool output = isOutputId (channelId);
    for (const auto& n : main.nodes)
        if ((output && n.type == "output" && outputOf (n) == channelId)
            || (! output && n.type == "input" && sourceOf (n) == channelId))
            ids.push_back (n.id);
    return ids;
}

std::string freeNodeId (const NodeGraph& main, const std::string& preferred)
{
    if (main.findNode (preferred) == nullptr)
        return preferred;
    for (int i = 2;; ++i)
        if (auto id = preferred + "_" + std::to_string (i); main.findNode (id) == nullptr)
            return id;
}

std::string addChannelNode (NodeGraph& main, const std::string& channelId)
{
    const bool output = isOutputId (channelId);
    float y = -kRowY;
    for (const auto& n : main.nodes)
        if (n.type == (output ? "output" : "input"))
            y = std::max (y, n.y);
    y = std::max (y + kRowY, 0.0f);
    if (! output)
        y = std::max (y, 0.0f);
    const auto id = freeNodeId (main, channelId);
    auto& n = main.addNode (id, output ? "output" : "input", output ? kOutputX : kSourceX, y);
    n.props[output ? "output" : "channel"] = channelId;
    return id;
}

void removeChannelNodes (NodeGraph& main, const std::string& channelId)
{
    for (const auto& id : nodesOf (main, channelId))
        main.removeNode (id);
    const bool output = isOutputId (channelId);
    for (auto& d : main.subgraphs)
    {
        std::vector<std::string> gone;
        for (const auto& n : d.nodes)
            if ((output && n.type == "output" && outputOf (n) == channelId)
                || (! output && n.type == "input" && sourceOf (n) == channelId && channelId != "in_1"))
                gone.push_back (n.id);
        for (const auto& id : gone)
        {
            d.nodes.erase (std::remove_if (d.nodes.begin(), d.nodes.end(), [&id] (const NodeSpec& n) { return n.id == id; }), d.nodes.end());
            d.connections.erase (std::remove_if (d.connections.begin(), d.connections.end(),
                                                 [&id] (const Connection& c) { return c.from.node == id || c.to.node == id; }),
                                 d.connections.end());
        }
    }
}

bool setDirectRoute (NodeGraph& main, const std::string& sourceId, const std::string& outputId, bool on)
{
    if (! on)
    {
        bool changed = false;
        const auto srcs = nodesOf (main, sourceId);
        const auto outs = nodesOf (main, outputId);
        const auto before = main.connections.size();
        main.connections.erase (std::remove_if (main.connections.begin(), main.connections.end(),
                                                [&] (const Connection& c)
                                                {
                                                    return std::find (srcs.begin(), srcs.end(), c.from.node) != srcs.end()
                                                        && std::find (outs.begin(), outs.end(), c.to.node) != outs.end();
                                                }),
                                main.connections.end());
        changed = main.connections.size() != before;
        return changed;
    }
    auto srcs = nodesOf (main, sourceId);
    auto outs = nodesOf (main, outputId);
    if (srcs.empty())
        srcs.push_back (addChannelNode (main, sourceId));
    if (outs.empty())
        outs.push_back (addChannelNode (main, outputId));
    for (const auto& c : main.connections)
        if (c.from.node == srcs.front() && c.to.node == outs.front())
            return false;
    main.connections.push_back ({ { srcs.front(), 0 }, { outs.front(), 0 } });
    return true;
}

} // namespace vc::maingraph
