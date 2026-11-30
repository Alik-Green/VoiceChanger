#include "NodeGraph.h"

#include "NodeRegistry.h"

#include <algorithm>
#include <set>

namespace vc {

bool NodeGraph::sameStructure (const NodeGraph& a, const NodeGraph& b)
{
    if (a.nodes.size() != b.nodes.size() || a.connections.size() != b.connections.size())
        return false;
    for (const auto& n : a.nodes)
    {
        const auto* m = b.findNode (n.id);
        if (m == nullptr || m->type != n.type)
            return false;
    }
    for (const auto& c : a.connections)
        if (std::find (b.connections.begin(), b.connections.end(), c) == b.connections.end())
            return false;
    return true;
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

std::string NodeGraph::validate (const NodeRegistry& registry) const
{
    std::set<std::string> ids;
    std::map<std::string, std::pair<int, int>> ports;

    for (const auto& node : nodes)
    {
        if (node.id.empty())
            return "node with empty id";
        if (! ids.insert (node.id).second)
            return "duplicate node id '" + node.id + "'";
        const auto* info = registry.find (node.type);
        if (info == nullptr)
            return "unknown node type '" + node.type + "'";
        if (! info->available)
            return "node type '" + node.type + "' is not available yet";
        if (auto probe = info->create (NodeContext {}))
            ports[node.id] = { probe->getNumInputPorts(), probe->getNumOutputPorts() };
    }

    for (const auto& c : connections)
    {
        auto a = ports.find (c.from.node), b = ports.find (c.to.node);
        if (a == ports.end() || b == ports.end())
            return "connection references a missing node";
        if (c.from.port < 0 || c.from.port >= a->second.second)
            return "bad output port " + formatPort (c.from, true);
        if (c.to.port < 0 || c.to.port >= b->second.first)
            return "bad input port " + formatPort (c.to, false);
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

juce::var NodeGraph::toVar() const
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
        o->setProperty ("pos", juce::Array<juce::var> { n.x, n.y });
        o->setProperty ("bypassed", n.bypassed);
        nodeArray.add (juce::var (o));
    }

    juce::Array<juce::var> connArray;
    for (const auto& c : connections)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("from", juce::String (formatPort (c.from, true)));
        o->setProperty ("to", juce::String (formatPort (c.to, false)));
        connArray.add (juce::var (o));
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", schemaVersion);
    root->setProperty ("nodes", nodeArray);
    root->setProperty ("connections", connArray);
    return juce::var (root);
}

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
    if (auto* arr = v.getProperty ("nodes", {}).getArray())
    {
        for (const auto& item : *arr)
        {
            NodeSpec n;
            n.id = item.getProperty ("id", "").toString().toStdString();
            n.type = item.getProperty ("type", "").toString().toStdString();
            if (n.id.empty() || n.type.empty())
                return fail ("node without id or type");
            if (auto* props = item.getProperty ("params", {}).getDynamicObject())
                for (const auto& prop : props->getProperties())
                    n.params[prop.name.toString().toStdString()] = (float) (double) prop.value;
            if (auto* pos = item.getProperty ("pos", {}).getArray(); pos != nullptr && pos->size() == 2)
            {
                n.x = (float) (double) (*pos)[0];
                n.y = (float) (double) (*pos)[1];
            }
            n.bypassed = (bool) item.getProperty ("bypassed", false);
            g.nodes.push_back (std::move (n));
        }
    }

    if (auto* arr = v.getProperty ("connections", {}).getArray())
    {
        for (const auto& item : *arr)
        {
            auto from = parsePort (item.getProperty ("from", "").toString().toStdString(), true);
            auto to = parsePort (item.getProperty ("to", "").toString().toStdString(), false);
            if (! from || ! to)
                return fail ("malformed connection");
            g.connections.push_back ({ *from, *to });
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
