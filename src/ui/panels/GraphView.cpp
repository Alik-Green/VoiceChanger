#include "GraphView.h"

#include "ui/theme/Theme.h"

#include <algorithm>
#include <map>

namespace vc::ui {

namespace {

struct PaletteEntry
{
    const char* name;
    Icon icon;
    bool enabled;
};

const std::vector<PaletteEntry>& palette()
{
    static const std::vector<PaletteEntry> p {
        { "Microphone", Icon::mic, true },     { "Output", Icon::speaker, true },  { "Equalizer", Icon::eq, true },
        { "Pitch Shift", Icon::wand, true },   { "Soundboard", Icon::grid, true }, { "Mixer", Icon::layers, true },
        { "Limiter", Icon::bolt, true },       { "Add", Icon::plus, true },
        { "Neural Voice (coming soon)", Icon::wand, false },
    };
    return p;
}

juce::String displayName (const NodeGraph& g, const NodeSpec& n)
{
    if (n.id == chain::soundboard) return "Soundboard";
    // Effects: "Equalizer", or "Equalizer 2" when there are several (as in the Voice view).
    int sameType = 0, index = 0;
    for (const auto& other : g.nodes)
        if (other.type == n.type)
        {
            ++sameType;
            if (other.id == n.id)
                index = sameType;
        }
    const auto* info = builtinNodeRegistry().find (n.type);
    const juce::String name = info != nullptr ? juce::String (info->displayName) : juce::String (n.id);
    return sameType > 1 ? name + " " + juce::String (index) : name;
}

Icon iconFor (const std::string& type)
{
    if (type == "input") return Icon::mic;
    if (type == "output") return Icon::speaker;
    if (type == "eq") return Icon::eq;
    if (type == "pitch_shift") return Icon::wand;
    if (type == "soundboard_source") return Icon::grid;
    if (type == "mixer") return Icon::layers;
    if (type == "limiter") return Icon::bolt;
    return Icon::graph;
}

float paletteWidth() { return metrics().graphPaletteWidth; }

} // namespace

GraphView::GraphView (GraphRuntime& g) : graph (g)
{
    refresh();
}

juce::Rectangle<float> GraphView::canvas() const
{
    return getLocalBounds().toFloat().withTrimmedLeft (paletteWidth() + (float) metrics().space3);
}

void GraphView::refresh()
{
    auto snap = graph.snapshotGraph();
    juce::String json (snap.toJson());
    for (const auto& n : snap.nodes)
        if (auto node = graph.getNode (n.id))
            json << (node->canSkip() ? "1" : "0") << node->getLatencySamples();
    if (json == lastJson && ! placed.empty())
        return;
    lastJson = json;
    snapshot = std::move (snap);
    layout();
    repaint();
}

void GraphView::layout()
{
    placed.clear();
    const auto order = snapshot.topologicalOrder();
    if (! order)
        return;

    // Depth = longest path from a source; nodes at equal depth stack vertically.
    std::map<std::string, int> depth;
    for (int idx : *order)
    {
        const auto& id = snapshot.nodes[(size_t) idx].id;
        int d = 0;
        for (const auto& c : snapshot.connections)
            if (c.to.node == id && depth.count (c.from.node))
                d = std::max (d, depth[c.from.node] + 1);
        depth[id] = d;
    }
    int maxDepth = 0;
    std::map<int, int> perColumn;
    for (const auto& [id, d] : depth)
    {
        maxDepth = std::max (maxDepth, d);
        perColumn[d]++;
    }

    const auto area = canvas().reduced ((float) metrics().space5, (float) (metrics().space6 + metrics().space2));
    const float colW = area.getWidth() / (float) (maxDepth + 1);
    const float boxW = juce::jmin (metrics().graphNodeWidth, colW - (float) metrics().space5), boxH = metrics().graphNodeHeight;
    std::map<int, int> placedInColumn;
    for (int idx : *order)
    {
        const auto& spec = snapshot.nodes[(size_t) idx];
        const int d = depth[spec.id];
        const int k = placedInColumn[d]++;
        const int count = perColumn[d];
        const float cx = area.getX() + colW * ((float) d + 0.5f);
        const float spacing = boxH + 36.0f;
        const float cy = area.getCentreY() + ((float) k - (float) (count - 1) * 0.5f) * spacing;
        PlacedNode p;
        p.spec = spec;
        p.box = juce::Rectangle<float> (boxW, boxH).withCentre ({ cx, cy });
        if (auto node = graph.getNode (spec.id))
        {
            p.latency = node->getLatencySamples();
            p.bypassed = node->canSkip();
        }
        placed.push_back (std::move (p));
    }
}

void GraphView::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();

    // Palette
    auto pal = getLocalBounds().toFloat().withWidth (paletteWidth());
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (pal, t.m().radiusCard);
    auto rows = pal.reduced ((float) metrics().space3);
    g.setColour (col (Role::textSecondary));
    g.setFont (t.small (true));
    g.drawText ("NODES", rows.removeFromTop ((float) metrics().space5), juce::Justification::centredLeft);
    for (const auto& e : palette())
    {
        auto row = rows.removeFromTop ((float) metrics().space6);
        const auto ink = e.enabled ? col (Role::text) : col (Role::textDisabled);
        drawIcon (g, e.icon, row.removeFromLeft ((float) (metrics().space4 + metrics().space1)).withSizeKeepingCentre ((float) metrics().space4, (float) metrics().space4), e.enabled ? col (Role::textSecondary) : ink);
        row.removeFromLeft ((float) (metrics().space2 + metrics().space0));
        g.setColour (ink);
        g.setFont (t.body());
        g.drawFittedText (e.name, row.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);
    }
    rows.removeFromTop ((float) metrics().space2);
    g.setColour (col (Role::textSecondary));
    g.setFont (t.small());
    g.drawFittedText ("Read-only view of the live graph. The drag-and-drop editor arrives in Stage 2.",
                      rows.removeFromTop ((float) (metrics().space5 * 2 + metrics().space3)).toNearestInt(), juce::Justification::topLeft, 4, 1.0f);

    // Canvas with a subtle dot grid
    const auto c = canvas();
    g.setColour (col (Role::window));
    g.fillRoundedRectangle (c, t.m().radiusCard);
    g.setColour (col (Role::divider).withAlpha (0.7f));
    for (float x = c.getX() + 12.0f; x < c.getRight(); x += 24.0f)
        for (float y = c.getY() + 12.0f; y < c.getBottom(); y += 24.0f)
            g.fillRect (x, y, 1.5f, 1.5f);

    if (placed.empty())
    {
        g.setColour (col (Role::danger));
        g.drawText ("Graph has a cycle", c, juce::Justification::centred);
        return;
    }

    auto find = [this] (const std::string& id) -> const PlacedNode*
    {
        for (const auto& p : placed)
            if (p.spec.id == id)
                return &p;
        return nullptr;
    };

    for (const auto& conn : snapshot.connections)
    {
        const auto* a = find (conn.from.node);
        const auto* b = find (conn.to.node);
        if (a == nullptr || b == nullptr)
            continue;
        const juce::Point<float> p0 (a->box.getRight(), a->box.getCentreY()), p1 (b->box.getX(), b->box.getCentreY());
        juce::Path wire;
        wire.startNewSubPath (p0);
        const float dx = juce::jmax (30.0f, (p1.x - p0.x) * 0.5f);
        wire.cubicTo (p0.translated (dx, 0.0f), p1.translated (-dx, 0.0f), p1);
        g.setColour (col (Role::textSecondary).withAlpha (0.7f));
        g.strokePath (wire, juce::PathStrokeType (1.6f));
        g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (p1));
    }

    for (const auto& p : placed)
    {
        auto box = p.box;
        g.setColour (col (Role::raised));
        g.fillRoundedRectangle (box, t.m().radiusCard);
        g.setColour (p.bypassed ? col (Role::divider) : col (Role::accent).withAlpha (0.8f));
        g.drawRoundedRectangle (box.reduced (0.5f), t.m().radiusCard, p.bypassed ? 1.0f : 1.4f);

        auto inner = box.reduced ((float) (metrics().space2 + metrics().space0), (float) metrics().space2);
        auto top = inner.removeFromTop ((float) (metrics().captionHeight + metrics().space1));
        drawIcon (g, iconFor (p.spec.type), top.removeFromLeft ((float) metrics().captionHeight).withSizeKeepingCentre ((float) metrics().space4, (float) metrics().space4),
                  p.bypassed ? col (Role::textDisabled) : col (Role::accent));
        top.removeFromLeft ((float) (metrics().space1 + metrics().space0));
        g.setColour (p.bypassed ? col (Role::textSecondary) : col (Role::text));
        g.setFont (t.body (true));
        g.drawFittedText (displayName (snapshot, p.spec), top.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);

        g.setFont (t.small());
        g.setColour (col (Role::textSecondary));
        juce::String info = p.bypassed ? "skipped" : "active";
        info << "  |  " << p.latency << " smp";
        g.drawFittedText (info, inner.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);
    }

    g.setColour (col (Role::textSecondary));
    g.setFont (t.small());
    g.drawText ("Plan latency (critical path): " + juce::String (graph.getLatencySamples()) + " samples",
                c.reduced ((float) metrics().space4, (float) (metrics().space2 + metrics().space0)).removeFromBottom ((float) metrics().captionHeight), juce::Justification::centredRight);
}

} // namespace vc::ui
