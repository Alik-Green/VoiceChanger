#include "NodeGraph.h"

#include "NodeRegistry.h"
#include "PortLayout.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace vc {

namespace {
/** Structure only: node ids, types, port-defining values, wires. */
bool sameNodesAndWires (const std::vector<NodeSpec>& an, const std::vector<Connection>& ac,
                        const std::vector<NodeSpec>& bn, const std::vector<Connection>& bc)
{
    if (an.size() != bn.size() || ac.size() != bc.size())
        return false;
    for (const auto& n : an)
    {
        const auto it = std::find_if (bn.begin(), bn.end(), [&] (const NodeSpec& m) { return m.id == n.id; });
        if (it == bn.end() || it->type != n.type)
            return false;
        if (n.type == "subgraph" && n.props != it->props)
            return false;
        if ((n.type == "sub_in" || n.type == "sub_out") && n.params != it->params)   // port kind
            return false;
    }
    for (const auto& c : ac)
        if (std::find (bc.begin(), bc.end(), c) == bc.end())
            return false;
    return true;
}
} // namespace

bool NodeGraph::sameStructure (const NodeGraph& a, const NodeGraph& b)
{
    if (! sameNodesAndWires (a.nodes, a.connections, b.nodes, b.connections))
        return false;
    if (a.subgraphs.size() != b.subgraphs.size())
        return false;
    for (const auto& d : a.subgraphs)
    {
        const auto* e = b.findSubgraph (d.id);
        if (e == nullptr || ! sameNodesAndWires (d.nodes, d.connections, e->nodes, e->connections))
            return false;
    }
    return true;
}

const SubgraphDef* NodeGraph::findSubgraph (const std::string& id) const
{
    for (const auto& d : subgraphs)
        if (d.id == id)
            return &d;
    return nullptr;
}

SubgraphDef* NodeGraph::findSubgraph (const std::string& id)
{
    for (auto& d : subgraphs)
        if (d.id == id)
            return &d;
    return nullptr;
}

NodeGraph NodeGraph::subgraphView (const SubgraphDef& def) const
{
    NodeGraph g;
    g.nodes = def.nodes;
    g.connections = def.connections;
    g.subgraphs = subgraphs;
    return g;
}

NodeSpec& NodeGraph::addNode (std::string id, std::string type, float x, float y)
{
    NodeSpec n;
    n.id = std::move (id);
    n.type = std::move (type);
    n.x = x;
    n.y = y;
    nodes.push_back (std::move (n));
    return nodes.back();
}

bool NodeGraph::removeNode (const std::string& id)
{
    const int i = indexOf (id);
    if (i < 0)
        return false;
    nodes.erase (nodes.begin() + i);
    connections.erase (std::remove_if (connections.begin(), connections.end(),
                                       [&] (const Connection& c) { return c.from.node == id || c.to.node == id; }),
                       connections.end());
    return true;
}

int NodeGraph::indexOf (const std::string& id) const
{
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].id == id)
            return (int) i;
    return -1;
}

const NodeSpec* NodeGraph::findNode (const std::string& id) const
{
    const int i = indexOf (id);
    return i < 0 ? nullptr : &nodes[(size_t) i];
}

NodeSpec* NodeGraph::findNode (const std::string& id)
{
    const int i = indexOf (id);
    return i < 0 ? nullptr : &nodes[(size_t) i];
}

bool NodeGraph::connect (const std::string& fromNode, int fromPort, const std::string& toNode, int toPort)
{
    Connection c { { fromNode, fromPort }, { toNode, toPort } };
    if (std::find (connections.begin(), connections.end(), c) != connections.end())
        return false;
    if (indexOf (fromNode) < 0 || indexOf (toNode) < 0 || fromNode == toNode)
        return false;

    connections.push_back (c);
    if (hasCycle())
    {
        connections.pop_back();
        return false;
    }
    return true;
}

bool NodeGraph::disconnect (const Connection& c)
{
    auto it = std::find (connections.begin(), connections.end(), c);
    if (it == connections.end())
        return false;
    connections.erase (it);
    return true;
}

std::optional<std::vector<int>> NodeGraph::topologicalOrder() const
{
    const size_t n = nodes.size();
    std::vector<int> inDegree (n, 0);
    std::vector<std::vector<int>> successors (n);

    for (const auto& c : connections)
    {
        const int a = indexOf (c.from.node), b = indexOf (c.to.node);
        if (a < 0 || b < 0)
            continue;
        successors[(size_t) a].push_back (b);
        ++inDegree[(size_t) b];
    }

    // Stable: always take the lowest-index ready node, so the order (and
    // therefore buffer assignment) is deterministic.
    std::set<int> ready;
    for (size_t i = 0; i < n; ++i)
        if (inDegree[i] == 0)
            ready.insert ((int) i);

    std::vector<int> order;
    order.reserve (n);
    while (! ready.empty())
    {
        const int i = *ready.begin();
        ready.erase (ready.begin());
        order.push_back (i);
        for (int s : successors[(size_t) i])
            if (--inDegree[(size_t) s] == 0)
                ready.insert (s);
    }

    if (order.size() != n)
        return std::nullopt;
    return order;
}

std::string NodeGraph::validate (const NodeRegistry& registry, bool allowSlashIds) const
{
    std::set<std::string> ids;
    std::map<std::string, PortLayout> ports;

    for (const auto& node : nodes)
    {
        if (node.id.empty())
            return "node with empty id";
        if (node.id.find ('/') != std::string::npos && ! allowSlashIds)
            return "node id '" + node.id + "' contains '/'";
        if (! ids.insert (node.id).second)
            return "duplicate node id '" + node.id + "'";
        const auto* info = registry.find (node.type);
        if (info == nullptr)
            return "unknown node type '" + node.type + "'";
        if (! info->available)
            return "node type '" + node.type + "' is not available yet";
        if (node.type == "subgraph")
        {
            const auto def = node.props.find ("def");
            if (def == node.props.end() || findSubgraph (def->second) == nullptr)
                return "subgraph node '" + node.id + "' has no definition";
        }
        ports[node.id] = portLayoutOf (*this, node, registry);
    }

    for (const auto& c : connections)
    {
        auto a = ports.find (c.from.node), b = ports.find (c.to.node);
        if (a == ports.end() || b == ports.end())
            return "connection references a missing node";
        if (c.from.port < 0 || c.from.port >= (int) a->second.outputs.size())
            return "bad output port " + formatPort (c.from, true);
        if (c.to.port < 0 || c.to.port >= (int) b->second.inputs.size())
            return "bad input port " + formatPort (c.to, false);
        if (a->second.outputs[(size_t) c.from.port].kind != b->second.inputs[(size_t) c.to.port].kind)
            return "a trigger wire can only join trigger ports (" + formatPort (c.from, true) + " -> "
                   + formatPort (c.to, false) + ")";
    }

    for (const auto& d : subgraphs)
        if (d.id.empty() || d.id.find ('/') != std::string::npos)
            return "subgraph with a bad id '" + d.id + "'";

    // A subgraph may not contain itself, directly or through others.
    {
        std::map<std::string, int> state;   // 1 = visiting, 2 = done
        std::function<bool (const std::string&)> recurses = [&] (const std::string& id)
        {
            auto& st = state[id];
            if (st == 1)
                return true;
            if (st == 2)
                return false;
            st = 1;
            if (const auto* d = findSubgraph (id))
                for (const auto& n : d->nodes)
                    if (n.type == "subgraph")
                        if (auto it = n.props.find ("def"); it != n.props.end() && recurses (it->second))
                            return true;
            state[id] = 2;
            return false;
        };
        for (const auto& d : subgraphs)
            if (recurses (d.id))
                return "subgraph '" + d.name + "' contains itself";
    }

    int soundboards = 0;
    for (const auto& node : nodes)
        soundboards += node.type == "soundboard_source" ? 1 : 0;
    if (soundboards > 1)
        return "a graph can contain only one Soundboard node";

    if (hasCycle())
        return "graph contains a cycle";
    return {};
}

std::string NodeGraph::formatPort (const PortRef& p, bool output)
{
    return p.node + (output ? ":out" : ":in") + std::to_string (p.port);
}

std::optional<PortRef> NodeGraph::parsePort (const std::string& s, bool output)
{
    const auto colon = s.rfind (':');
    if (colon == std::string::npos || colon == 0)
        return std::nullopt;
    const std::string prefix = output ? "out" : "in";
    const auto tail = s.substr (colon + 1);
    if (tail.rfind (prefix, 0) != 0 || tail.size() == prefix.size())
        return std::nullopt;
    const auto digits = tail.substr (prefix.size());
    if (! std::all_of (digits.begin(), digits.end(), [] (char ch) { return ch >= '0' && ch <= '9'; }) || digits.size() > 4)
        return std::nullopt;
    return PortRef { s.substr (0, colon), std::stoi (digits) };
}

namespace {
juce::var nodesToVar (const std::vector<NodeSpec>& nodes);
juce::var connectionsToVar (const std::vector<Connection>& connections);
}

juce::var NodeGraph::toVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", schemaVersion);
    root->setProperty ("nodes", nodesToVar (nodes));
    root->setProperty ("connections", connectionsToVar (connections));
    if (! subgraphs.empty())
    {
        juce::Array<juce::var> defs;
        for (const auto& d : subgraphs)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", juce::String (d.id));
            o->setProperty ("name", juce::String (d.name));
            o->setProperty ("nodes", nodesToVar (d.nodes));
            o->setProperty ("connections", connectionsToVar (d.connections));
            defs.add (juce::var (o));
        }
        root->setProperty ("subgraphs", defs);
    }
    return juce::var (root);
}

namespace {
juce::var nodesToVar (const std::vector<NodeSpec>& nodes)
{
    juce::Array<juce::var> nodeArray;
    for (const auto& n : nodes)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", juce::String (n.id));
        o->setProperty ("type", juce::String (n.type));
        auto* p = new juce::DynamicObject();
        for (const auto& [k, v] : n.params)
            p->setProperty (juce::Identifier (juce::String (k)), v);
        o->setProperty ("params", juce::var (p));
        if (! n.props.empty())
        {
            auto* t = new juce::DynamicObject();
            for (const auto& [k, v] : n.props)
                t->setProperty (juce::Identifier (juce::String (k)), juce::String (v));
            o->setProperty ("props", juce::var (t));
        }
        o->setProperty ("pos", juce::Array<juce::var> { n.x, n.y });
        o->setProperty ("bypassed", n.bypassed);
        nodeArray.add (juce::var (o));
    }
    return nodeArray;
}

juce::var connectionsToVar (const std::vector<Connection>& connections)
{
    juce::Array<juce::var> connArray;
    for (const auto& c : connections)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("from", juce::String (NodeGraph::formatPort (c.from, true)));
        o->setProperty ("to", juce::String (NodeGraph::formatPort (c.to, false)));
        connArray.add (juce::var (o));
    }
    return connArray;
}

/** Node types that no longer exist, turned into their replacement on load.
    "offset" (Time offset, a plain delay without feedback, removed in 0.4.0)
    became a Delay at Repeats 0 and Mix 100 % (the delayed copy only), which
    sounds the same. Idempotent, so no schema bump is needed. */
void migrateRemovedType (NodeSpec& n)
{
    if (n.type == "offset")
    {
        const auto it = n.params.find ("time_ms");
        const float t = it != n.params.end() ? it->second : 0.0f;
        n.type = "delay";
        n.params.clear();
        n.params["time_ms"] = std::clamp (t, 1.0f, 10000.0f);
        n.params["feedback"] = 0.0f;
        n.params["tone_hz"] = 20000.0f;
        n.params["mix"] = 100.0f;
    }
}

/** Parses "nodes" + "connections" of `v` into the vectors. "" or an error. */
std::string parseNodesAndConnections (const juce::var& v, std::vector<NodeSpec>& nodes, std::vector<Connection>& connections)
{
    if (auto* arr = v.getProperty ("nodes", {}).getArray())
    {
        for (const auto& item : *arr)
        {
            NodeSpec n;
            n.id = item.getProperty ("id", "").toString().toStdString();
            n.type = item.getProperty ("type", "").toString().toStdString();
            if (n.id.empty() || n.type.empty())
                return "node without id or type";
            if (auto* props = item.getProperty ("params", {}).getDynamicObject())
                for (const auto& prop : props->getProperties())
                    n.params[prop.name.toString().toStdString()] = (float) (double) prop.value;
            if (auto* props = item.getProperty ("props", {}).getDynamicObject())
                for (const auto& prop : props->getProperties())
                    n.props[prop.name.toString().toStdString()] = prop.value.toString().toStdString();
            if (auto* pos = item.getProperty ("pos", {}).getArray(); pos != nullptr && pos->size() == 2)
            {
                n.x = (float) (double) (*pos)[0];
                n.y = (float) (double) (*pos)[1];
            }
            n.bypassed = (bool) item.getProperty ("bypassed", false);
            migrateRemovedType (n);
            nodes.push_back (std::move (n));
        }
    }

    if (auto* arr = v.getProperty ("connections", {}).getArray())
    {
        for (const auto& item : *arr)
        {
            auto from = NodeGraph::parsePort (item.getProperty ("from", "").toString().toStdString(), true);
            auto to = NodeGraph::parsePort (item.getProperty ("to", "").toString().toStdString(), false);
            if (! from || ! to)
                return "malformed connection";
            connections.push_back ({ *from, *to });
        }
    }
    return {};
}
} // namespace

std::optional<NodeGraph> NodeGraph::fromVar (const juce::var& v, std::string* error)
{
    auto fail = [error] (std::string msg) -> std::optional<NodeGraph>
    {
        if (error != nullptr)
            *error = std::move (msg);
        return std::nullopt;
    };

    if (! v.isObject() || v.isArray())   // JUCE: arrays are objects too
        return fail ("graph JSON is not an object");
    if ((int) v.getProperty ("schemaVersion", 1) > schemaVersion)
        return fail ("graph was saved by a newer version");

    NodeGraph g;
    if (auto err = parseNodesAndConnections (v, g.nodes, g.connections); ! err.empty())
        return fail (err);
    if (auto* arr = v.getProperty ("subgraphs", {}).getArray())
    {
        for (const auto& item : *arr)
        {
            SubgraphDef d;
            d.id = item.getProperty ("id", "").toString().toStdString();
            d.name = item.getProperty ("name", "").toString().toStdString();
            if (d.id.empty())
                return fail ("subgraph without id");
            if (auto err = parseNodesAndConnections (item, d.nodes, d.connections); ! err.empty())
                return fail ("subgraph '" + d.id + "': " + err);
            if (g.subgraphView (d).hasCycle())
                return fail ("subgraph '" + d.id + "' contains a cycle");
            g.subgraphs.push_back (std::move (d));
        }
    }

    if (g.hasCycle())
        return fail ("graph contains a cycle");
    return g;
}

juce::String NodeGraph::toJson() const
{
    return juce::JSON::toString (toVar());
}

std::optional<NodeGraph> NodeGraph::fromJson (const juce::String& json, std::string* error)
{
    juce::var parsed;
    if (juce::JSON::parse (json, parsed).failed())
    {
        if (error != nullptr)
            *error = "invalid JSON";
        return std::nullopt;
    }
    return fromVar (parsed, error);
}

} // namespace vc
