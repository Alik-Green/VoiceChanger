#include "GraphEditor.h"

#include "EffectInspector.h"
#include "graph/GraphTemplates.h"
#include "graph/VoiceChain.h"
#include "ui/components/Catalogue.h"
#include "ui/theme/Theme.h"

#include <algorithm>
#include <cmath>

namespace vc::ui {

namespace {

bool sameLayout (const NodeGraph& a, const NodeGraph& b)
{
    if (! NodeGraph::sameStructure (a, b))
        return false;
    for (const auto& n : a.nodes)
        if (const auto* m = b.findNode (n.id); m == nullptr || m->x != n.x || m->y != n.y)
            return false;
    return true;
}

/** Port counts per node type (probed once per type; message thread). */
std::pair<int, int> portCounts (const std::string& type)
{
    static std::map<std::string, std::pair<int, int>> cache;
    if (auto it = cache.find (type); it != cache.end())
        return it->second;
    std::pair<int, int> counts { 0, 0 };
    if (const auto* info = builtinNodeRegistry().find (type); info != nullptr && info->create)
        if (auto probe = info->create (NodeContext {}))
            counts = { probe->getNumInputPorts(), probe->getNumOutputPorts() };
    cache.emplace (type, counts);
    return counts;
}

int numInputs (const std::string& type) { return portCounts (type).first; }
int numOutputs (const std::string& type) { return portCounts (type).second; }

juce::String msText (int samples, double sr)
{
    const double ms = samples * 1000.0 / juce::jmax (1.0, sr);
    // (juce::String (x, 0) prints every digit, so whole numbers are rounded explicitly.)
    return (ms < 10.0 ? juce::String (ms, 1) : juce::String (juce::roundToInt (ms))) + " ms";
}

/** One row of the add-node menu: an icon tile tinted with the category hue,
    the name and a one-line description (or a category's node list). */
class NodeMenuRow final : public juce::PopupMenu::CustomComponent
{
public:
    NodeMenuRow (Icon i, juce::Colour h, juce::String t, juce::String d, bool sub, bool en)
        : juce::PopupMenu::CustomComponent (true), icon (i), hue (h), title (std::move (t)), detail (std::move (d)),
          hasSub (sub), enabled (en)
    {
        setTitle (title);
        setDescription (detail);
    }

    void getIdealSize (int& w, int& h) override
    {
        const auto& t = Theme::get();
        const auto& m = t.m();
        h = m.catalogueRowHeight - m.space1;
        const float textW = juce::jmax (juce::GlyphArrangement::getStringWidth (t.body (true), title),
                                        juce::jmin (300.0f, juce::GlyphArrangement::getStringWidth (t.small(), detail)));
        w = juce::jlimit (220, 400, (int) std::ceil (textW) + h + m.space4 + (hasSub ? 24 : m.space2));
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::get();
        const auto& m = t.m();
        auto r = getLocalBounds().reduced (m.space1, 1).toFloat();
        if (isItemHighlighted() && enabled)
        {
            g.setColour (col (Role::hover));
            g.fillRoundedRectangle (r, m.radiusControl);
        }
        auto tile = r.removeFromLeft (r.getHeight()).reduced ((float) m.space1 + 1.0f);
        g.setColour (hue.withAlpha (enabled ? 0.18f : 0.07f));
        g.fillRoundedRectangle (tile, m.radiusControl);
        g.setColour (hue.withAlpha (enabled ? 0.55f : 0.2f));
        g.drawRoundedRectangle (tile.reduced (0.5f), m.radiusControl, 1.0f);
        drawIcon (g, icon, tile.reduced (tile.getWidth() * 0.24f), enabled ? hue : col (Role::textDisabled));
        r.removeFromLeft ((float) m.space2);
        if (hasSub)
            drawIcon (g, Icon::chevronRight, r.removeFromRight (20.0f).withSizeKeepingCentre (12.0f, 12.0f), col (Role::textSecondary));
        auto top = r.removeFromTop (r.getHeight() * 0.52f);
        g.setFont (t.body (true));
        g.setColour (enabled ? col (Role::text) : col (Role::textDisabled));
        g.drawFittedText (title, top.toNearestInt(), juce::Justification::bottomLeft, 1, 0.9f);
        g.setFont (t.small());
        g.setColour (enabled ? col (Role::textSecondary) : col (Role::textDisabled));
        g.drawText (detail, r, juce::Justification::topLeft, true);
    }

private:
    Icon icon;
    juce::Colour hue;
    juce::String title, detail;
    bool hasSub, enabled;
};

/** Add-menu category order: voice effects first, plumbing last. */
int categoryRank (const juce::String& c)
{
    static const juce::StringArray order { "Pitch", "Character", "Space", "Modulation", "Dynamics", "Cleanup",
                                           "EQ", "Utility", "Mix", "Source", "IO", "Effect" };
    const int i = order.indexOf (c);
    return i < 0 ? order.size() : i;
}

juce::String categoryLabel (const juce::String& c)
{
    if (c == "IO") return "Input / Output";
    if (c == "Effect") return "Neural (coming soon)";
    return c;
}

/** Node types added recently (most recent first, this session). */
std::vector<std::string>& recentNodeTypes()
{
    static std::vector<std::string> recent;
    return recent;
}

} // namespace

//==============================================================================
class GraphEditor::Canvas final : public juce::Component,
                                  public juce::TooltipClient
{
public:
    explicit Canvas (GraphEditor& e) : editor (e)
    {
        setWantsKeyboardFocus (true);
        setTitle ("Graph canvas");
        setDescription ("Nodes and connections of the live voice. Arrows move the selection, Delete removes it.");
    }

    struct Runtime
    {
        bool running = false, skipped = false, bypassable = false;
        int latency = 0, creative = 0;
    };
    std::map<std::string, Runtime> runtime;
    std::map<std::pair<std::string, std::string>, int> alignment;   // (from node, to node) -> samples
    double sampleRate = 48000.0;
    std::optional<Connection> selectedWire;

    // View transform: screen = world * zoom + offset
    float zoom = 1.0f;
    juce::Point<float> offset { 40.0f, 200.0f };
    bool userMovedView = false;

    juce::Point<float> toScreen (juce::Point<float> w) const { return w * zoom + offset; }
    juce::Point<float> toWorld (juce::Point<float> s) const { return (s - offset) / zoom; }

    juce::Rectangle<float> boxOf (const NodeSpec& n) const
    {
        const auto& m = metrics();
        return juce::Rectangle<float> (n.x, n.y, m.graphNodeWidth, m.graphNodeHeight) * zoom + offset;
    }
    juce::Point<float> portPos (const NodeSpec& n, bool output, int port) const
    {
        const auto box = boxOf (n);
        const int count = output ? numOutputs (n.type) : numInputs (n.type);
        const float y = box.getY() + box.getHeight() * (float) (port + 1) / (float) (count + 1);
        return { output ? box.getRight() : box.getX(), y };
    }

    struct PortHit
    {
        std::string node;
        int port = 0;
        bool output = false;
    };

    std::optional<PortHit> portAt (juce::Point<float> p) const
    {
        const float r = metrics().graphPortHit * juce::jmax (0.7f, zoom);
        for (auto it = doc().nodes.rbegin(); it != doc().nodes.rend(); ++it)
        {
            for (int i = 0; i < numOutputs (it->type); ++i)
                if (portPos (*it, true, i).getDistanceFrom (p) <= r)
                    return PortHit { it->id, i, true };
            for (int i = 0; i < numInputs (it->type); ++i)
                if (portPos (*it, false, i).getDistanceFrom (p) <= r)
                    return PortHit { it->id, i, false };
        }
        return std::nullopt;
    }

    const NodeSpec* nodeAt (juce::Point<float> p) const
    {
        for (auto it = doc().nodes.rbegin(); it != doc().nodes.rend(); ++it)
            if (boxOf (*it).contains (p))
                return &*it;
        return nullptr;
    }

    juce::Path wirePath (juce::Point<float> p0, juce::Point<float> p1) const
    {
        juce::Path w;
        w.startNewSubPath (p0);
        const float dx = juce::jmax (40.0f * zoom, std::abs (p1.x - p0.x) * 0.5f);
        w.cubicTo (p0.translated (dx, 0.0f), p1.translated (-dx, 0.0f), p1);
        return w;
    }

    std::optional<Connection> wireAt (juce::Point<float> p) const
    {
        for (const auto& c : doc().connections)
        {
            const auto* a = doc().findNode (c.from.node);
            const auto* b = doc().findNode (c.to.node);
            if (a == nullptr || b == nullptr)
                continue;
            const auto path = wirePath (portPos (*a, true, c.from.port), portPos (*b, false, c.to.port));
            juce::Point<float> nearest;
            path.getNearestPoint (p, nearest);
            if (nearest.getDistanceFrom (p) <= 6.0f)
                return c;
        }
        return std::nullopt;
    }

    const NodeGraph& doc() const { return editor.doc.graph(); }

    void fit()
    {
        if (doc().nodes.empty() || getWidth() <= 0)
            return;
        const auto& m = metrics();
        juce::Rectangle<float> bounds;
        for (const auto& n : doc().nodes)
        {
            const juce::Rectangle<float> r (n.x, n.y, m.graphNodeWidth, m.graphNodeHeight);
            bounds = bounds.isEmpty() ? r : bounds.getUnion (r);
        }
        const auto area = getLocalBounds().toFloat().reduced ((float) m.space5, (float) m.space6 + (float) m.space4);
        const float fitZoom = juce::jmin (area.getWidth() / bounds.getWidth(), area.getHeight() / bounds.getHeight());
        zoom = juce::jlimit (m.graphFitMinZoom, 1.1f, fitZoom);
        offset = area.getCentre() - bounds.getCentre() * zoom;
        // Too wide to show readable: start at the left (the microphone side);
        // the rest is a pan away. Same for height.
        if (bounds.getWidth() * zoom > area.getWidth())
            offset.x = area.getX() - bounds.getX() * zoom;
        if (bounds.getHeight() * zoom > area.getHeight())
            offset.y = area.getY() - bounds.getY() * zoom;
        repaint();
    }

    // -------------------------------------------------------------------------
    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::get();
        const auto& m = t.m();
        const auto bounds = getLocalBounds().toFloat();
        g.setColour (col (Role::window));
        g.fillRoundedRectangle (bounds, m.radiusCard);

        // Dot grid (world-anchored)
        {
            juce::Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (getLocalBounds());
            const float step = m.graphGrid * zoom;
            if (step >= 8.0f)
            {
                g.setColour (col (Role::divider).withAlpha (0.8f));
                const float x0 = std::fmod (offset.x, step), y0 = std::fmod (offset.y, step);
                for (float x = x0; x < bounds.getRight(); x += step)
                    for (float y = y0; y < bounds.getBottom(); y += step)
                        g.fillRect (x, y, 1.5f, 1.5f);
            }
        }

        const auto& graph = doc();
        std::set<std::string> issueNodes;
        for (const auto& i : editor.issues)
            if (! i.nodeId.empty())
                issueNodes.insert (i.nodeId);

        // Wires
        for (const auto& c : graph.connections)
        {
            const auto* a = graph.findNode (c.from.node);
            const auto* b = graph.findNode (c.to.node);
            if (a == nullptr || b == nullptr)
                continue;
            const auto p0 = portPos (*a, true, c.from.port), p1 = portPos (*b, false, c.to.port);
            const auto path = wirePath (p0, p1);
            const bool sel = selectedWire && *selectedWire == c;
            g.setColour (sel ? col (Role::accent) : col (Role::textSecondary).withAlpha (0.75f));
            g.strokePath (path, juce::PathStrokeType ((sel ? 2.6f : m.graphWireWidth) * juce::jmax (0.75f, zoom)));

            // Alignment badge: the delay added to line this path up.
            const auto al = alignment.find ({ c.from.node, c.to.node });
            if (al != alignment.end() && al->second > 0)
            {
                const auto mid = path.getPointAlongPath (path.getLength() * 0.5f);
                const auto text = "+" + msText (al->second, sampleRate) + " aligned";
                g.setFont (t.small());
                const float w = (float) juce::GlyphArrangement::getStringWidthInt (t.small(), text) + (float) m.space3;
                const auto pill = juce::Rectangle<float> (w, (float) m.captionHeight).withCentre (mid);
                g.setColour (col (Role::panel));
                g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
                g.setColour (col (Role::divider));
                g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
                g.setColour (col (Role::textSecondary));
                g.drawText (text, pill, juce::Justification::centred);
            }
        }

        // Rubber band while connecting
        if (dragPort)
        {
            const auto* n = graph.findNode (dragPort->node);
            if (n != nullptr)
            {
                const auto p = portPos (*n, dragPort->output, dragPort->port);
                const auto path = dragPort->output ? wirePath (p, dragTo) : wirePath (dragTo, p);
                g.setColour (col (Role::accent));
                g.strokePath (path, juce::PathStrokeType (2.2f * juce::jmax (0.75f, zoom)));
            }
        }

        // Nodes
        for (const auto& n : graph.nodes)
            paintNode (g, n, issueNodes.count (n.id) != 0);

        // Nodes beyond an edge: fade that edge so it reads as "more this way".
        if (! graph.nodes.empty())
        {
            juce::Rectangle<float> content;
            for (const auto& n : graph.nodes)
                content = content.isEmpty() ? boxOf (n) : content.getUnion (boxOf (n));
            const auto edge = (float) m.space6;
            const auto bg = col (Role::window);
            auto fade = [&] (juce::Rectangle<float> r, juce::Point<float> from, juce::Point<float> to)
            {
                g.setGradientFill (juce::ColourGradient (bg, from, bg.withAlpha (0.0f), to, false));
                g.fillRect (r);
            };
            if (content.getRight() > bounds.getRight())
                fade (bounds.withLeft (bounds.getRight() - edge), { bounds.getRight(), 0.0f }, { bounds.getRight() - edge, 0.0f });
            if (content.getX() < bounds.getX())
                fade (bounds.withWidth (edge), { bounds.getX(), 0.0f }, { bounds.getX() + edge, 0.0f });
            if (content.getBottom() > bounds.getBottom())
                fade (bounds.withTop (bounds.getBottom() - edge), { 0.0f, bounds.getBottom() }, { 0.0f, bounds.getBottom() - edge });
            if (content.getY() < bounds.getY())
                fade (bounds.withHeight (edge), { 0.0f, bounds.getY() }, { 0.0f, bounds.getY() + edge });
        }

        // Empty state
        if (graph.nodes.empty())
        {
            g.setColour (col (Role::textSecondary));
            g.setFont (t.body());
            g.drawFittedText ("Empty graph. Pick a template, or right-click to add a Microphone and an Output.",
                              getLocalBounds().reduced (m.space6), juce::Justification::centred, 3);
        }

        paintLiveBadge (g);
        paintStatus (g);
    }

    /** Top-left pill: Live / Not applied, node count, latency. */
    void paintLiveBadge (juce::Graphics& g)
    {
        const auto& t = Theme::get();
        const auto& m = t.m();
        const auto text = editor.statusText();
        const bool bad = GraphRules::hasErrors (editor.issues) || editor.applyError.isNotEmpty();
        const float w = juce::GlyphArrangement::getStringWidth (t.small(), text) + (float) (m.space4 + m.space3 + m.space2);
        auto pill = juce::Rectangle<float> ((float) m.space3, (float) m.space3, w, (float) m.captionHeight + (float) m.space1);
        g.setColour (col (Role::panel).withAlpha (0.92f));
        g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
        auto inner = pill.reduced ((float) m.space2, 0.0f);
        g.setColour (col (bad ? Role::danger : Role::success));
        g.fillEllipse (inner.removeFromLeft (8.0f).withSizeKeepingCentre (8.0f, 8.0f));
        inner.removeFromLeft ((float) m.space2);
        g.setColour (col (Role::textSecondary));
        g.setFont (t.small());
        g.drawText (text, inner, juce::Justification::centredLeft, false);
    }

    void paintNode (juce::Graphics& g, const NodeSpec& n, bool hasIssue)
    {
        const auto& t = Theme::get();
        const auto& m = t.m();
        const auto box = boxOf (n);
        const auto rt = runtime.count (n.id) != 0 ? runtime.at (n.id) : Runtime {};
        const bool selected = editor.selection.count (n.id) != 0;
        const bool off = n.bypassed || (rt.running && rt.skipped);
        const float r = m.radiusCard * zoom;

        g.setColour (col (Role::shadow).withAlpha (0.25f));
        g.fillRoundedRectangle (box.translated (0.0f, 2.0f * zoom), r);
        g.setColour (col (Role::raised));
        g.fillRoundedRectangle (box, r);
        // Outline in the node's category hue (dimmed when off); selection adds
        // an accent ring just outside it, problems turn the outline red.
        const auto hue = t.nodeTypeHue (n.type);
        const auto border = hasIssue ? col (Role::danger) : off ? hue.withAlpha (0.35f) : hue;
        if (selected)
        {
            const float gap = 3.0f * juce::jmax (0.8f, zoom);
            g.setColour (col (Role::accent));
            g.drawRoundedRectangle (box.expanded (gap), r + gap, 2.0f * juce::jmax (0.8f, zoom));
        }
        g.setColour (border);
        g.drawRoundedRectangle (box.reduced (0.75f), r, (hasIssue ? 2.2f : 1.5f) * juce::jmax (0.8f, zoom));

        // Text keeps a readable minimum size when zoomed out (semantic zoom):
        // the second line and port labels are dropped when the box gets small.
        {
            const float minPx = m.graphMinTextPx;
            const auto nameFont = t.body (true).withHeight (juce::jmax (minPx, m.fontBody * zoom));
            const auto smallFont = t.small().withHeight (juce::jmax (minPx, m.fontSmall * zoom));
            const float padX = juce::jmax (4.0f, (float) m.space2 * zoom), padY = juce::jmax (2.0f, (float) m.space2 * zoom);
            auto inner = box.reduced (padX, padY);
            const bool twoLines = box.getHeight() >= nameFont.getHeight() + smallFont.getHeight() + padY * 2.0f + 2.0f;
            auto top = twoLines ? inner.removeFromTop (inner.getHeight() * 0.5f) : inner;
            const float icon = juce::jmax (9.0f, m.iconSmall * zoom);
            if (box.getWidth() >= 70.0f)
            {
                drawIcon (g, iconForNodeType (n.type), top.removeFromLeft (icon + 2.0f).withSizeKeepingCentre (icon, icon),
                          off ? col (Role::textDisabled) : hue);
                top.removeFromLeft (juce::jmax (2.0f, (float) m.space1 * zoom));
            }
            g.setColour (off ? col (Role::textSecondary) : col (Role::text));
            g.setFont (nameFont);
            g.drawFittedText (GraphDocument::displayName (doc(), n), top.toNearestInt(), juce::Justification::centredLeft, 1, 0.75f);

            if (twoLines)
            {
                juce::String info;
                if (! rt.running)
                    info = "not running";
                else if (n.bypassed)
                    info = "off (skipped)";
                else if (rt.skipped)
                    info = "skipped";
                else if (rt.latency > 0)
                    info = "latency " + msText (rt.latency, sampleRate);
                else if (rt.creative > 0)
                    info = "offset " + msText (rt.creative, sampleRate);
                g.setFont (smallFont);
                g.setColour (! rt.running ? col (Role::warning) : col (Role::textSecondary));
                g.drawFittedText (info, inner.toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);
            }

            // Input port labels (A / B, Voice / Soundboard) just outside the box.
            if (zoom >= 0.6f && numInputs (n.type) >= 2 && n.type != "mixer")   // mixer: see the port tooltip
            {
                g.setFont (smallFont);
                g.setColour (col (Role::textSecondary));
                for (int i = 0; i < numInputs (n.type); ++i)
                {
                    const auto label = GraphDocument::inputPortName (n.type, i);
                    if (label.empty())
                        continue;
                    const auto p = portPos (n, false, i);
                    const auto text = label == "Soundboard" ? juce::String ("SB") : juce::String (label);
                    g.drawText (text, juce::Rectangle<float> (p.x - 30.0f, p.y - 15.0f, 26.0f, 12.0f), juce::Justification::centredRight);
                }
            }
        }

        // Ports
        const float pr = m.graphPortRadius * juce::jmax (0.75f, zoom);
        auto portDot = [&] (juce::Point<float> p, bool connected, bool highlight)
        {
            const auto rect = juce::Rectangle<float> (pr * 2.0f, pr * 2.0f).withCentre (p);
            g.setColour (highlight ? col (Role::accent) : connected ? col (Role::textSecondary) : col (Role::panel));
            g.fillEllipse (rect);
            g.setColour (highlight ? col (Role::accent) : col (Role::textSecondary));
            g.drawEllipse (rect, 1.2f);
        };
        for (int i = 0; i < numInputs (n.type); ++i)
        {
            const bool connected = std::any_of (doc().connections.begin(), doc().connections.end(),
                                                [&] (const Connection& c) { return c.to.node == n.id && c.to.port == i; });
            const bool hl = hoverPort && hoverPort->node == n.id && ! hoverPort->output && hoverPort->port == i;
            portDot (portPos (n, false, i), connected, hl);
        }
        for (int i = 0; i < numOutputs (n.type); ++i)
        {
            const bool connected = std::any_of (doc().connections.begin(), doc().connections.end(),
                                                [&] (const Connection& c) { return c.from.node == n.id && c.from.port == i; });
            const bool hl = hoverPort && hoverPort->node == n.id && hoverPort->output && hoverPort->port == i;
            portDot (portPos (n, true, i), connected, hl);
        }
    }

    void paintStatus (juce::Graphics& g)
    {
        const auto& t = Theme::get();
        const auto& m = t.m();
        juce::StringArray lines;
        std::vector<Role> roles;
        const bool errors = GraphRules::hasErrors (editor.issues) || editor.applyError.isNotEmpty();
        if (editor.applyError.isNotEmpty())
        {
            lines.add ("Not applied: " + editor.applyError + " Your voice keeps the last working graph.");
            roles.push_back (Role::danger);
        }
        for (const auto& i : editor.issues)
        {
            if (i.level == GraphIssue::Level::error)
                lines.add ("Not applied: " + juce::String (i.message) + (lines.isEmpty() ? " Your voice keeps the last working graph." : ""));
            else
                lines.add (juce::String (i.message));
            roles.push_back (i.level == GraphIssue::Level::error ? Role::danger : Role::warning);
        }
        if (! errors && editor.engine.getGraphProblem().isNotEmpty())
        {
            lines.add (editor.engine.getGraphProblem());
            roles.push_back (Role::warning);
        }
        if (lines.isEmpty())
            return;
        const float lineH = (float) m.captionHeight + (float) m.space1;
        auto area = getLocalBounds().toFloat().reduced ((float) m.space3);
        auto panel = area.removeFromBottom (lineH * (float) lines.size() + (float) m.space2 * 2.0f);
        g.setColour (col (Role::panel).withAlpha (0.94f));
        g.fillRoundedRectangle (panel, m.radiusControl);
        g.setColour (col (errors ? Role::danger : Role::warning).withAlpha (0.7f));
        g.drawRoundedRectangle (panel.reduced (0.5f), m.radiusControl, 1.0f);
        auto text = panel.reduced ((float) m.space3, (float) m.space2);
        g.setFont (t.small());
        for (int i = 0; i < lines.size(); ++i)
        {
            auto row = text.removeFromTop (lineH);
            drawIcon (g, roles[(size_t) i] == Role::danger ? Icon::warning : Icon::info,
                      row.removeFromLeft (lineH).withSizeKeepingCentre (m.iconSmall, m.iconSmall), col (roles[(size_t) i]));
            g.setColour (col (Role::text));
            g.drawFittedText (lines[i], row.toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
        }
    }

    // -------------------------------------------------------------------------
    void mouseMove (const juce::MouseEvent& e) override
    {
        auto hp = portAt (e.position);
        const bool changed = hp.has_value() != hoverPort.has_value()
                             || (hp && hoverPort && (hp->node != hoverPort->node || hp->port != hoverPort->port || hp->output != hoverPort->output));
        hoverPort = hp;
        setMouseCursor (hp ? juce::MouseCursor::CrosshairCursor
                           : nodeAt (e.position) != nullptr ? juce::MouseCursor::DraggingHandCursor
                                                            : juce::MouseCursor::NormalCursor);
        if (changed)
            repaint();
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoverPort)
        {
            hoverPort.reset();
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        mode = Mode::none;
        if (e.mods.isPopupMenu())
        {
            showContextMenu (e.position);
            return;
        }
        if (auto p = portAt (e.position))
        {
            // Dragging from a connected input picks the wire up (to move it).
            if (! p->output)
                for (const auto& c : doc().connections)
                    if (c.to.node == p->node && c.to.port == p->port)
                    {
                        editor.doc.disconnect (c);
                        editor.commit();
                        dragPort = PortHit { c.from.node, c.from.port, true };
                        dragTo = e.position;
                        mode = Mode::connecting;
                        return;
                    }
            dragPort = p;
            dragTo = e.position;
            mode = Mode::connecting;
            return;
        }
        if (const auto* n = nodeAt (e.position))
        {
            selectedWire.reset();
            const auto id = n->id;
            if (e.mods.isShiftDown() || e.mods.isCommandDown())
            {
                if (! editor.selection.erase (id))
                    editor.selection.insert (id);
            }
            else if (editor.selection.count (id) == 0)
            {
                editor.selection = { id };
            }
            dragStart = toWorld (e.position);
            startPositions.clear();
            for (const auto& s : editor.selection)
                if (const auto* sn = doc().findNode (s))
                    startPositions[s] = { sn->x, sn->y };
            mode = Mode::moving;
            editor.updateInspector();
            repaint();
            return;
        }
        if (auto w = wireAt (e.position))
        {
            selectedWire = w;
            editor.selection.clear();
            editor.updateInspector();
            repaint();
            return;
        }
        // Background: deselect and pan.
        selectedWire.reset();
        if (! editor.selection.empty())
        {
            editor.selection.clear();
            editor.updateInspector();
        }
        panStart = offset;
        mode = Mode::panning;
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (mode == Mode::connecting)
        {
            dragTo = e.position;
            hoverPort = portAt (e.position);
            repaint();
        }
        else if (mode == Mode::moving)
        {
            if (! editor.doc.inGesture())
            {
                if (e.getDistanceFromDragStart() < 3)
                    return;
                editor.doc.beginGesture ("Move");
            }
            const auto delta = toWorld (e.position) - dragStart;
            const float grid = metrics().graphGrid;
            std::map<std::string, std::pair<float, float>> pos;
            for (const auto& [id, p] : startPositions)
            {
                float x = p.first + delta.x, y = p.second + delta.y;
                if (! e.mods.isAltDown())
                {
                    x = std::round (x / grid) * grid;
                    y = std::round (y / grid) * grid;
                }
                pos[id] = { x, y };
            }
            editor.doc.moveNodes (pos);
            repaint();
        }
        else if (mode == Mode::panning)
        {
            offset = panStart + e.getOffsetFromDragStart().toFloat();
            userMovedView = true;
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (mode == Mode::connecting && dragPort)
        {
            const auto target = portAt (e.position);
            if (target && target->output != dragPort->output)
            {
                const auto from = dragPort->output ? PortRef { dragPort->node, dragPort->port } : PortRef { target->node, target->port };
                const auto to = dragPort->output ? PortRef { target->node, target->port } : PortRef { dragPort->node, dragPort->port };
                std::string why;
                if (editor.doc.connect (from, to, &why))
                    editor.commit();
                else
                    editor.dialogs.message ("Can't connect", juce::String (why));
            }
            dragPort.reset();
            repaint();
        }
        else if (mode == Mode::moving && editor.doc.inGesture())
        {
            editor.doc.endGesture();
            editor.commit();
        }
        mode = Mode::none;
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (nodeAt (e.position) == nullptr && portAt (e.position) == std::nullopt)
            showAddMenu (e.position);
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        const auto& m = metrics();
        const auto anchor = toWorld (e.position);
        zoom = juce::jlimit (m.graphZoomMin, m.graphZoomMax, zoom * std::pow (1.15f, w.deltaY * 4.0f));
        offset = e.position - anchor * zoom;
        userMovedView = true;
        repaint();
    }

    void mouseMagnify (const juce::MouseEvent& e, float scale) override
    {
        const auto& m = metrics();
        const auto anchor = toWorld (e.position);
        zoom = juce::jlimit (m.graphZoomMin, m.graphZoomMax, zoom * scale);
        offset = e.position - anchor * zoom;
        userMovedView = true;
        repaint();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        const auto mods = k.getModifiers();
        const int code = k.getKeyCode();
        if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)
        {
            deleteSelection();
            return true;
        }
        if (mods.isCommandDown() && (code == 'Z' || code == 'z'))
        {
            if (mods.isShiftDown() ? editor.doc.redo() : editor.doc.undo())
                editor.commit();
            return true;
        }
        if (mods.isCommandDown() && (code == 'Y' || code == 'y'))
        {
            if (editor.doc.redo())
                editor.commit();
            return true;
        }
        if (mods.isCommandDown() && (code == 'D' || code == 'd'))
        {
            duplicateSelection();
            return true;
        }
        if (mods.isCommandDown() && (code == 'A' || code == 'a'))
        {
            editor.selection.clear();
            for (const auto& n : doc().nodes)
                editor.selection.insert (n.id);
            editor.updateInspector();
            repaint();
            return true;
        }
        if (! mods.isAnyModifierKeyDown() && (code == 'F' || code == 'f'))
        {
            fit();
            return true;
        }
        if (code == juce::KeyPress::escapeKey && (! editor.selection.empty() || selectedWire || dragPort))
        {
            editor.selection.clear();
            selectedWire.reset();
            dragPort.reset();
            mode = Mode::none;
            editor.updateInspector();
            repaint();
            return true;
        }
        const int dx = code == juce::KeyPress::leftKey ? -1 : code == juce::KeyPress::rightKey ? 1 : 0;
        const int dy = code == juce::KeyPress::upKey ? -1 : code == juce::KeyPress::downKey ? 1 : 0;
        if ((dx != 0 || dy != 0) && ! editor.selection.empty() && ! mods.isCommandDown())
        {
            const float step = metrics().graphGrid * (mods.isShiftDown() ? 4.0f : 1.0f);
            std::map<std::string, std::pair<float, float>> pos;
            for (const auto& id : editor.selection)
                if (const auto* n = doc().findNode (id))
                    pos[id] = { n->x + (float) dx * step, n->y + (float) dy * step };
            if (editor.doc.moveNodes (pos))
                editor.commit();
            return true;
        }
        return false;
    }

    void deleteSelection()
    {
        if (selectedWire)
        {
            if (editor.doc.disconnect (*selectedWire))
                editor.commit();
            selectedWire.reset();
            return;
        }
        if (editor.selection.empty())
            return;
        if (editor.doc.removeNodes ({ editor.selection.begin(), editor.selection.end() }))
        {
            editor.selection.clear();
            editor.commit();
        }
    }

    void duplicateSelection()
    {
        const auto fresh = editor.doc.duplicate ({ editor.selection.begin(), editor.selection.end() }, metrics().graphGrid * 2.0f);
        if (! fresh.empty())
        {
            editor.selection = { fresh.begin(), fresh.end() };
            editor.commit();
        }
    }

    /** The add-node menu (right-click on the background, double-click, the
        toolbar's Add node). Recently added types first, then one submenu per
        category; each row has the node's icon in its category hue and a short
        description. `at` = where the node goes (canvas coordinates);
        `target` = component to anchor the menu to (default: the mouse point). */
    void showAddMenu (juce::Point<float> at, juce::Component* target = nullptr)
    {
        const auto entries = catalogueEntries (builtinNodeRegistry(), false);
        auto ids = std::make_shared<std::vector<std::string>>();
        const auto& t = Theme::get();
        auto row = [&] (const CatalogueEntry& e, bool withCategory)
        {
            ids->push_back (e.id.toStdString());
            juce::PopupMenu::Item item;
            item.itemID = (int) ids->size();
            item.text = e.name;
            item.isEnabled = e.enabled;
            const auto desc = e.enabled ? e.description.upToFirstOccurrenceOf (". Zero latency", false, false)
                                        : juce::String ("Coming soon");
            item.customComponent = new NodeMenuRow (e.icon, t.nodeHue (e.category), e.name,
                                                    withCategory ? categoryLabel (e.category) + " - " + desc : desc, false, e.enabled);
            return item;
        };

        juce::PopupMenu menu;
        menu.addSectionHeader ("Add node");
        int recentShown = 0;
        for (const auto& type : recentNodeTypes())
            for (const auto& e : entries)
                if (e.id == juce::String (type) && e.enabled && recentShown < 3)
                {
                    menu.addItem (row (e, true));
                    ++recentShown;
                }
        if (recentShown > 0)
            menu.addSeparator();

        juce::StringArray cats;
        for (const auto& e : entries)
            cats.addIfNotAlreadyThere (e.category);
        std::stable_sort (cats.begin(), cats.end(), [] (const juce::String& x, const juce::String& y)
                          { return categoryRank (x) < categoryRank (y); });
        for (const auto& cat : cats)
        {
            juce::PopupMenu sub;
            juce::StringArray names;
            Icon icon = Icon::graph;
            bool anyEnabled = false;
            for (const auto& e : entries)
                if (e.category == cat)
                {
                    if (names.isEmpty())
                        icon = e.icon;
                    names.add (e.name.upToFirstOccurrenceOf (" (", false, false));
                    anyEnabled = anyEnabled || e.enabled;
                    sub.addItem (row (e, false));
                }
            juce::PopupMenu::Item item;
            item.text = categoryLabel (cat);
            item.subMenu = std::make_unique<juce::PopupMenu> (std::move (sub));
            item.customComponent = new NodeMenuRow (icon, t.nodeHue (cat), categoryLabel (cat), names.joinIntoString (", "), true, anyEnabled);
            menu.addItem (std::move (item));
        }

        const auto world = toWorld (at);
        auto options = juce::PopupMenu::Options();
        options = target != nullptr ? options.withTargetComponent (target)
                                    : options.withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> (1, 1).withPosition (at.toInt())));
        menu.showMenuAsync (options.withMinimumWidth (240),
                            [safe = juce::Component::SafePointer<Canvas> (this), ids, world] (int r)
                            {
                                if (safe == nullptr || r <= 0 || r > (int) ids->size())
                                    return;
                                const auto type = (*ids)[(size_t) r - 1];
                                auto& recent = recentNodeTypes();
                                recent.erase (std::remove (recent.begin(), recent.end(), type), recent.end());
                                recent.insert (recent.begin(), type);
                                safe->editor.addNodeAt (type, world);
                            });
    }

    void showContextMenu (juce::Point<float> at)
    {
        if (const auto* n = nodeAt (at))
        {
            const auto id = n->id;
            if (editor.selection.count (id) == 0)
                editor.selection = { id };
            editor.updateInspector();
            repaint();
            const auto rt = runtime.count (id) != 0 ? runtime.at (id) : Runtime {};
            juce::PopupMenu menu;
            menu.addItem (1, n->bypassed ? "Switch on" : "Switch off", rt.bypassable || n->bypassed);
            menu.addItem (2, "Duplicate", n->type != "output" && n->type != "soundboard_source");
            menu.addItem (3, "Disconnect all");
            menu.addSeparator();
            menu.addItem (4, "Delete");
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> (1, 1).withPosition (at.toInt()))),
                                [safe = juce::Component::SafePointer<Canvas> (this), id, bypassed = n->bypassed] (int r)
                                {
                                    if (safe == nullptr)
                                        return;
                                    auto& ed = safe->editor;
                                    if ((r == 1 && ed.doc.setBypassed (id, ! bypassed)) || (r == 3 && ed.doc.disconnectAll (id)))
                                        ed.commit();
                                    else if (r == 2)
                                        safe->duplicateSelection();
                                    else if (r == 4)
                                        safe->deleteSelection();
                                });
            return;
        }
        if (auto w = wireAt (at))
        {
            selectedWire = w;
            repaint();
            juce::PopupMenu menu;
            menu.addItem (1, "Delete connection");
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> (1, 1).withPosition (at.toInt()))),
                                [safe = juce::Component::SafePointer<Canvas> (this), c = *w] (int r)
                                {
                                    if (safe != nullptr && r == 1 && safe->editor.doc.disconnect (c))
                                        safe->editor.commit();
                                });
            return;
        }
        showAddMenu (at);
    }

    juce::String getTooltip() override
    {
        const auto p = getMouseXYRelative().toFloat();
        if (auto hp = portAt (p))
        {
            const auto* n = doc().findNode (hp->node);
            const auto name = n != nullptr ? juce::String (GraphDocument::inputPortName (n->type, hp->port)) : juce::String();
            return hp->output ? "Output: drag to an input to connect"
                              : "Input" + (name.isNotEmpty() ? " " + name : juce::String())
                                    + ": takes one wire. Connecting another replaces it; drag from here to move the wire."
                                    " To mix signals, use an Add or Blend node.";
        }
        if (const auto* n = nodeAt (p))
            if (const auto* info = builtinNodeRegistry().find (n->type))
                return info->description;
        return {};
    }

    std::optional<PortHit> hoverPort, dragPort;
    juce::Point<float> dragTo;

private:
    enum class Mode { none, connecting, moving, panning };
    Mode mode = Mode::none;
    GraphEditor& editor;
    juce::Point<float> dragStart, panStart;
    std::map<std::string, std::pair<float, float>> startPositions;
};

//==============================================================================
GraphEditor::GraphEditor (AudioEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    canvas = std::make_unique<Canvas> (*this);
    inspector = std::make_unique<EffectInspector>();

    inspectorCard.addAndMakeVisible (nodeTitle);
    inspectorCard.addAndMakeVisible (nodeInfo);
    inspectorCard.addChildComponent (*inspector);
    inspectorCard.addChildComponent (bypassButton);
    inspectorCard.addChildComponent (deleteButton);
    nodeInfo.setJustification (juce::Justification::topLeft);
    addAndMakeVisible (*canvas);
    addAndMakeVisible (inspectorCard);

    undoButton.setTooltip ("Undo (Ctrl+Z)");
    redoButton.setTooltip ("Redo (Ctrl+Y)");
    templatesButton.setTooltip ("Start from a ready-made graph (undoable)");
    importButton.setTooltip ("Load a graph from a JSON file");
    exportButton.setTooltip ("Save this graph as a JSON file");
    arrangeButton.setTooltip ("Line the nodes up in columns by signal flow");
    fitButton.setTooltip ("Show the whole graph (F)");
    addButton.setTooltip ("Add a node (or right-click the canvas)");
    newButton.setTooltip ("Start over: clear the graph or begin from the simple chain (undoable)");
    addButton.onClick = [this]
    {
        // New nodes go near the middle of the view, staggered so repeated adds don't stack.
        const auto& m = metrics();
        const float step = m.graphGrid * (float) (addCount++ % 5);
        const auto at = canvas->getLocalBounds().getCentre().toFloat()
                        + juce::Point<float> (step - m.graphNodeWidth * 0.5f, step - m.graphNodeHeight * 0.5f) * canvas->zoom;
        canvas->showAddMenu (at, &addButton);
    };
    newButton.onClick = [this] { newGraph(); };
    undoButton.onClick = [this] { if (doc.undo()) commit(); };
    redoButton.onClick = [this] { if (doc.redo()) commit(); };
    templatesButton.onClick = [this] { showTemplatesMenu(); };
    importButton.onClick = [this] { importGraph(); };
    exportButton.onClick = [this] { exportGraph(); };
    arrangeButton.onClick = [this]
    {
        if (doc.autoArrange (metrics().graphNodeWidth + metrics().graphGrid * 2.0f, metrics().graphNodeHeight + metrics().graphGrid * 2.0f))
        {
            commit();
            canvas->fit();
        }
    };
    fitButton.onClick = [this] { canvas->fit(); };
    saveButton.setTooltip ("Save this graph to My Library as a voice (Ctrl+S)");
    saveButton.onClick = [this] { if (onSave) onSave(); };
    addAndMakeVisible (saveButton);
    bypassButton.onClick = [this]
    {
        if (const auto* n = doc.graph().findNode (inspectedId))
            if (doc.setBypassed (inspectedId, ! n->bypassed))
                commit();
    };
    deleteButton.onClick = [this] { canvas->deleteSelection(); };
    for (auto* b : std::initializer_list<juce::Component*> { &addButton, &newButton, &undoButton, &redoButton, &templatesButton,
                                                            &importButton, &exportButton, &arrangeButton, &fitButton })
        addAndMakeVisible (b);

    const auto live = engine.getGraphSnapshot();
    doc.reset (live);
    lastApplied = live;
    issues = GraphRules::check (live);
    refresh();
    updateToolbar();
    updateInspector();
}

GraphEditor::~GraphEditor() = default;

void GraphEditor::commit (bool notify)
{
    doc.syncValues (engine.getGraphSnapshot());
    issues = GraphRules::check (doc.graph());
    applyError.clear();
    if (! GraphRules::hasErrors (issues))
    {
        const auto err = engine.setCustomGraph (doc.graph());
        if (err.isEmpty())
            lastApplied = doc.graph();
        else
            applyError = err;
    }
    for (auto it = selection.begin(); it != selection.end();)
        it = doc.graph().findNode (*it) == nullptr ? selection.erase (it) : std::next (it);
    if (canvas->selectedWire
        && std::find (doc.graph().connections.begin(), doc.graph().connections.end(), *canvas->selectedWire) == doc.graph().connections.end())
        canvas->selectedWire.reset();
    refresh();
    updateToolbar();
    updateInspector();
    canvas->repaint();
    if (notify && onGraphChanged)
        onGraphChanged();
}

void GraphEditor::refresh()
{
    const auto live = engine.getGraphSnapshot();
    if (! sameLayout (live, lastApplied))
    {
        // The voice was changed outside the editor (Voice view, library):
        // follow it. (While the document has errors, `live` still equals
        // `lastApplied`, so the user's unfinished edit is kept.)
        doc.reset (live);
        lastApplied = live;
        issues = GraphRules::check (live);
        applyError.clear();
        selection.clear();
        updateToolbar();
        updateInspector();
        if (! canvas->userMovedView)
            canvas->fit();
    }
    else
    {
        doc.syncValues (live);
    }

    // Per-node runtime info and alignment (cheap; repaint only on change).
    auto& rt = engine.getGraph();
    std::map<std::string, Canvas::Runtime> info;
    for (const auto& n : doc.graph().nodes)
    {
        Canvas::Runtime r;
        if (auto node = rt.getNode (n.id); node != nullptr && lastApplied.findNode (n.id) != nullptr)
        {
            r.running = true;
            r.skipped = node->canSkip();
            r.bypassable = node->isBypassable();
            r.latency = node->getLatencySamples();
            r.creative = node->getCreativeDelaySamples();
        }
        info[n.id] = r;
    }
    std::map<std::pair<std::string, std::string>, int> align;
    if (const auto* plan = rt.getPlan())
        for (const auto& e : plan->getAppliedAlignment())
            align[{ e.connection.from.node, e.connection.to.node }] = e.samples;
    const double sr = rt.getSampleRate() > 0.0 ? rt.getSampleRate() : 48000.0;
    const bool changed = info.size() != canvas->runtime.size() || align != canvas->alignment || sr != canvas->sampleRate
                         || std::any_of (info.begin(), info.end(), [&] (const auto& kv)
                                         {
                                             auto it = canvas->runtime.find (kv.first);
                                             return it == canvas->runtime.end() || it->second.running != kv.second.running
                                                    || it->second.skipped != kv.second.skipped || it->second.latency != kv.second.latency
                                                    || it->second.creative != kv.second.creative;
                                         });
    canvas->runtime = std::move (info);
    canvas->alignment = std::move (align);
    canvas->sampleRate = sr;
    if (changed)
        canvas->repaint();
    if (inspector->isVisible())
    {
        inspector->setBufferSize (engine.getStatus().bufferSize);
        inspector->tick();
    }
    // A node created by the last edit may only now exist in the runtime.
    if (! inspectedId.empty() && inspector->getNode() == nullptr && rt.getNode (inspectedId) != nullptr)
        updateInspector();
    if (const auto st = statusText(); st != lastStatus)   // the canvas's top-left Live badge
    {
        lastStatus = st;
        canvas->repaint (0, 0, juce::jmin (canvas->getWidth(), 480), metrics().captionHeight + metrics().space4 * 2);
    }
}

void GraphEditor::updateToolbar()
{
    undoButton.setEnabled (doc.canUndo());
    redoButton.setEnabled (doc.canRedo());
    undoButton.setTooltip (doc.canUndo() ? "Undo " + juce::String (doc.undoName()).toLowerCase() + " (Ctrl+Z)" : juce::String ("Nothing to undo"));
    redoButton.setTooltip (doc.canRedo() ? "Redo " + juce::String (doc.redoName()).toLowerCase() + " (Ctrl+Y)" : juce::String ("Nothing to redo"));
}

void GraphEditor::updateInspector()
{
    const std::string id = selection.size() == 1 ? *selection.begin() : std::string();
    inspectedId = id;
    const auto* spec = doc.graph().findNode (id);
    auto node = spec != nullptr && lastApplied.findNode (id) != nullptr ? engine.getGraph().getNode (id) : nullptr;
    if (node != nullptr && (spec == nullptr || node->getTypeId() != spec->type))
        node = nullptr;

    if (spec == nullptr)
    {
        inspectorCard.setTitle ("Node");
        nodeTitle.setText (selection.empty() ? "Nothing selected" : juce::String ((int) selection.size()) + " nodes selected");
        nodeInfo.setText (selection.empty() ? "Click a node to see its settings. Drag from an output (right) to an input (left) to connect. "
                                              "An input takes one wire (a new one replaces it); mix signals with Add or Blend. Parallel paths are lined up automatically.\n\n"
                                              "Right-click empty space (or Add node) to add a node. Drag empty space to move around, mouse wheel to zoom, F to fit."
                                            : "Delete removes them; Ctrl+D duplicates them.");
        inspector->setNode (nullptr);
        inspector->setVisible (false);
        bypassButton.setVisible (false);
        deleteButton.setVisible (! selection.empty());
        resized();
        return;
    }
    const auto* info = builtinNodeRegistry().find (spec->type);
    inspectorCard.setTitle (info != nullptr ? juce::String (info->category) : juce::String ("Node"));
    nodeTitle.setText (GraphDocument::displayName (doc.graph(), *spec));
    juce::String text = info != nullptr ? juce::String (info->description) : juce::String();
    if (node == nullptr)
        text << (text.isEmpty() ? "" : "\n") << "Not running yet: fix the problem shown on the canvas to hear it.";
    nodeInfo.setText (text);
    const bool hasParams = node != nullptr && ! node->getParameterDescriptors().empty();
    if (inspector->getNode() != (hasParams ? node : nullptr))
    {
        inspector->setSampleRate (engine.getGraph().getSampleRate());
        inspector->setNode (hasParams ? node : nullptr);
    }
    inspector->setVisible (hasParams);
    bypassButton.setVisible (node != nullptr && node->isBypassable());
    bypassButton.setButtonText (spec->bypassed ? "Switch on" : "Switch off");
    deleteButton.setVisible (true);
    resized();
}

void GraphEditor::addNodeAt (const std::string& type, juce::Point<float> world)
{
    const float grid = metrics().graphGrid;
    const auto id = doc.addNode (type, std::round (world.x / grid) * grid, std::round (world.y / grid) * grid);
    if (id.empty())
        return;
    selection = { id };
    commit();
}

void GraphEditor::loadTemplate (const std::string& templateId)
{
    const auto* t = findGraphTemplate (templateId);
    if (t == nullptr)
        return;
    auto g = t->graph;
    // Keep the live mixer faders and limiter (the template doesn't own them).
    for (auto& n : g.nodes)
        if (n.type == "mixer" || n.type == "limiter")
            if (const auto* cur = doc.graph().findNode (n.id); cur != nullptr && cur->type == n.type)
                n.params = cur->params;
    std::string err;
    if (doc.importJson (g.toJson().toStdString(), &err))
    {
        selection.clear();
        commit();
        canvas->fit();
    }
}

std::unique_ptr<juce::Component> GraphEditor::createAddMenuPreview (const juce::String& openCategory)
{
    // Screenshots: the add menu's top level next to one open submenu, drawn
    // with the same rows and menu background as the real (pop-up) menu.
    class Preview final : public juce::Component
    {
    public:
        explicit Preview (const juce::String& open)
        {
            const auto entries = catalogueEntries (builtinNodeRegistry(), false);
            const auto& t = Theme::get();
            juce::StringArray cats;
            for (const auto& e : entries)
                cats.addIfNotAlreadyThere (e.category);
            std::stable_sort (cats.begin(), cats.end(), [] (const juce::String& x, const juce::String& y)
                              { return categoryRank (x) < categoryRank (y); });
            for (const auto& cat : cats)
            {
                juce::StringArray names;
                Icon icon = Icon::graph;
                bool anyEnabled = false;
                for (const auto& e : entries)
                    if (e.category == cat)
                    {
                        if (names.isEmpty())
                            icon = e.icon;
                        names.add (e.name.upToFirstOccurrenceOf (" (", false, false));
                        anyEnabled = anyEnabled || e.enabled;
                        if (cat == open)
                            sub.add (new NodeMenuRow (e.icon, t.nodeHue (e.category), e.name,
                                                      e.description.upToFirstOccurrenceOf (". Zero latency", false, false), false, e.enabled));
                    }
                top.add (new NodeMenuRow (icon, t.nodeHue (cat), categoryLabel (cat), names.joinIntoString (", "), true, anyEnabled));
                if (cat == open)
                    openRow = top.size() - 1;
            }
            for (auto* r : top) addAndMakeVisible (r);
            for (auto* r : sub) addAndMakeVisible (r);
            int w = 0, h = 0;
            widths (top, w, h);
            leftW = w + 8;
            leftH = h * top.size() + 8 + headerH;
            widths (sub, w, h);
            rightW = sub.isEmpty() ? 0 : w + 8;
            rightH = h * sub.size() + 8;
            rowH = h;
            setSize (leftW + (rightW > 0 ? rightW - 2 : 0), juce::jmax (leftH, rightH + headerH + openRow * rowH));
            int y = 4 + headerH;
            for (auto* r : top) { r->setBounds (4, y, leftW - 8, rowH); y += rowH; }
            y = 4 + headerH + openRow * rowH;
            for (auto* r : sub) { r->setBounds (leftW + 2, y, rightW - 8, rowH); y += rowH; }
        }
        void paint (juce::Graphics& g) override
        {
            auto& lf = getLookAndFeel();
            {
                juce::Graphics::ScopedSaveState s (g);
                g.reduceClipRegion (0, 0, leftW, leftH);   // the background uses fillAll
                lf.drawPopupMenuBackground (g, leftW, leftH);
                lf.drawPopupMenuSectionHeader (g, { 4, 4, leftW - 8, headerH }, "Add node");
                if (openRow >= 0)
                {
                    g.setColour (col (Role::hover));
                    g.fillRoundedRectangle (top[openRow]->getBounds().toFloat().reduced (metrics().space1, 1.0f), metrics().radiusControl);
                }
            }
            if (rightW > 0)
            {
                juce::Graphics::ScopedSaveState s (g);
                g.setOrigin (leftW - 2, headerH + openRow * rowH);
                g.reduceClipRegion (0, 0, rightW, rightH);   // the background uses fillAll
                lf.drawPopupMenuBackground (g, rightW, rightH);
            }
        }

    private:
        static void widths (const juce::OwnedArray<NodeMenuRow>& rows, int& w, int& h)
        {
            w = 0;
            h = 0;
            for (auto* r : rows)
            {
                int rw = 0, rh = 0;
                r->getIdealSize (rw, rh);
                w = juce::jmax (w, rw);
                h = juce::jmax (h, rh);
            }
        }
        juce::OwnedArray<NodeMenuRow> top, sub;
        int leftW = 0, leftH = 0, rightW = 0, rightH = 0, rowH = 0, openRow = -1;
        const int headerH = 22;
    };
    return std::make_unique<Preview> (openCategory);
}

void GraphEditor::newGraph()
{
    // Two starts: a clear canvas (Microphone -> Output) or the simple chain
    // (with the soundboard, mixer and limiter). Both are one undo step.
    auto text = std::make_unique<TextLabel> ("Clear leaves just Microphone -> Output (the soundboard is silent until you "
                                             "add its node). Simple chain adds the soundboard, mixer and limiter.\n"
                                             "Undo (Ctrl+Z) brings the current graph back.",
                                             TextLabel::Style::secondary);
    text->setJustification (juce::Justification::topLeft);
    const auto& m = metrics();
    text->setSize (m.dialogMinWidth + m.space6 * 2, m.dialogFooterHeight + m.space4);
    auto safe = juce::Component::SafePointer<GraphEditor> (this);
    dialogs.show ("Start a new graph?", std::move (text),
                  { { "Cancel", PushButton::Kind::neutral, {} },
                    { "Simple chain", PushButton::Kind::neutral, [safe] { if (safe != nullptr) safe->loadTemplate ("chain"); } },
                    { "Clear", PushButton::Kind::danger, [safe] { if (safe != nullptr) safe->clearGraph(); } } });
}

void GraphEditor::clearGraph()
{
    std::string err;
    if (doc.importJson (blankGraph().toJson().toStdString(), &err))
    {
        selection.clear();
        commit();
        canvas->fit();
    }
}

void GraphEditor::showTemplatesMenu()
{
    juce::PopupMenu menu;
    const auto& list = graphTemplates();
    for (size_t i = 0; i < list.size(); ++i)
        menu.addItem ((int) i + 1, juce::String (list[i].name) + "  -  " + juce::String (list[i].description).upToFirstOccurrenceOf (".", false, false));
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&templatesButton),
                        [safe = juce::Component::SafePointer<GraphEditor> (this)] (int r)
                        {
                            const auto& l = graphTemplates();
                            if (safe != nullptr && r > 0 && r <= (int) l.size())
                                safe->loadTemplate (l[(size_t) r - 1].id);
                        });
}

void GraphEditor::importGraph()
{
    chooser = std::make_unique<juce::FileChooser> ("Import graph", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<GraphEditor> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr)
                                  return;
                              const auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              if (file.getSize() > 1024 * 1024)
                              {
                                  safe->dialogs.message ("Couldn't import", "The file is too large to be a graph.");
                                  return;
                              }
                              std::string err;
                              if (! safe->doc.importJson (file.loadFileAsString().toStdString(), &err))
                              {
                                  safe->dialogs.message ("Couldn't import \"" + file.getFileName() + "\"", juce::String (err) + "\n\nThe graph wasn't changed.");
                                  return;
                              }
                              safe->selection.clear();
                              safe->commit();
                              safe->canvas->fit();
                          });
}

void GraphEditor::exportGraph()
{
    chooser = std::make_unique<juce::FileChooser> ("Export graph",
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("voice.graph.json"),
                                                   "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe = juce::Component::SafePointer<GraphEditor> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr)
                                  return;
                              auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              if (! file.hasFileExtension ("json"))
                                  file = file.withFileExtension ("json");
                              if (! file.replaceWithText (juce::String (safe->doc.exportJson())))
                                  safe->dialogs.message ("Couldn't export", "Writing \"" + file.getFullPathName() + "\" failed.");
                          });
}

void GraphEditor::selectNode (const std::string& id)
{
    selection.clear();
    if (doc.graph().findNode (id) != nullptr)
        selection.insert (id);
    updateInspector();
    canvas->repaint();
}

void GraphEditor::fitToView()
{
    canvas->fit();
}

void GraphEditor::previewConnection (const std::string& node, int port, juce::Point<float> to)
{
    if (node.empty())
        canvas->dragPort.reset();
    else
        canvas->dragPort = Canvas::PortHit { node, port, true };
    canvas->dragTo = to;
    canvas->repaint();
}

juce::String GraphEditor::statusText() const
{
    auto& rt = engine.getGraph();
    const double sr = rt.getSampleRate() > 0.0 ? rt.getSampleRate() : 48000.0;
    const int lat = rt.getLatencySamples();
    int aligned = 0;
    if (const auto* plan = rt.getPlan())
        for (const auto& e : plan->getAppliedAlignment())
            aligned += e.samples > 0 ? 1 : 0;
    juce::String s = GraphRules::hasErrors (issues) || applyError.isNotEmpty() ? "Not applied" : "Live";
    s << "  |  " << (int) doc.graph().nodes.size() << " nodes  |  " << (lat == 0 ? juce::String ("0 ms") : msText (lat, sr));
    if (aligned > 0)
        s << "  |  " << aligned << " aligned";
    return s;
}

void GraphEditor::paint (juce::Graphics&) {}

void GraphEditor::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    auto bar = r.removeFromTop (m.rowHeight);
    r.removeFromTop (m.space2);
    saveButton.setBounds (bar.removeFromRight (saveButton.getIdealWidth()));
    for (auto* b : { &addButton, &newButton, &undoButton, &redoButton, &templatesButton, &importButton, &exportButton,
                     &arrangeButton, &fitButton })
    {
        b->setBounds (bar.removeFromLeft (b->getIdealWidth()));
        bar.removeFromLeft (b == &newButton || b == &redoButton || b == &templatesButton || b == &exportButton ? m.space3 : m.space1);
    }

    inspectorCard.setBounds (r.removeFromRight (m.graphInspectorWidth));
    r.removeFromRight (m.space3);
    const bool firstLayout = canvas->getWidth() == 0;
    canvas->setBounds (r);
    if (firstLayout || ! canvas->userMovedView)
        canvas->fit();

    auto c = inspectorCard.getContentBounds();
    nodeTitle.setBounds (c.removeFromTop (m.rowHeight));
    const auto font = Theme::get().small();
    int lines = 0;   // wrapped lines per paragraph (explicit line breaks count too)
    for (const auto& para : juce::StringArray::fromLines (nodeInfo.getText()))
        lines += para.isEmpty() ? 1 : (int) std::ceil (juce::GlyphArrangement::getStringWidth (font, para) / juce::jmax (1.0f, (float) c.getWidth() * 0.92f));
    lines = juce::jlimit (1, 10, lines + 1);
    nodeInfo.setBounds (c.removeFromTop ((int) ((float) lines * font.getHeight() * 1.25f) + m.space1));
    c.removeFromTop (m.space2);
    if (bypassButton.isVisible() || deleteButton.isVisible())
    {
        auto row = c.removeFromTop (m.rowHeight);
        if (bypassButton.isVisible())
        {
            bypassButton.setBounds (row.removeFromLeft (bypassButton.getIdealWidth()));
            row.removeFromLeft (m.space2);
        }
        if (deleteButton.isVisible())
            deleteButton.setBounds (row.removeFromLeft (deleteButton.getIdealWidth()));
        c.removeFromTop (m.space3);
    }
    inspector->setBounds (c);
}

} // namespace vc::ui
