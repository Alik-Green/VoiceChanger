#include "GraphEditor.h"

#include "graph/GraphMain.h"

#include "EffectInspector.h"
#include "graph/GraphTemplates.h"
#include "graph/PortLayout.h"
#include "graph/SharedBlock.h"
#include "nodes/KeywordTrigger.h"
#include "nodes/SoundMatch.h"
#include "nodes/TriggerNodes.h"
#include "graph/VoiceChain.h"
#include "ui/components/Catalogue.h"
#include "ui/theme/Theme.h"
#include "core/SettingsStore.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>

namespace vc::ui {

namespace {
/** Nodes inside a definition, not counting its Subgraph Input / Output ports. */
int innerNodeCount (const vc::SubgraphDef* d)
{
    if (d == nullptr)
        return 0;
    return (int) std::count_if (d->nodes.begin(), d->nodes.end(),
                                [] (const vc::NodeSpec& n) { return n.type != "sub_in" && n.type != "sub_out"; });
}


bool sameLayout (const NodeGraph& a, const NodeGraph& b)
{
    if (! NodeGraph::sameStructure (a, b))
        return false;
    for (const auto& n : a.nodes)
        if (const auto* m = b.findNode (n.id); m == nullptr || m->x != n.x || m->y != n.y)
            return false;
    return true;
}

/** A node's ports as drawn (subgraph instances take theirs from the definition). */
PortLayout layoutOf (const NodeGraph& g, const NodeSpec& n)
{
    return portLayoutOf (g, n, builtinNodeRegistry());
}

/** Visible ports on one side (Subgraph Input / Output hide their internal side). */
int portCount (const PortLayout& l, bool output)
{
    return output ? (l.hideOutputs ? 0 : (int) l.outputs.size()) : (l.hideInputs ? 0 : (int) l.inputs.size());
}

PortKind portKind (const PortLayout& l, bool output, int port)
{
    const auto& v = output ? l.outputs : l.inputs;
    return port >= 0 && port < (int) v.size() ? v[(size_t) port].kind : PortKind::audio;
}

/** Clipboard text that looks like copied nodes (graph JSON). */
bool clipboardHasNodes()
{
    const auto text = juce::SystemClipboard::getTextFromClipboard().trimStart();
    return text.startsWith ("{") && text.contains ("\"nodes\"");
}

/** Channel nodes: the Mixer's icons (microphone, Master / apps, soundboard). */
Icon channelIcon (const std::string& source)
{
    if (source == kSoundboardSourceId) return Icon::grid;
    if (source == "master" || source.rfind ("app_", 0) == 0) return Icon::layers;
    return Icon::mic;
}

/** Name shown on a node: a subgraph instance shows its definition's name. */
juce::String nodeLabel (const NodeGraph& g, const NodeSpec& n)
{
    if (n.type == "subgraph")
        if (auto it = n.props.find ("def"); it != n.props.end())
            if (const auto* d = g.findSubgraph (it->second); d != nullptr && ! d->name.empty())
                return juce::String (d->name);
    if (n.type == "sub_in" || n.type == "sub_out")
        if (auto it = n.props.find ("name"); it != n.props.end() && ! it->second.empty())
            return juce::String (n.type == "sub_in" ? "In: " : "Out: ") + juce::String (it->second);
    return juce::String (GraphDocument::displayName (g, n));
}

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
    static const juce::StringArray order { "Pitch", "Character", "Space", "Spatial", "Stereo", "Modulation", "Dynamics", "Cleanup",
                                           "EQ", "Control", "Trigger", "Action", "Utility", "Mix", "Source", "IO", "Subgraph", "Effect" };
    const int i = order.indexOf (c);
    return i < 0 ? order.size() : i;
}

juce::String categoryLabel (const juce::String& c)
{
    if (c == "IO") return "Input / Output";
    if (c == "Trigger") return "Triggers (when...)";
    if (c == "Action") return "Actions (then...)";
    if (c == "Subgraph") return "Subgraphs";
    if (c == "Spatial") return "3D / Spatial";
    if (c == "Control") return "Control (values)";
    if (c == "Effect") return "Neural (coming soon)";
    return c;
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
        setDescription ("Nodes and connections of the live voice. Arrows move the selection, Delete removes it, "
                        "Ctrl+C / Ctrl+V copy and paste, Ctrl+G makes a subgraph.");
    }

    struct Runtime
    {
        bool running = false, skipped = false, bypassable = false;
        bool lamp = false, lit = false;   // trigger nodes: has a lamp / it is on (or fired just now)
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
        const int count = portCount (layoutOf (doc(), n), output);
        const float y = box.getY() + box.getHeight() * (float) (port + 1) / (float) (juce::jmax (1, count) + 1);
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
            const auto l = layoutOf (doc(), *it);
            for (int i = 0; i < portCount (l, true); ++i)
                if (portPos (*it, true, i).getDistanceFrom (p) <= r)
                    return PortHit { it->id, i, true };
            for (int i = 0; i < portCount (l, false); ++i)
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

    /** What the canvas shows: the top level, or the subgraph being edited. */
    const NodeGraph& doc() const { return editor.doc.view(); }

    /** World rectangle around every node ("" graph: empty). */
    juce::Rectangle<float> contentBounds() const
    {
        const auto& m = metrics();
        juce::Rectangle<float> bounds;
        for (const auto& n : doc().nodes)
        {
            const juce::Rectangle<float> r (n.x, n.y, m.graphNodeWidth, m.graphNodeHeight);
            bounds = bounds.isEmpty() ? r : bounds.getUnion (r);
        }
        return bounds;
    }

    void fit()
    {
        if (doc().nodes.empty() || getWidth() <= 0)
            return;
        const auto& m = metrics();
        const auto bounds = contentBounds();
        const auto area = getLocalBounds().toFloat().reduced ((float) m.space5, (float) m.space6 + (float) m.space4);
        const float fitZoom = juce::jmin (area.getWidth() / bounds.getWidth(), area.getHeight() / bounds.getHeight());
        zoom = juce::jlimit (m.graphFitMinZoom, 1.1f, fitZoom);
        offset = area.getCentre() - bounds.getCentre() * zoom;
        // Too wide to show readable: start at the left (the microphone side);
        // the rest is a pan away (the minimap shows where). Same for height.
        if (bounds.getWidth() * zoom > area.getWidth())
            offset.x = area.getX() - bounds.getX() * zoom;
        if (bounds.getHeight() * zoom > area.getHeight())
            offset.y = area.getY() - bounds.getY() * zoom;
        repaint();
    }

    /** Where pasted / added nodes go: the mouse if it's over the canvas, else the middle. */
    juce::Point<float> placementPoint() const
    {
        const auto p = getMouseXYRelative().toFloat();
        return getLocalBounds().toFloat().contains (p) ? p : getLocalBounds().getCentre().toFloat();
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

        // Wires. Trigger (event) wires are dashed in the trigger hue and light
        // up while their source is on.
        const auto triggerHue = t.nodeHue ("Trigger");
        const auto controlHue = t.nodeHue ("Control");
        for (const auto& c : graph.connections)
        {
            const auto* a = graph.findNode (c.from.node);
            const auto* b = graph.findNode (c.to.node);
            if (a == nullptr || b == nullptr)
                continue;
            const auto p0 = portPos (*a, true, c.from.port), p1 = portPos (*b, false, c.to.port);
            const auto path = wirePath (p0, p1);
            const bool sel = selectedWire && *selectedWire == c;
            const auto wireKind = portKind (layoutOf (graph, *a), true, c.from.port);
            const bool event = wireKind == PortKind::event;
            const float width = (sel ? 2.6f : m.graphWireWidth) * juce::jmax (0.75f, zoom);
            if (event)
            {
                const auto rt = runtime.find (a->id);
                const bool lit = rt != runtime.end() && rt->second.lit;
                g.setColour (sel ? col (Role::accent) : lit ? triggerHue : triggerHue.withAlpha (0.6f));
                juce::Path dashed;
                const float dashes[] = { 6.0f * juce::jmax (0.75f, zoom), 4.0f * juce::jmax (0.75f, zoom) };
                juce::PathStrokeType (lit ? width * 1.5f : width).createDashedStroke (dashed, path, dashes, 2);
                g.fillPath (dashed);
            }
            else if (wireKind == PortKind::control)
            {
                // Control wires (D40): solid, in the control hue, dotted ends.
                g.setColour (sel ? col (Role::accent) : controlHue.withAlpha (0.85f));
                g.strokePath (path, juce::PathStrokeType (width * 0.85f));
            }
            else
            {
                // Wires into / out of a switched-off node are dimmed: the
                // node passes its input straight through.
                const bool dim = a->bypassed || b->bypassed;
                g.setColour (sel ? col (Role::accent) : col (Role::textSecondary).withAlpha (dim ? 0.3f : 0.75f));
                g.strokePath (path, juce::PathStrokeType (width));
            }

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

        // Marquee
        if (mode == Mode::marquee)
        {
            const auto r = juce::Rectangle<float> (marqueeFrom, marqueeTo);
            g.setColour (col (Role::accent).withAlpha (0.12f));
            g.fillRect (r);
            g.setColour (col (Role::accent).withAlpha (0.8f));
            g.drawRect (r, 1.0f);
        }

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
            g.drawFittedText (editor.doc.inSubgraph() ? "Empty subgraph. Right-click to add nodes, and Subgraph Input / Output nodes for its ports."
                                                      : "Empty graph. Pick a template, or right-click to add a Microphone and an Output.",
                              getLocalBounds().reduced (m.space6), juce::Justification::centred, 3);
        }

        // Inside a subgraph: a frame in the subgraph hue.
        if (editor.doc.inSubgraph())
        {
            g.setColour (t.nodeHue ("Subgraph").withAlpha (0.7f));
            g.drawRoundedRectangle (bounds.reduced (1.0f), m.radiusCard, 2.0f);
        }

        paintLiveBadge (g);
        paintMinimap (g);
        paintStatus (g);
    }

    /** Top-left pill: Live / Not applied, node count, latency. Inside a
        subgraph it's followed by the path (click a part to go back). */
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

        // Breadcrumb
        crumbs.clear();
        if (! editor.doc.inSubgraph())
            return;
        const auto& root = editor.doc.graph();
        juce::StringArray parts { "Graph" };
        for (const auto& id : editor.doc.scopePath())
            if (const auto* d = root.findSubgraph (id))
                parts.add (juce::String (d->name.empty() ? d->id : d->name));
        float x = pill.getRight() + (float) m.space2;
        const auto font = t.small().boldened();
        for (int i = 0; i < parts.size(); ++i)
        {
            const bool last = i == parts.size() - 1;
            const float pw = juce::GlyphArrangement::getStringWidth (font, parts[i]) + (float) m.space4;
            const auto r = juce::Rectangle<float> (x, pill.getY(), pw, pill.getHeight());
            g.setColour (last ? t.nodeHue ("Subgraph").withAlpha (0.25f) : col (Role::panel).withAlpha (0.92f));
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (last ? t.nodeHue ("Subgraph") : col (Role::divider));
            g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
            g.setFont (font);
            g.setColour (last ? col (Role::text) : col (Role::accent));
            g.drawText (parts[i], r, juce::Justification::centred, false);
            if (! last)
                crumbs.push_back ({ r, i });
            x = r.getRight();
            if (! last)
            {
                drawIcon (g, Icon::chevronRight, juce::Rectangle<float> (x, r.getY(), 14.0f, r.getHeight()).withSizeKeepingCentre (10.0f, 10.0f),
                          col (Role::textSecondary));
                x += 14.0f;
            }
        }
    }

    /** Top-right overview when part of the graph is out of view: nodes in
        their hue, the visible area as a frame. Click or drag it to move there. */
    juce::Rectangle<float> minimapArea() const
    {
        const auto& m = metrics();
        if (doc().nodes.size() < 2)
            return {};
        const auto content = contentBounds();
        const auto view = juce::Rectangle<float> (toWorld ({ 0.0f, 0.0f }), toWorld (getLocalBounds().getBottomRight().toFloat()));
        if (view.contains (content) && mode != Mode::minimap)
            return {};
        const float w = 168.0f, h = 104.0f;
        return { (float) getWidth() - w - (float) m.space3, (float) m.space3, w, h };
    }

    /** World <-> minimap transform (uniform scale, content + view centred). */
    std::pair<float, juce::Point<float>> minimapTransform (juce::Rectangle<float> area) const
    {
        const auto content = contentBounds();
        const auto view = juce::Rectangle<float> (toWorld ({ 0.0f, 0.0f }), toWorld (getLocalBounds().getBottomRight().toFloat()));
        const auto all = content.getUnion (view).expanded (40.0f);
        const auto inner = area.reduced (6.0f);
        const float scale = juce::jmin (inner.getWidth() / all.getWidth(), inner.getHeight() / all.getHeight());
        const auto origin = inner.getCentre() - all.getCentre() * scale;
        return { scale, origin };
    }

    void paintMinimap (juce::Graphics& g)
    {
        const auto area = minimapArea();
        if (area.isEmpty())
            return;
        const auto& t = Theme::get();
        const auto& m = t.m();
        g.setColour (col (Role::panel).withAlpha (0.94f));
        g.fillRoundedRectangle (area, m.radiusControl);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (area.reduced (0.5f), m.radiusControl, 1.0f);
        const auto [scale, origin] = minimapTransform (area);
        juce::Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (area.reduced (2.0f).toNearestInt());
        for (const auto& n : doc().nodes)
        {
            const auto r = juce::Rectangle<float> (n.x, n.y, m.graphNodeWidth, m.graphNodeHeight) * scale + origin;
            g.setColour (t.nodeTypeHue (n.type).withAlpha (editor.selection.count (n.id) != 0 ? 1.0f : 0.7f));
            g.fillRoundedRectangle (r, 1.5f);
        }
        const auto view = juce::Rectangle<float> (toWorld ({ 0.0f, 0.0f }), toWorld (getLocalBounds().getBottomRight().toFloat())) * scale + origin;
        g.setColour (col (Role::accent));
        g.drawRect (view, 1.2f);
    }

    void moveViewToMinimap (juce::Point<float> p)
    {
        const auto area = minimapArea();
        if (area.isEmpty())
            return;
        const auto [scale, origin] = minimapTransform (area);
        const auto world = (p - origin) / scale;
        offset = getLocalBounds().getCentre().toFloat() - world * zoom;
        userMovedView = true;
        repaint();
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
        const bool isSubgraph = n.type == "subgraph";

        g.setColour (col (Role::shadow).withAlpha (0.25f));
        g.fillRoundedRectangle (box.translated (0.0f, 2.0f * zoom), r);
        if (isSubgraph)   // a "stack" behind the box: it contains more nodes
        {
            g.setColour (col (Role::raised).darker (0.15f));
            g.fillRoundedRectangle (box.translated (4.0f * zoom, -4.0f * zoom), r);
            g.setColour (t.nodeTypeHue (n.type).withAlpha (0.4f));
            g.drawRoundedRectangle (box.translated (4.0f * zoom, -4.0f * zoom).reduced (0.75f), r, 1.0f);
        }
        // Switched off (bypassed): a flat grey box with a dashed outline and an
        // OFF badge, so it reads as "not in the signal path" at any zoom
        // (its input goes straight to its output).
        g.setColour (n.bypassed ? col (Role::panel) : col (Role::raised));
        g.fillRoundedRectangle (box, r);
        // Outline in the node's category hue; selection adds an accent ring
        // just outside it, problems turn the outline red.
        const auto hue = t.nodeTypeHue (n.type);
        const auto border = hasIssue ? col (Role::danger) : n.bypassed ? col (Role::textDisabled) : off ? hue.withAlpha (0.35f) : hue;
        if (selected)
        {
            const float gap = 3.0f * juce::jmax (0.8f, zoom);
            g.setColour (col (Role::accent));
            g.drawRoundedRectangle (box.expanded (gap), r + gap, 2.0f * juce::jmax (0.8f, zoom));
        }
        g.setColour (border);
        const float outline = (hasIssue ? 2.2f : 1.5f) * juce::jmax (0.8f, zoom);
        if (n.bypassed && ! hasIssue)
        {
            juce::Path p;
            p.addRoundedRectangle (box.reduced (0.75f), r);
            juce::Path dashed;
            const float dash[] = { 5.0f * juce::jmax (0.8f, zoom), 4.0f * juce::jmax (0.8f, zoom) };
            juce::PathStrokeType (outline).createDashedStroke (dashed, p, dash, 2);
            g.fillPath (dashed);
            // OFF badge on the top edge, plus a bypass line from input to output.
            const auto badgeFont = t.small (true).withHeight (juce::jmax (8.0f, m.fontSmall * zoom * 0.85f));
            const float bw = juce::GlyphArrangement::getStringWidth (badgeFont, "OFF") + 8.0f * juce::jmax (0.8f, zoom);
            const float bh = badgeFont.getHeight() + 2.0f;
            const auto badge = juce::Rectangle<float> (box.getRight() - bw - r, box.getY() - bh * 0.5f, bw, bh);
            g.setColour (col (Role::textDisabled));
            g.fillRoundedRectangle (badge, bh * 0.5f);
            g.setColour (col (Role::window));
            g.setFont (badgeFont);
            g.drawText ("OFF", badge, juce::Justification::centred, false);
        }
        else
        {
            g.drawRoundedRectangle (box.reduced (0.75f), r, outline);
        }

        // Trigger lamp (top-right): lit while the trigger is on / just fired.
        if (rt.lamp)
        {
            const float lr = juce::jmax (3.0f, 4.0f * zoom);
            const auto c = juce::Point<float> (box.getRight() - lr * 2.2f, box.getY() + lr * 2.2f);
            const auto lamp = juce::Rectangle<float> (lr * 2.0f, lr * 2.0f).withCentre (c);
            if (rt.lit)
            {
                g.setColour (t.nodeHue ("Trigger").withAlpha (0.35f));
                g.fillEllipse (lamp.expanded (lr * 0.8f));
            }
            g.setColour (rt.lit ? t.nodeHue ("Trigger") : col (Role::panel));
            g.fillEllipse (lamp);
            g.setColour (t.nodeHue ("Trigger").withAlpha (0.8f));
            g.drawEllipse (lamp, 1.0f);
        }

        const auto layout = layoutOf (doc(), n);

        // Text keeps a readable minimum size when zoomed out (semantic zoom):
        // the second line and port labels are dropped when the box gets small.
        {
            const float minPx = m.graphMinTextPx;
            const auto nameFont = t.body (true).withHeight (juce::jmax (minPx, m.fontBody * zoom));
            const auto smallFont = t.small().withHeight (juce::jmax (minPx, m.fontSmall * zoom));
            const float padX = juce::jmax (4.0f, (float) m.space2 * zoom), padY = juce::jmax (2.0f, (float) m.space2 * zoom);
            auto inner = box.reduced (padX, padY);
            if (rt.lamp)
                inner.removeFromRight (juce::jmax (6.0f, 8.0f * zoom));
            const bool twoLines = box.getHeight() >= nameFont.getHeight() + smallFont.getHeight() + padY * 2.0f + 2.0f;
            auto top = twoLines ? inner.removeFromTop (inner.getHeight() * 0.5f) : inner;
            const float icon = juce::jmax (9.0f, m.iconSmall * zoom);
            if (box.getWidth() >= 70.0f)
            {
                drawIcon (g, n.type == "input" ? channelIcon (maingraph::sourceOf (n)) : iconForNodeType (n.type), top.removeFromLeft (icon + 2.0f).withSizeKeepingCentre (icon, icon),
                          off ? col (Role::textDisabled) : hue);
                top.removeFromLeft (juce::jmax (2.0f, (float) m.space1 * zoom));
            }
            g.setColour (off ? col (Role::textSecondary) : col (Role::text));
            g.setFont (nameFont);
            g.drawFittedText (nodeLabel (doc(), n), top.toNearestInt(), juce::Justification::centredLeft, 1, 0.75f);

            if (twoLines)
            {
                juce::String info;
                if (isSubgraph)
                {
                    const auto def = n.props.count ("def") != 0 ? n.props.at ("def") : std::string();
                    const auto* d = doc().findSubgraph (def);
                    const int inside = innerNodeCount (d);
                    info << "Subgraph, " << inside << (inside == 1 ? " node" : " nodes");
                    if (! rt.running)
                        info = "not running";
                    else if (rt.latency > 0)
                        info << ", " << msText (rt.latency, sampleRate);
                }
                else if (n.type == "sub_in" || n.type == "sub_out")
                    info = juce::String (portKindName (portKind (layout, n.type == "sub_in", 0))) + " port";
                else if (! rt.running)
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
                g.setColour (! rt.running && n.type != "sub_in" && n.type != "sub_out" ? col (Role::warning) : col (Role::textSecondary));
                g.drawFittedText (info, inner.toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);
            }

            // Port labels (A / B, Voice / SB, Trigger, subgraph port names) just outside the box.
            if (zoom >= 0.6f && n.type != "mixer")   // mixer: see the port tooltip
            {
                g.setFont (smallFont);
                g.setColour (col (Role::textSecondary));
                const int ins = portCount (layout, false), outs = portCount (layout, true);
                for (int i = 0; i < ins; ++i)
                {
                    std::string label = layout.inputs[(size_t) i].name;
                    if (label.empty() && ins >= 2)
                        label = GraphDocument::inputPortName (n.type, i);
                    if (label.empty() || (ins == 1 && label == "Trigger"))
                        continue;
                    const auto p = portPos (n, false, i);
                    const auto text = label == "Soundboard" ? juce::String ("SB") : juce::String (label);
                    const float tw = juce::GlyphArrangement::getStringWidth (smallFont, text) + 4.0f;
                    g.drawText (text, juce::Rectangle<float> (p.x - tw - 4.0f, p.y - 15.0f, tw, 12.0f), juce::Justification::centredRight);
                }
                for (int i = 0; i < outs; ++i)
                {
                    const auto& label = layout.outputs[(size_t) i].name;
                    if (label.empty() || (outs == 1 && label == "Trigger"))
                        continue;
                    const auto p = portPos (n, true, i);
                    if (i == 0)   // level with the title: outside, above the wire
                        g.drawText (juce::String (label), juce::Rectangle<float> (p.x + 4.0f, p.y - 15.0f, 80.0f, 12.0f), juce::Justification::centredLeft);
                    else          // inside the node, so it never runs into the next node
                    {
                        const float tw = juce::GlyphArrangement::getStringWidth (smallFont, label) + 4.0f;
                        g.drawText (juce::String (label), juce::Rectangle<float> (p.x - m.graphPortRadius * juce::jmax (0.75f, zoom) * 1.6f - tw, p.y - 6.0f, tw, 12.0f),
                                    juce::Justification::centredRight);
                    }
                }
            }
        }

        // Ports: audio = circles, trigger = diamonds in the trigger hue.
        const float pr = m.graphPortRadius * juce::jmax (0.75f, zoom);
        const auto triggerHue = t.nodeHue ("Trigger");
        const auto controlHue = t.nodeHue ("Control");
        auto portDot = [&] (juce::Point<float> p, bool connected, bool highlight, PortKind kind)
        {
            const bool event = kind == PortKind::event;
            const auto rect = juce::Rectangle<float> (pr * 2.0f, pr * 2.0f).withCentre (p);
            const auto edge = highlight ? col (Role::accent) : event ? triggerHue : kind == PortKind::control ? controlHue : col (Role::textSecondary);
            juce::Path shape;
            if (kind == PortKind::control)
            {
                shape.addRectangle (rect.reduced (pr * 0.1f));   // control: a square
            }
            else if (event)
            {
                const float d = pr * 1.25f;
                shape.addQuadrilateral (p.x, p.y - d, p.x + d, p.y, p.x, p.y + d, p.x - d, p.y);
            }
            else
            {
                shape.addEllipse (rect);
            }
            g.setColour (highlight ? col (Role::accent) : connected ? edge : col (Role::panel));
            g.fillPath (shape);
            g.setColour (edge);
            g.strokePath (shape, juce::PathStrokeType (1.2f));
        };
        for (int i = 0; i < portCount (layout, false); ++i)
        {
            const bool connected = std::any_of (doc().connections.begin(), doc().connections.end(),
                                                [&] (const Connection& c) { return c.to.node == n.id && c.to.port == i; });
            const bool hl = hoverPort && hoverPort->node == n.id && ! hoverPort->output && hoverPort->port == i;
            portDot (portPos (n, false, i), connected, hl, portKind (layout, false, i));
        }
        for (int i = 0; i < portCount (layout, true); ++i)
        {
            const bool connected = std::any_of (doc().connections.begin(), doc().connections.end(),
                                                [&] (const Connection& c) { return c.from.node == n.id && c.from.port == i; });
            const bool hl = hoverPort && hoverPort->node == n.id && hoverPort->output && hoverPort->port == i;
            portDot (portPos (n, true, i), connected, hl, portKind (layout, true, i));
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
        const bool overCrumb = std::any_of (crumbs.begin(), crumbs.end(), [&] (const auto& c) { return c.first.contains (e.position); });
        setMouseCursor (hp ? juce::MouseCursor::CrosshairCursor
                           : overCrumb || minimapArea().contains (e.position) ? juce::MouseCursor::PointingHandCursor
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
        for (const auto& [r, level] : crumbs)
            if (r.contains (e.position))
            {
                editor.leaveSubgraphTo (level);
                return;
            }
        if (minimapArea().contains (e.position))
        {
            mode = Mode::minimap;
            moveViewToMinimap (e.position);
            return;
        }
        if (e.mods.isMiddleButtonDown())
        {
            panStart = offset;
            mode = Mode::panning;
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
        selectedWire.reset();
        // Background + Shift / Ctrl: marquee selection (Shift adds to the selection).
        if (e.mods.isShiftDown() || e.mods.isCommandDown())
        {
            marqueeBase = e.mods.isShiftDown() ? editor.selection : std::set<std::string> {};
            marqueeFrom = marqueeTo = e.position;
            mode = Mode::marquee;
            repaint();
            return;
        }
        // Background: deselect and pan.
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
        else if (mode == Mode::marquee)
        {
            marqueeTo = e.position;
            const auto r = juce::Rectangle<float> (marqueeFrom, marqueeTo);
            auto sel = marqueeBase;
            for (const auto& n : doc().nodes)
                if (r.intersects (boxOf (n)))
                    sel.insert (n.id);
            if (sel != editor.selection)
            {
                editor.selection = std::move (sel);
                editor.updateInspector();
            }
            repaint();
        }
        else if (mode == Mode::minimap)
        {
            moveViewToMinimap (e.position);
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
        const bool wasSpecial = mode == Mode::marquee || mode == Mode::minimap;
        mode = Mode::none;
        if (wasSpecial)
            repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || std::any_of (crumbs.begin(), crumbs.end(), [&] (const auto& c) { return c.first.contains (e.position); }))
            return;
        if (minimapArea().contains (e.position))
            return;
        if (const auto* n = nodeAt (e.position))
        {
            if (n->type == "subgraph")
                editor.enterSubgraph (n->id);
            return;
        }
        if (portAt (e.position) == std::nullopt)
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
        auto is = [code] (char c) { return code == c || code == (c - 'A' + 'a'); };
        if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)
        {
            deleteSelection();
            return true;
        }
        if (mods.isCommandDown() && is ('Z'))
        {
            editor.undoRedo (mods.isShiftDown());
            return true;
        }
        if (mods.isCommandDown() && is ('Y'))
        {
            editor.undoRedo (true);
            return true;
        }
        if (mods.isCommandDown() && is ('D'))
        {
            duplicateSelection();
            return true;
        }
        if (mods.isCommandDown() && is ('C'))
        {
            copySelection();
            return true;
        }
        if (mods.isCommandDown() && is ('X'))
        {
            if (copySelection())
                deleteSelection();
            return true;
        }
        if (mods.isCommandDown() && is ('V'))
        {
            pasteAt (placementPoint());
            return true;
        }
        if (mods.isCommandDown() && is ('G'))
        {
            if (mods.isShiftDown())
                expandSelected();
            else
                makeSubgraph();
            return true;
        }
        if (mods.isCommandDown() && is ('A'))
        {
            editor.selection.clear();
            for (const auto& n : doc().nodes)
                editor.selection.insert (n.id);
            editor.updateInspector();
            repaint();
            return true;
        }
        if ((mods.isCommandDown() && is ('F')) || k.getTextCharacter() == '/')
        {
            // Search and add a node where the mouse is (the centre if it's outside).
            auto p = getMouseXYRelative().toFloat();
            if (! getLocalBounds().toFloat().contains (p))
                p = getLocalBounds().toFloat().getCentre();
            showSearch (p);
            return true;
        }
        if (! mods.isAnyModifierKeyDown() && is ('F'))
        {
            fit();
            return true;
        }
        if (code == juce::KeyPress::returnKey && editor.selection.size() == 1)
            if (const auto* n = doc().findNode (*editor.selection.begin()); n != nullptr && n->type == "subgraph")
            {
                editor.enterSubgraph (n->id);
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
        if (code == juce::KeyPress::escapeKey && editor.doc.inSubgraph())
        {
            editor.leaveSubgraphTo ((int) editor.doc.scopePath().size() - 1);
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

    /** Copies the selected nodes (and the wires between them, and the
        subgraphs they use) to the system clipboard as graph JSON, so they can
        be pasted into another graph - or another VoiceChanger window. */
    bool copySelection()
    {
        if (editor.selection.empty())
            return false;
        const auto json = editor.doc.copyNodes ({ editor.selection.begin(), editor.selection.end() });
        if (json.empty())
            return false;
        juce::SystemClipboard::copyTextToClipboard (juce::String (json));
        return true;
    }

    void pasteAt (juce::Point<float> at)
    {
        const auto text = juce::SystemClipboard::getTextFromClipboard();
        if (text.trim().isEmpty())
            return;
        const float grid = metrics().graphGrid;
        const auto w = toWorld (at);
        std::string why;
        const auto fresh = editor.doc.paste (text.toStdString(), std::round (w.x / grid) * grid, std::round (w.y / grid) * grid, &why);
        if (fresh.empty())
        {
            editor.dialogs.message ("Can't paste", why.empty() ? juce::String ("The clipboard doesn't hold VoiceChanger nodes.") : juce::String (why));
            return;
        }
        editor.selection = { fresh.begin(), fresh.end() };
        editor.commit();
    }

    void makeSubgraph()
    {
        if (editor.selection.empty())
            return;
        const std::vector<std::string> ids (editor.selection.begin(), editor.selection.end());
        auto safe = juce::Component::SafePointer<Canvas> (this);
        editor.dialogs.prompt ("Make subgraph", "Name", "My subgraph", "Make subgraph",
                               [safe, ids] (const juce::String& name)
                               {
                                   if (safe == nullptr)
                                       return;
                                   std::string why;
                                   const auto id = safe->editor.doc.collapseToSubgraph (ids, name.isEmpty() ? "Subgraph" : name.toStdString(), &why);
                                   if (id.empty())
                                   {
                                       safe->editor.dialogs.message ("Can't make a subgraph", juce::String (why));
                                       return;
                                   }
                                   safe->editor.selection = { id };
                                   safe->editor.commit();
                               });
    }

    void expandSelected()
    {
        if (editor.selection.size() != 1)
            return;
        const auto id = *editor.selection.begin();
        if (const auto* n = doc().findNode (id); n == nullptr || n->type != "subgraph")
            return;
        if (editor.doc.expandSubgraph (id))
        {
            editor.selection.clear();
            editor.commit();
        }
    }

    void renameSubgraphOf (const std::string& instanceId)
    {
        const auto* n = doc().findNode (instanceId);
        if (n == nullptr || n->type != "subgraph" || n->props.count ("def") == 0)
            return;
        const auto defId = n->props.at ("def");
        auto safe = juce::Component::SafePointer<Canvas> (this);
        editor.dialogs.prompt ("Rename subgraph", "Name", nodeLabel (doc(), *n), "Rename",
                               [safe, defId] (const juce::String& name)
                               {
                                   if (safe != nullptr && name.isNotEmpty() && safe->editor.doc.renameSubgraph (defId, name.toStdString()))
                                       safe->editor.commit();
                               });
    }

    /** Search box over the canvas (the add menu's "Search..." row): type to
        filter every node type by name, category or description. */
    void showSearch (juce::Point<float> at)
    {
        const bool inside = editor.doc.inSubgraph();
        auto entries = catalogueEntries (builtinNodeRegistry(), false);
        entries.erase (std::remove_if (entries.begin(), entries.end(), [inside] (const CatalogueEntry& e)
                                       {
                                           const auto id = e.id.toStdString();
                                           return id == "subgraph" || (inside ? e.category == "IO" : (id == "sub_in" || id == "sub_out"));
                                       }),
                       entries.end());
        auto browser = std::make_unique<CatalogueBrowser> (std::move (entries));
        browser->setSearchPlaceholder ("Search nodes (name, category, what it does)");
        browser->setSize (380, 420);
        const auto world = toWorld (at);
        auto* raw = browser.get();
        auto safe = juce::Component::SafePointer<Canvas> (this);
        auto& box = juce::CallOutBox::launchAsynchronously (std::move (browser),
                                                            localAreaToGlobal (juce::Rectangle<int> (1, 1).withPosition (at.toInt())), nullptr);
        auto boxSafe = juce::Component::SafePointer<juce::CallOutBox> (&box);
        raw->onChoose = [safe, world, boxSafe] (const juce::String& id)
        {
            if (boxSafe != nullptr)
                boxSafe->dismiss();
            if (safe != nullptr)
                safe->editor.addNodeAt (id.toStdString(), world);
        };
        raw->focusSearch();
    }

    /** The add-node menu (right-click on the background, double-click, the
        toolbar's Add node): Search and Paste first, then one submenu per
        category; each row has the node's icon in its category hue and a short
        description. Subgraphs: ready-made ones and the ones in this graph
        (inside a subgraph also its Input / Output port nodes). `at` = where
        the node goes (canvas coordinates); `target` = component to anchor the
        menu to (default: the mouse point). */
    void showAddMenu (juce::Point<float> at, juce::Component* target = nullptr)
    {
        const bool inside = editor.doc.inSubgraph();
        const auto entries = catalogueEntries (builtinNodeRegistry(), false);
        auto ids = std::make_shared<std::vector<std::string>>();   // "node:<type>", "tpl:<i>", "def:<id>", "search", "paste"
        const auto& t = Theme::get();
        auto row = [&] (const CatalogueEntry& e)
        {
            ids->push_back ("node:" + e.id.toStdString());
            juce::PopupMenu::Item item;
            item.itemID = (int) ids->size();
            item.text = e.name;
            item.isEnabled = e.enabled;
            const auto desc = e.enabled ? e.description.upToFirstOccurrenceOf (". Zero latency", false, false)
                                        : juce::String ("Coming soon");
            item.customComponent = new NodeMenuRow (e.icon, t.nodeHue (e.category), e.name, desc, false, e.enabled);
            return item;
        };
        auto special = [&] (std::string id, Icon icon, juce::Colour hue, juce::String title, juce::String detail, bool enabled = true)
        {
            ids->push_back (std::move (id));
            juce::PopupMenu::Item item;
            item.itemID = (int) ids->size();
            item.text = title;
            item.isEnabled = enabled;
            item.customComponent = new NodeMenuRow (icon, hue, title, detail, false, enabled);
            return item;
        };

        juce::PopupMenu menu;
        menu.addSectionHeader (inside ? "Add node to the subgraph" : "Add node");
        menu.addItem (special ("search", Icon::search, col (Role::accent), "Search...", "Find any node by name or what it does (Ctrl+F)"));
        if (clipboardHasNodes())
            menu.addItem (special ("paste", Icon::copy, col (Role::accent), "Paste", "The nodes you copied (Ctrl+V)"));
        menu.addSeparator();

        juce::StringArray cats;
        for (const auto& e : entries)
            cats.addIfNotAlreadyThere (e.category);
        if (! cats.contains ("Subgraph"))
            cats.add ("Subgraph");
        std::stable_sort (cats.begin(), cats.end(), [] (const juce::String& x, const juce::String& y)
                          { return categoryRank (x) < categoryRank (y); });
        for (const auto& cat : cats)
        {
            juce::PopupMenu sub;
            juce::StringArray names;
            Icon icon = Icon::graph;
            bool anyEnabled = false;
            if (cat == "Subgraph")
            {
                icon = Icon::subgraph;
                const auto hue = t.nodeHue (cat);
                if (inside)
                {
                    for (const auto& e : entries)
                        if (e.id == "sub_in" || e.id == "sub_out")
                        {
                            sub.addItem (row (e));
                            names.add (e.name);
                        }
                    sub.addSeparator();
                }
                sub.addItem (special ("newsub", Icon::plus, hue, "New empty subgraph...",
                                      "Make your own: a box with its own nodes inside (opens it)"));
                names.add ("New empty subgraph");
                const auto& root = editor.doc.graph();
                bool header = false;
                for (const auto& d : root.subgraphs)
                {
                    if (std::find (editor.doc.scopePath().begin(), editor.doc.scopePath().end(), d.id) != editor.doc.scopePath().end())
                        continue;   // can't contain itself
                    if (! header)
                    {
                        sub.addSectionHeader ("In this graph (shared: edit one, all change)");
                        header = true;
                    }
                    const int uses = editor.doc.countInstances (d.id);
                    sub.addItem (special ("def:" + d.id, Icon::subgraph, hue, juce::String (d.name),
                                          juce::String ((int) d.nodes.size()) + " nodes, used " + juce::String (uses) + (uses == 1 ? " time" : " times")));
                    names.add (juce::String (d.name));
                }
                sub.addSectionHeader ("Ready-made (a new copy)");
                const auto& list = subgraphTemplates();
                for (size_t i = 0; i < list.size(); ++i)
                {
                    sub.addItem (special ("tpl:" + std::to_string (i), Icon::subgraph, hue, juce::String (list[i].name),
                                          juce::String (list[i].description)));
                    names.add (juce::String (list[i].name));
                }
                anyEnabled = true;
            }
            else
            {
                for (const auto& e : entries)
                    if (e.category == cat && ! (inside && e.id == "output"))   // outputs: main graph only (D38)
                    {
                        if (names.isEmpty())
                            icon = e.icon;
                        names.add (e.name.upToFirstOccurrenceOf (" (", false, false));
                        anyEnabled = anyEnabled || e.enabled;
                        sub.addItem (row (e));
                    }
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
                            [safe = juce::Component::SafePointer<Canvas> (this), ids, world, at] (int r)
                            {
                                if (safe == nullptr || r <= 0 || r > (int) ids->size())
                                    return;
                                const auto& choice = (*ids)[(size_t) r - 1];
                                auto& ed = safe->editor;
                                const float grid = metrics().graphGrid;
                                const float x = std::round (world.x / grid) * grid, y = std::round (world.y / grid) * grid;
                                std::string why;
                                if (choice == "search")
                                    safe->showSearch (at);
                                else if (choice == "paste")
                                    safe->pasteAt (at);
                                else if (choice == "newsub")
                                    ed.newEmptySubgraph (world);
                                else if (choice.rfind ("node:", 0) == 0)
                                    ed.addNodeAt (choice.substr (5), world);
                                else if (choice.rfind ("def:", 0) == 0 || choice.rfind ("tpl:", 0) == 0)
                                {
                                    std::string id;
                                    if (choice[0] == 'd')
                                        id = ed.doc.addSubgraphInstance (choice.substr (4), x, y, &why);
                                    else if (const auto i = (size_t) std::stoi (choice.substr (4)); i < subgraphTemplates().size())
                                        id = ed.doc.insertSubgraph (subgraphTemplates()[i].def, x, y, &why);
                                    if (id.empty())
                                    {
                                        ed.dialogs.message ("Can't add the subgraph", juce::String (why));
                                        return;
                                    }
                                    ed.selection = { id };
                                    ed.commit();
                                }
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
            const bool many = editor.selection.size() > 1;
            const bool isSub = n->type == "subgraph" && ! many;
            juce::PopupMenu menu;
            if (isSub)
            {
                menu.addItem (8, "Open subgraph (double-click)");
                menu.addItem (10, "Rename subgraph...");
                menu.addItem (9, "Expand (put its nodes here)  Ctrl+Shift+G");
                menu.addSeparator();
            }
            menu.addItem (1, n->bypassed ? "Switch on" : "Switch off", (rt.bypassable || n->bypassed) && ! many);
            menu.addItem (5, "Copy  Ctrl+C");
            menu.addItem (6, "Cut  Ctrl+X");
            menu.addItem (2, "Duplicate  Ctrl+D");
            menu.addItem (7, many ? "Make subgraph from " + juce::String ((int) editor.selection.size()) + " nodes  Ctrl+G"
                                  : juce::String ("Make subgraph  Ctrl+G"),
                          n->type != "output" && n->type != "sub_in" && n->type != "sub_out");
            menu.addItem (3, "Disconnect all", ! many);
            menu.addSeparator();
            menu.addItem (4, many ? "Delete " + juce::String ((int) editor.selection.size()) + " nodes" : juce::String ("Delete"));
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
                                    else if (r == 5)
                                        safe->copySelection();
                                    else if (r == 6 && safe->copySelection())
                                        safe->deleteSelection();
                                    else if (r == 7)
                                        safe->makeSubgraph();
                                    else if (r == 8)
                                        ed.enterSubgraph (id);
                                    else if (r == 9)
                                        safe->expandSelected();
                                    else if (r == 10)
                                        safe->renameSubgraphOf (id);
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
        if (minimapArea().contains (p))
            return "Overview: click or drag to move the view there";
        for (const auto& c : crumbs)
            if (c.first.contains (p))
                return "Back to this level (Esc goes up one)";
        if (auto hp = portAt (p))
        {
            const auto* n = doc().findNode (hp->node);
            if (n == nullptr)
                return {};
            const auto l = layoutOf (doc(), *n);
            const bool event = portKind (l, hp->output, hp->port) == PortKind::event;
            const auto& v = hp->output ? l.outputs : l.inputs;
            juce::String name = hp->port < (int) v.size() ? juce::String (v[(size_t) hp->port].name) : juce::String();
            if (name.isEmpty() && ! hp->output)
                name = GraphDocument::inputPortName (n->type, hp->port);
            if (portKind (l, hp->output, hp->port) == PortKind::control)
                return (hp->output ? "Control output" : "Control input") + (name.isNotEmpty() ? " (" + name + ")" : juce::String())
                       + (hp->output ? ": a changing value (a number, not sound). Wire it into a square control input, e.g. a 3D Panner's Azimuth."
                                     : ": wire a control output here (LFO, Pitch Follower, Map Range...). Unwired, the node's own setting is used.");
            if (event)
                return (hp->output ? "Trigger output" : "Trigger input") + (name.isNotEmpty() && name != "Trigger" ? " (" + name + ")" : juce::String())
                       + (hp->output ? ": fires when this node detects its event. Connect it to an action (Play Sound...) or trigger logic."
                                     : ": connect a trigger output (dashed wires carry on / off events, not audio).");
            return hp->output ? "Output: drag to an input to connect"
                              : "Input" + (name.isNotEmpty() ? " " + name : juce::String())
                                    + ": takes one wire. Connecting another replaces it; drag from here to move the wire."
                                    " To mix signals, use an Add or Blend node.";
        }
        if (const auto* n = nodeAt (p))
        {
            if (n->type == "subgraph")
                return nodeLabel (doc(), *n) + ": a subgraph. Double-click to open it; every use shares its nodes and settings.";
            if (const auto* info = builtinNodeRegistry().find (n->type))
                return info->description;
        }
        return {};
    }

    std::optional<PortHit> hoverPort, dragPort;
    juce::Point<float> dragTo;

private:
    enum class Mode { none, connecting, moving, panning, marquee, minimap };
    Mode mode = Mode::none;
    GraphEditor& editor;
    juce::Point<float> dragStart, panStart;
    std::map<std::string, std::pair<float, float>> startPositions;
    juce::Point<float> marqueeFrom, marqueeTo;
    std::set<std::string> marqueeBase;
    std::vector<std::pair<juce::Rectangle<float>, int>> crumbs;   // breadcrumb parts -> level (0 = top)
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
    nodeInfo.setJustification (juce::Justification::topLeft);
    addAndMakeVisible (*canvas);
    addAndMakeVisible (inspectorCard);

    undoButton.setTooltip ("Undo (Ctrl+Z)");
    redoButton.setTooltip ("Redo (Ctrl+Y)");
    menuButton.setTooltip ("Add node, new graph, templates, saved graphs, Save / Save as, import, export, arrange, subgraphs");
    menuButton.onClick = [this] { showGraphMenu(); };
    undoButton.onClick = [this] { undoRedo (false); };
    redoButton.onClick = [this] { undoRedo (true); };
    bypassButton.onClick = [this]
    {
        if (const auto* n = doc.view().findNode (inspectedId))
            if (doc.setBypassed (inspectedId, ! n->bypassed))
                commit();
    };
    // Every knob drag / click in the inspector is one undo step.
    inspector->onEditBegin = [this] (const juce::String& step)
    {
        if (const auto* n = doc.view().findNode (inspectedId))
            doc.beginGesture (step.toStdString() + " (" + GraphDocument::displayName (doc.view(), *n) + ")");
    };
    inspector->onEditEnd = [this]
    {
        if (! doc.inGesture())
            return;
        doc.syncValues (engine.getGraphSnapshot());
        doc.endGesture();
        updateToolbar();
    };

    // The main graph (D38): channels on the left, outputs on the right. The
    // Voice picker swaps the "Voice" subgraph (Mic -> Voice -> Virtual mic)
    // for a My Library graph; "Save to My Library" keeps a subgraph.
    GraphDocument::channelNames = [this] (const std::string& id) { return engine.getChannelName (id).toStdString(); };
    graphBox.setTitle ("Voice");
    graphBox.setPlaceholder ("Voice: none");
    graphBox.setTooltip ("Which My Library graph runs in the Voice subgraph (Microphone -> Voice -> Virtual mic)");
    graphBox.onChange = [this] (const juce::String& id)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<GraphEditor> (this), id]
        {
            if (safe != nullptr)
                safe->useAsVoice (id.toStdString());
        });
    };
    saveAsButton.setTooltip ("Save the selected subgraph (or the Voice) into My Library");
    saveAsButton.onClick = [this] { saveAs(); };
    runsOn.setColourRole ((int) Role::textSecondary);
    for (auto* c : std::initializer_list<juce::Component*> { &menuButton, &undoButton, &redoButton, &graphCaption, &graphBox,
                                                            &saveAsButton, &runsOn })
        addAndMakeVisible (c);
    updateGraphRow();

    const auto live = engine.getGraphSnapshot();
    doc.reset (live);
    lastApplied = live;
    issues = GraphRules::check (live);
    refresh();
    updateToolbar();
    updateInspector();
}

GraphEditor::~GraphEditor()
{
    GraphDocument::channelNames = nullptr;
}

void GraphEditor::commit (bool notify, bool pullValues)
{
    if (pullValues)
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
        it = doc.view().findNode (*it) == nullptr ? selection.erase (it) : std::next (it);
    if (canvas->selectedWire
        && std::find (doc.view().connections.begin(), doc.view().connections.end(), *canvas->selectedWire) == doc.view().connections.end())
        canvas->selectedWire.reset();
    refresh();
    updateToolbar();
    updateInspector();
    canvas->repaint();
    if (notify && onGraphChanged)
        onGraphChanged();
}

void GraphEditor::undoRedo (bool redo)
{
    // Keep the live values in the step being left (so redo brings them back),
    // then apply the restored values to the engine as they are.
    if (doc.inGesture())
        return;
    doc.syncValues (engine.getGraphSnapshot());
    const auto scopeBefore = doc.scopePath();
    if (redo ? doc.redo() : doc.undo())
    {
        commit (true, false);
        if (doc.scopePath() != scopeBefore)
            canvas->fit();
    }
}

void GraphEditor::enterSubgraph (const std::string& instanceId)
{
    flushTextSettings();
    if (! doc.enterSubgraph (instanceId))
        return;
    selection.clear();
    canvas->selectedWire.reset();
    refresh();
    updateInspector();
    canvas->userMovedView = false;
    canvas->fit();
}

void GraphEditor::leaveSubgraphTo (int level)
{
    flushTextSettings();
    bool any = false;
    while ((int) doc.scopePath().size() > juce::jmax (0, level) && doc.exitSubgraph())
        any = true;
    if (! any)
        return;
    selection.clear();
    canvas->selectedWire.reset();
    refresh();
    updateInspector();
    canvas->userMovedView = false;
    canvas->fit();
}

bool GraphEditor::openVoice()
{
    leaveSubgraphTo (0);
    if (doc.graph().findNode (maingraph::voiceNodeId) == nullptr)
        return false;
    enterSubgraph (maingraph::voiceNodeId);
    return doc.inSubgraph();
}

void GraphEditor::copyAndPasteSelection (juce::Point<float> at)
{
    if (canvas->copySelection())
        canvas->pasteAt (at);
}

std::string GraphEditor::runtimeId (const std::string& viewId) const
{
    return runtimePrefix + viewId;
}

void GraphEditor::refresh()
{
    updateGraphRow();
    const auto live = engine.getGraphSnapshot();
    if (! sameLayout (live, lastApplied))
    {
        // The main graph was changed outside the editor (Mixer routes, a
        // channel added, a voice hotkey): follow it. (While the document has errors, `live` still equals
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
    // Inside a subgraph the canvas shows the first instance's live nodes
    // ("<instance>/<node>" in the flattened graph that runs).
    auto& rt = engine.getGraph();
    runtimePrefix = doc.inSubgraph() ? rt.firstInstancePrefix (doc.scopePath().back()) : std::string();
    const bool scopeRuns = ! doc.inSubgraph() || ! runtimePrefix.empty();
    const auto& flat = rt.getFlatGraph();
    const auto nowMs = juce::Time::getMillisecondCounter();
    std::map<std::string, Canvas::Runtime> info;
    for (const auto& n : doc.view().nodes)
    {
        Canvas::Runtime r;
        const auto rid = runtimeId (n.id);
        const auto* applied = doc.inSubgraph() ? flat.findNode (rid) : lastApplied.findNode (n.id);
        if (auto node = rt.getNode (rid); scopeRuns && node != nullptr && applied != nullptr && applied->type == n.type)
        {
            r.running = true;
            r.skipped = node->canSkip();
            r.bypassable = node->isBypassable();
            r.latency = node->getLatencySamples();
            r.creative = node->getCreativeDelaySamples();
            // Trigger lamps: on while the trigger is on, and for 300 ms after a fire.
            bool on = false;
            int fires = -1;
            if (auto d = std::dynamic_pointer_cast<DetectorNode> (node))
            {
                on = d->isActive();
                fires = d->getFireCount();
                r.lamp = true;
            }
            else if (auto l = std::dynamic_pointer_cast<EventLogicNode> (node))
            {
                on = l->isActive();
                r.lamp = true;
            }
            if (r.lamp)
            {
                auto& memo = lampMemo[rid];
                if (fires >= 0 && fires != memo.fires)
                {
                    if (memo.fires >= 0)
                        memo.until = nowMs + 300;
                    memo.fires = fires;
                }
                r.lit = on || nowMs < memo.until;
            }
        }
        else if (n.type == "subgraph" || n.type == "sub_in" || n.type == "sub_out")
        {
            // Not nodes of their own once flattened: running when their contents are.
            const auto prefix = runtimeId (n.id) + "/";
            r.running = n.type != "subgraph" ? scopeRuns
                                             : std::any_of (flat.nodes.begin(), flat.nodes.end(), [&] (const NodeSpec& f)
                                                            { return f.id.compare (0, prefix.size(), prefix) == 0; });
            if (n.type == "subgraph" && r.running)
                for (const auto& f : flat.nodes)
                    if (f.id.compare (0, prefix.size(), prefix) == 0)
                        if (auto inner = rt.getNode (f.id))
                            r.latency = juce::jmax (r.latency, inner->getLatencySamples());
        }
        info[n.id] = r;
    }
    std::map<std::pair<std::string, std::string>, int> align;
    if (const auto* plan = rt.getPlan())
        for (const auto& e : plan->getAppliedAlignment())
        {
            const auto& from = e.connection.from.node;
            const auto& to = e.connection.to.node;
            if (runtimePrefix.empty() ? (from.find ('/') == std::string::npos && to.find ('/') == std::string::npos)
                                      : (from.rfind (runtimePrefix, 0) == 0 && to.rfind (runtimePrefix, 0) == 0
                                         && from.find ('/', runtimePrefix.size()) == std::string::npos
                                         && to.find ('/', runtimePrefix.size()) == std::string::npos))
                align[{ from.substr (runtimePrefix.size()), to.substr (runtimePrefix.size()) }] = e.samples;
        }
    const double sr = rt.getSampleRate() > 0.0 ? rt.getSampleRate() : 48000.0;
    const bool changed = info.size() != canvas->runtime.size() || align != canvas->alignment || sr != canvas->sampleRate
                         || std::any_of (info.begin(), info.end(), [&] (const auto& kv)
                                         {
                                             auto it = canvas->runtime.find (kv.first);
                                             return it == canvas->runtime.end() || it->second.running != kv.second.running
                                                    || it->second.lit != kv.second.lit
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
    if (! inspectedId.empty() && inspector->getNode() == nullptr && rt.getNode (runtimeId (inspectedId)) != nullptr)
        updateInspector();
    if (recording && recordButton != nullptr)
        recordReference();   // polls the recording until it's done
    updateMatchLog();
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
    const auto& view = doc.view();
    const auto* spec = view.findNode (id);
    auto node = spec != nullptr ? engine.getGraph().getNode (runtimeId (id)) : nullptr;
    if (node != nullptr && (node->getTypeId() != spec->type || (! doc.inSubgraph() && lastApplied.findNode (id) == nullptr)))
        node = nullptr;

    if (spec == nullptr)
    {
        inspectorCard.setTitle (doc.inSubgraph() ? "Subgraph" : "Node");
        nodeTitle.setText (selection.empty() ? (doc.inSubgraph() ? "Editing a subgraph" : "Nothing selected")
                                             : juce::String ((int) selection.size()) + " nodes selected");
        juce::String help;
        if (! selection.empty())
            help = "Delete removes them; Ctrl+D duplicates, Ctrl+C copies (paste into any graph with Ctrl+V), Ctrl+G makes them a subgraph.";
        else if (doc.inSubgraph())
            help = "Changes here apply to every use of this subgraph. Subgraph Input / Output nodes are its ports (add them from "
                   "the Subgraphs menu; top to bottom = port order).\n\nEsc or the path at the top goes back.";
        else
            help = "Click a node to see its settings. Drag from an output (right) to an input (left) to connect. "
                   "An input takes one wire (a new one replaces it); mix signals with Add or Blend, or hear the difference between two with Subtract. Dashed wires carry triggers "
                   "(\"when this happens\") to actions (\"do that\"). Square ports carry control values (a number such as a direction or a pitch): "
                   "e.g. Pitch Follower -> Map Range -> 3D Panner's Azimuth.\n\n"
                   "Right-click empty space, Add node or Ctrl+F (search) to add a node. Shift+drag selects several; Ctrl+C / Ctrl+V copy and paste, "
                   "Ctrl+G makes a subgraph. Drag empty space to move around, mouse wheel to zoom, F to fit.\n\n"
                   "Your own subgraphs: Graph > Subgraph > New empty subgraph (or Ctrl+G on selected nodes). "
                   "Delete removes the selection (or right-click a node > Delete).\n\n"
                   "This is the one main graph: channels on the left, outputs on the right. Changes are saved automatically. Pick a voice above, or Graph > Save to My Library to keep a subgraph.";
        nodeInfo.setText (help);
        inspector->setNode (nullptr);
        inspector->setVisible (false);
        bypassButton.setVisible (false);
        buildNodeExtras (nullptr, nullptr);
        resized();
        return;
    }
    const auto* info = builtinNodeRegistry().find (spec->type);
    inspectorCard.setTitle (info != nullptr ? juce::String (info->category) : juce::String ("Node"));
    nodeTitle.setText (nodeLabel (view, *spec));
    juce::String text = info != nullptr ? juce::String (info->description) : juce::String();
    if (spec->type == "subgraph")
    {
        const auto def = spec->props.count ("def") != 0 ? spec->props.at ("def") : std::string();
        const int uses = doc.countInstances (def);
        const auto* d = view.findSubgraph (def);
        const int inside = innerNodeCount (d);
        text = "A subgraph with " + juce::String (inside) + (inside == 1 ? " node" : " nodes") + " inside";
        text << (uses > 1 ? ", used " + juce::String (uses) + " times (they share nodes and settings)." : juce::String ("."));
        text << " Open it (or double-click) to change what's inside; right-click to rename or expand it.";
    }
    else if (node == nullptr && spec->type != "sub_in" && spec->type != "sub_out")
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
    bypassButton.setTooltip (spec->bypassed ? "Switch this node back on (it is skipped now: its input goes straight to its output)"
                                            : "Switch off = skip this node: its input goes straight to its output, unchanged, "
                                              "without removing it or its wires. Shown as a grey dashed box marked OFF.");
    if (spec->bypassed)
        text << (text.isEmpty() ? "" : "\n\n") << "Switched OFF: skipped, so its input goes straight to its output. Switch it on to hear it again.";
    nodeInfo.setText (text);
    buildNodeExtras (spec, node);
    resized();
}

void GraphEditor::buildNodeExtras (const NodeSpec* spec, const std::shared_ptr<IAudioNode>& node)
{
    const std::string id = spec != nullptr ? spec->id : std::string();
    if (id == extrasFor && id.empty())
        return;
    if (id == extrasFor)
    {
        // Same node: refresh values the user isn't editing (undo, other views).
        for (auto& t : textSettings)
            if (! t->field->hasKeyboardFocus (true))
            {
                auto it = spec->props.find (t->prop);
                t->field->setText (it != spec->props.end() ? juce::String (it->second) : juce::String(), false);
            }
        if (fireButton != nullptr)
            fireButton->setEnabled (node != nullptr);
        if (recordButton != nullptr && ! recording)
            recordButton->setEnabled (node != nullptr);
        return;
    }

    // Rebuilt only when the selection moves to another node, never from a
    // field's own callback (that would delete the field while it runs).
    // Unsaved typing is saved first (the commit re-enters here and rebuilds).
    if (! textSettings.empty() && ! flushingText)
    {
        flushTextSettings();
        if (extrasFor == id)
            return;
    }
    textSettings.clear();
    fireButton.reset();
    recordButton.reset();
    openSubgraphButton.reset();
    matchLog.reset();
    recording = false;
    extrasFor = id;
    if (spec == nullptr)
        return;

    struct Text { const char* type; const char* prop; const char* caption; const char* hint; const char* pick; };
    static const Text texts[] = {
        { "trig_keyword", "keyword", "Keyword or phrase", "e.g. banana, or: open the door (several: comma-separated)", nullptr },
        { "trig_match", "sound", "Reference sound file", "a short WAV / MP3 / FLAC, or record one below", "Choose file..." },
        { "act_sound", "pad", "Soundboard pad", "name of a pad", "Pick pad..." },
        { "act_notify", "message", "Message", "shown as a notification", nullptr },
        { "input", "channel", "Channel", "in_1 = the microphone, master = every app, soundboard", "Pick channel..." },
        { "output", "output", "Output", "out_1 = the main output (virtual mic)", "Pick output..." },
        { "sub_in", "name", "Port name", "e.g. Voice, Sidechain, Trigger", nullptr },
        { "sub_out", "name", "Port name", "e.g. Wet, Trigger", nullptr },
    };
    for (const auto& t : texts)
    {
        if (spec->type != t.type)
            continue;
        auto ts = std::make_unique<TextSetting>();
        ts->nodeId = id;
        ts->prop = t.prop;
        ts->caption = std::make_unique<TextLabel> (t.caption, TextLabel::Style::small);
        ts->caption->setColourRole ((int) Role::textSecondary);
        ts->field = std::make_unique<juce::TextEditor>();
        styleTextField (*ts->field);
        ts->field->setTextToShowWhenEmpty (t.hint, col (Role::textDisabled));
        ts->field->setTitle (t.caption);
        if (auto it = spec->props.find (t.prop); it != spec->props.end())
            ts->field->setText (juce::String (it->second), false);
        const std::string nodeId = id, prop = t.prop;
        auto apply = [this, nodeId, prop, field = ts->field.get()]
        {
            if (doc.setTextProperty (nodeId, prop, field->getText().trim().toStdString()))
                commit();
        };
        ts->field->onReturnKey = apply;
        ts->field->onFocusLost = apply;
        if (t.pick != nullptr)
        {
            ts->pick = std::make_unique<PushButton> (t.pick, PushButton::Kind::neutral);
            auto* pickRaw = ts->pick.get();
            if (spec->type == "act_sound")
                ts->pick->onClick = [this, nodeId, pickRaw] { choosePad (pickRaw, nodeId); };
            else if (spec->type == "input" || spec->type == "output")
                ts->pick->onClick = [this, nodeId, pickRaw, output = spec->type == "output"]
                {
                    // The Mixer's channels (D38): sources for a Channel node, outputs for an Output node.
                    juce::PopupMenu menu;
                    std::vector<std::string> ids;
                    const auto* n = doc.view().findNode (nodeId);
                    const auto current = n == nullptr ? std::string() : output ? maingraph::outputOf (*n) : maingraph::sourceOf (*n);
                    for (const auto& c : engine.getChannels())
                        if ((c.kind == AudioEngine::ChannelKind::output) == output)
                        {
                            ids.push_back (c.id);
                            const auto kind = c.kind == AudioEngine::ChannelKind::output ? juce::String ("output")
                                            : c.kind == AudioEngine::ChannelKind::apps   ? juce::String (c.master ? "every other app" : "apps")
                                                                                         : juce::String ("input device");
                            menu.addItem ((int) ids.size(), c.name + "  (" + kind + ")", true, current == c.id);
                        }
                    if (! output)
                    {
                        ids.push_back (kSoundboardSourceId);   // D41
                        menu.addItem ((int) ids.size(), "Soundboard  (every soundboard sound)", true, current == kSoundboardSourceId);
                    }
                    menu.addSeparator();
                    menu.addItem (-1, "Add channels in the Mixer (Add channel)", false, false);
                    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (pickRaw),
                                        [safe = juce::Component::SafePointer<GraphEditor> (this), ids, nodeId, output] (int r)
                                        {
                                            if (safe == nullptr || r <= 0 || r > (int) ids.size())
                                                return;
                                            if (safe->doc.setTextProperty (nodeId, output ? "output" : "channel", ids[(size_t) r - 1]))
                                                safe->commit();
                                        });
                };
            else
                ts->pick->onClick = [this, nodeId] { chooseSoundFile (nodeId); };
            inspectorCard.addAndMakeVisible (*ts->pick);
        }
        inspectorCard.addAndMakeVisible (*ts->caption);
        inspectorCard.addAndMakeVisible (*ts->field);
        textSettings.push_back (std::move (ts));
    }
    if (spec->type == "trig_button")
    {
        fireButton = std::make_unique<PushButton> ("Fire", PushButton::Kind::primary, Icon::bolt);
        fireButton->setTooltip ("Sends one trigger now (to test what it's connected to)");
        fireButton->onClick = [this]
        {
            if (auto b = engine.getGraph().getNodeAs<ButtonTriggerNode> (runtimeId (inspectedId)))
                b->press();
        };
        fireButton->setEnabled (node != nullptr);
        inspectorCard.addAndMakeVisible (*fireButton);
    }
    if (spec->type == "trig_keyword")
    {
        matchLog = std::make_unique<TextLabel> (juce::String(), TextLabel::Style::small);
        matchLog->setJustification (juce::Justification::topLeft);
        matchLog->setColourRole ((int) Role::textSecondary);
        inspectorCard.addAndMakeVisible (*matchLog);
        updateMatchLog();
    }
    if (spec->type == "trig_match")
    {
        recordButton = std::make_unique<PushButton> ("Record reference (2 s)", PushButton::Kind::primary, Icon::mic);
        recordButton->setTooltip ("Records the next 2 seconds of this node's input as the sound to listen for");
        recordButton->onClick = [this] { recordReference(); };
        recordButton->setEnabled (node != nullptr);
        inspectorCard.addAndMakeVisible (*recordButton);
    }
    if (spec->type == "subgraph")
    {
        openSubgraphButton = std::make_unique<PushButton> ("Open subgraph", PushButton::Kind::primary, Icon::subgraph);
        openSubgraphButton->onClick = [this, nodeId = id] { enterSubgraph (nodeId); };
        inspectorCard.addAndMakeVisible (*openSubgraphButton);
    }
}

void GraphEditor::updateMatchLog()
{
    if (matchLog == nullptr)
        return;
    juce::String text = "HEARD RECENTLY (newest first)\n";
    auto kw = engine.getGraph().getNodeAs<KeywordTriggerNode> (runtimeId (inspectedId));
    const auto matches = kw != nullptr ? kw->getRecentMatches() : std::vector<KeywordTriggerNode::Match> {};
    if (matches.empty())
        text << (kw == nullptr ? "Not running." : "Nothing yet. Say the word: every time the recogniser hears something close, "
                                                  "it shows here with the reason it fired or didn't.");
    for (auto it = matches.rbegin(); it != matches.rend(); ++it)
        text << juce::Time (it->timeMs).formatted ("%H:%M:%S") << "  " << juce::String (KeywordTriggerNode::describe (*it)) << "\n";
    if (text != matchLog->getText())
    {
        matchLog->setText (text.trimEnd());
        matchLog->setTip ("Every time the recogniser hears something like the keyword it is listed here. "
                          "Fired = the trigger went off. Near miss = it sounded a bit like it: raise Sensitivity. "
                          "Too short / not voiced / too quiet = the second check turned it down (noise, a cough, "
                          "or the word was cut off). Cooldown = it fired again within the Cooldown time.");
        resized();
    }
}

void GraphEditor::flushTextSettings()
{
    if (flushingText)
        return;
    const juce::ScopedValueSetter<bool> guard (flushingText, true);
    bool changed = false;
    for (auto& t : textSettings)
        if (doc.view().findNode (t->nodeId) != nullptr
            && doc.setTextProperty (t->nodeId, t->prop, t->field->getText().trim().toStdString()))
            changed = true;
    if (changed)
        commit();   // may rebuild textSettings (re-entrant updateInspector): nothing is touched after this
}

void GraphEditor::recordReference()
{
    auto match = engine.getGraph().getNodeAs<SoundMatchNode> (runtimeId (inspectedId));
    if (match == nullptr)
    {
        recording = false;
        if (recordButton != nullptr)
        {
            recordButton->setButtonText ("Record reference (2 s)");
            recordButton->setEnabled (false);
        }
        return;
    }
    if (! recording)
    {
        match->startRecording (2.0);
        recording = true;
        recordButton->setButtonText ("Recording... make the sound");
        recordButton->setEnabled (false);
        return;
    }
    if (match->isRecording())
        return;
    const auto samples = match->takeRecording();
    if (samples.empty())
        return;   // not finished yet (or audio stopped)
    recording = false;
    recordButton->setButtonText ("Record again (2 s)");
    recordButton->setEnabled (true);

    // Keep the take as a WAV next to the settings, so the voice can be saved and reloaded.
    const auto dir = SettingsStore::getAppDataDirectory().getChildFile ("sound-match");
    dir.createDirectory();
    const auto file = dir.getNonexistentChildFile ("reference-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S"), ".wav", false);
    juce::WavAudioFormat wav;
    {
        std::unique_ptr<juce::OutputStream> out (file.createOutputStream().release());
        if (out != nullptr)
            if (auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions {}.withSampleRate (16000.0).withNumChannels (1).withBitsPerSample (16)))
            {
                const float* ch[] = { samples.data() };
                writer->writeFromFloatArrays (ch, 1, (int) samples.size());
            }
    }
    if (! file.existsAsFile())
    {
        // Couldn't write: still use the take for this session.
        const auto err = match->setReference (samples.data(), (int) samples.size(), 16000.0);
        if (! err.empty())
            dialogs.message ("Couldn't use the recording", juce::String (err));
        return;
    }
    if (doc.setTextProperty (inspectedId, "sound", file.getFullPathName().toStdString()))
        commit();
}

void GraphEditor::choosePad (juce::Component* anchor, const std::string& nodeId)
{
    const auto pads = engine.getSoundboard().getPads();
    if (pads.empty())
    {
        dialogs.message ("No pads yet", "Add sounds on the Soundboard first; then pick one here.");
        return;
    }
    auto names = std::make_shared<juce::StringArray>();
    juce::PopupMenu menu;
    for (const auto& p : pads)
    {
        names->add (p.settings.name);
        menu.addItem (names->size(), p.settings.name);
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
                        [safe = juce::Component::SafePointer<GraphEditor> (this), names, nodeId] (int r)
                        {
                            if (safe == nullptr || r <= 0 || r > names->size())
                                return;
                            if (safe->doc.setTextProperty (nodeId, "pad", (*names)[r - 1].toStdString()))
                                safe->commit();
                        });
}

void GraphEditor::chooseSoundFile (const std::string& nodeId)
{
    chooser = std::make_unique<juce::FileChooser> ("Reference sound", juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<GraphEditor> (this), nodeId] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr || fc.getResult() == juce::File())
                                  return;
                              if (safe->doc.setTextProperty (nodeId, "sound", fc.getResult().getFullPathName().toStdString()))
                                  safe->commit();
                          });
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
    // The template becomes the voice (one undo step): the Voice subgraph's
    // contents, or a new Voice subgraph between the mic and the main output.
    const auto* t = findGraphTemplate (templateId);
    if (t == nullptr)
        return;
    auto g = doc.graph();
    if (! maingraph::setVoice (g, t->graph, t->name))
    {
        insertAsSubgraph (juce::String (t->name), t->graph);
        return;
    }
    std::string err;
    doc.exitToTop();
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
            top.add (new NodeMenuRow (Icon::search, col (Role::accent), "Search...", "Find any node by name or what it does", false, true));
            for (const auto& cat : cats)
            {
                juce::StringArray names;
                Icon icon = Icon::graph;
                bool anyEnabled = false;
                if (cat == "Subgraph")
                {
                    // As in the real menu (top level): ready-made subgraphs.
                    icon = Icon::subgraph;
                    anyEnabled = true;
                    for (const auto& st : subgraphTemplates())
                    {
                        names.add (juce::String (st.name));
                        if (cat == open)
                            sub.add (new NodeMenuRow (Icon::subgraph, t.nodeHue (cat), juce::String (st.name), juce::String (st.description), false, true));
                    }
                }
                else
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
    // One main graph (D38): "new" means a new subgraph inside it.
    newEmptySubgraph();
}

void GraphEditor::clearGraph()
{
    // Back to plain wires: channel and output nodes stay (with the wires
    // between them); everything else goes. The mic plays on the main output.
    auto g = doc.graph();
    NodeGraph plain;
    for (const auto& n : g.nodes)
        if (n.type == "input" || n.type == "output")
            plain.nodes.push_back (n);
    for (const auto& c : g.connections)
        if (plain.findNode (c.from.node) != nullptr && plain.findNode (c.to.node) != nullptr)
            plain.connections.push_back (c);
    const auto mics = maingraph::nodesOf (plain, "in_1");
    if (maingraph::routesFrom (plain, "in_1").empty())
        maingraph::setDirectRoute (plain, "in_1", "out_1", true);
    juce::ignoreUnused (mics);
    std::string err;
    doc.exitToTop();
    if (doc.importJson (plain.toJson().toStdString(), &err))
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
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton),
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
                              // An imported graph comes in as a subgraph of the main graph (D38).
                              std::string err;
                              GraphDocument probe;
                              if (! probe.importJson (file.loadFileAsString().toStdString(), &err))
                              {
                                  safe->dialogs.message ("Couldn't import \"" + file.getFileName() + "\"", juce::String (err) + "\n\nNothing was changed.");
                                  return;
                              }
                              auto name = file.getFileNameWithoutExtension();
                              if (name.endsWithIgnoreCase (".graph"))
                                  name = name.dropLastCharacters (6);
                              safe->insertAsSubgraph (name, probe.graph());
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
    if (doc.view().findNode (id) != nullptr)
        selection.insert (id);
    updateInspector();
    canvas->repaint();
}

void GraphEditor::fitToView()
{
    canvas->fit();
}

void GraphEditor::zoomTo (float zoom, juce::Point<float> worldTopLeft)
{
    canvas->zoom = zoom;
    canvas->offset = -worldTopLeft * zoom;
    canvas->userMovedView = true;
    canvas->repaint();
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
    s << "  |  " << (int) doc.view().nodes.size() << " nodes  |  " << (lat == 0 ? juce::String ("0 ms") : msText (lat, sr));
    if (aligned > 0)
        s << "  |  " << aligned << " aligned";
    return s;
}

void GraphEditor::paint (juce::Graphics&) {}

void GraphEditor::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    {
        // ONE bar: Graph menu, the Voice picker, Undo / Redo, Save to My Library, a hint.
        auto row = r.removeFromTop (m.rowHeight);
        r.removeFromTop (m.space2);
        graphCaption.setVisible (false);
        const auto place = [&row] (juce::Component& c, int w, int gap)
        {
            c.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (gap);
        };
        place (menuButton, menuButton.getIdealWidth(), m.space2);
        const int boxW = juce::jlimit (150, m.labelColumn * 2 + m.space6, row.getWidth() / 4);
        graphBox.setBounds (row.removeFromLeft (boxW).withSizeKeepingCentre (boxW, m.inputHeight));
        row.removeFromLeft (m.space2);
        place (undoButton, undoButton.getIdealWidth(), m.space1);
        place (redoButton, redoButton.getIdealWidth(), m.space3);
        place (saveAsButton, saveAsButton.getIdealWidth(), m.space3);
        runsOn.setBounds (row);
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
    lines = juce::jlimit (1, 22, lines + 1);
    nodeInfo.setBounds (c.removeFromTop ((int) ((float) lines * font.getHeight() * 1.25f) + m.space1));
    c.removeFromTop (m.space2);
    if (bypassButton.isVisible())
    {
        auto row = c.removeFromTop (m.rowHeight);
        bypassButton.setBounds (row.removeFromLeft (bypassButton.getIdealWidth()));
        c.removeFromTop (m.space3);
    }
    for (auto& t : textSettings)
    {
        t->caption->setBounds (c.removeFromTop (m.captionHeight));
        auto row = c.removeFromTop (m.inputHeight);
        if (t->pick != nullptr)
        {
            t->pick->setBounds (row.removeFromRight (t->pick->getIdealWidth()));
            row.removeFromRight (m.space2);
        }
        t->field->setBounds (row);
        c.removeFromTop (m.space3);
    }
    for (auto* b : { fireButton.get(), recordButton.get(), openSubgraphButton.get() })
        if (b != nullptr)
        {
            b->setBounds (c.removeFromTop (m.rowHeight).withWidth (juce::jmin (c.getWidth(), b->getIdealWidth())));
            c.removeFromTop (m.space3);
        }
    if (matchLog != nullptr)
    {
        int logLines = 0;
        for (const auto& para : juce::StringArray::fromLines (matchLog->getText()))
            logLines += para.isEmpty() ? 1 : (int) std::ceil (juce::GlyphArrangement::getStringWidth (font, para) / juce::jmax (1.0f, (float) c.getWidth() * 0.92f));
        const int h = juce::jmin (c.getHeight() / 2, (int) ((float) juce::jmax (2, logLines) * font.getHeight() * 1.25f) + m.space2);
        matchLog->setBounds (c.removeFromBottom (h));
        c.removeFromBottom (m.space2);
    }
    inspector->setBounds (c);
}

//==============================================================================
void GraphEditor::showSubgraphMenu()
{
    juce::PopupMenu menu;
    const bool canGroup = ! selection.empty();
    const auto* one = selection.size() == 1 ? doc.view().findNode (*selection.begin()) : nullptr;
    const bool isSub = one != nullptr && one->type == "subgraph";
    menu.addSectionHeader ("Your own subgraphs");
    menu.addItem (1, "New empty subgraph...");
    menu.addItem (2, canGroup ? "Make subgraph from the " + juce::String ((int) selection.size()) + " selected node" + (selection.size() == 1 ? "" : "s") + "   Ctrl+G"
                              : juce::String ("Make subgraph from selected nodes   Ctrl+G  (select some first)"),
                  canGroup);
    menu.addItem (3, "Open the selected subgraph   Enter", isSub);
    menu.addItem (4, "Ungroup the selected subgraph   Ctrl+Shift+G", isSub);
    menu.addSeparator();
    menu.addItem (-1, "Ready-made ones: Add node > Subgraphs", false, false);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton),
                        [safe = juce::Component::SafePointer<GraphEditor> (this)] (int r)
                        {
                            if (safe == nullptr)
                                return;
                            if (r == 1)
                                safe->newEmptySubgraph();
                            else if (r == 2)
                                safe->canvas->makeSubgraph();
                            else if (r == 3 && safe->selection.size() == 1)
                                safe->enterSubgraph (*safe->selection.begin());
                            else if (r == 4)
                                safe->canvas->expandSelected();
                        });
}

void GraphEditor::newEmptySubgraph (std::optional<juce::Point<float>> world)
{
    const auto& m = metrics();
    const auto at = world.value_or (canvas->toWorld (canvas->getLocalBounds().getCentre().toFloat())
                                    - juce::Point<float> (m.graphNodeWidth * 0.5f, m.graphNodeHeight * 0.5f));
    auto safe = juce::Component::SafePointer<GraphEditor> (this);
    dialogs.prompt ("New subgraph", "Name", "My subgraph", "Create",
                    [safe, at] (const juce::String& name)
                    {
                        if (safe == nullptr)
                            return;
                        const auto& mm = metrics();
                        SubgraphDef d;
                        d.id = "sg_new";
                        d.name = name.trim().isEmpty() ? std::string ("My subgraph") : name.trim().toStdString();
                        const float w = mm.graphNodeWidth + mm.graphGrid * 6.0f;
                        d.nodes.push_back ({ "sub_in_1", "sub_in", {}, { { "name", "In" } }, 0.0f, 0.0f });
                        d.nodes.push_back ({ "sub_out_1", "sub_out", {}, { { "name", "Out" } }, w * 2.0f, 0.0f });
                        d.connections.push_back ({ { "sub_in_1", 0 }, { "sub_out_1", 0 } });
                        const float grid = mm.graphGrid;
                        std::string why;
                        const auto id = safe->doc.insertSubgraph (d, std::round (at.x / grid) * grid, std::round (at.y / grid) * grid, &why);
                        if (id.empty())
                        {
                            safe->dialogs.message ("Can't add the subgraph", juce::String (why));
                            return;
                        }
                        safe->selection = { id };
                        safe->commit();
                        safe->enterSubgraph (id);   // straight inside, to add its nodes
                    });
}

void GraphEditor::updateGraphRow()
{
    auto& lib = engine.getLibrary();
    const auto voiceName = engine.getVoiceName();
    const auto key = lib.getChangeCounter() * 1000003u + std::hash<std::string> {} (voiceName.toStdString() + lib.getActiveId());
    if (key == graphRowKey || graphBox.isPopupOpen())
        return;
    graphRowKey = key;
    std::vector<DropdownItem> items;
    for (const auto* v : lib.all())
    {
        const juce::String detail = v->isGraphVoice() ? juce::String ((int) v->graph->nodes.size()) + " nodes"
                                  : v->effects.empty() ? juce::String ("no effects")
                                                       : juce::String ((int) v->effects.size()) + (v->effects.size() == 1 ? " effect" : " effects");
        items.push_back ({ v->id, v->name, v->builtin ? "Starters" : "My Library", true, detail });
    }
    graphBox.setItems (std::move (items));
    // The active library entry while the Voice subgraph still has its name.
    const auto* active = lib.find (lib.getActiveId());
    graphBox.setSelectedId (active != nullptr && voiceName.isNotEmpty() && active->name == voiceName ? juce::String (active->id) : juce::String());
    graphBox.setPlaceholder (voiceName.isNotEmpty() ? "Voice: " + voiceName : juce::String ("Voice: none"));
    const juce::String text = "Channels on the left, outputs on the right. Double-click a subgraph to edit it. Changes are live and saved automatically.";
    runsOn.setText (text);
    runsOn.setTip (text);
    resized();
}

void GraphEditor::useAsVoice (const std::string& libraryId)
{
    if (libraryId.empty() || engine.getLibrary().find (libraryId) == nullptr)
        return;
    flushTextSettings();
    if (doc.inGesture())
        doc.endGesture();
    // Through the document, so it is one undo step like any other edit.
    const auto* p = engine.getLibrary().find (libraryId);
    auto g = doc.graph();
    const auto standalone = p->isGraphVoice() ? *p->graph : voice::buildGraph (p->effects);
    if (g.findNode (maingraph::voiceNodeId) == nullptr)
    {
        // No Voice subgraph any more: let the engine put one back between the mic and the main output.
        const auto error = engine.applyLibraryVoice (libraryId);
        if (error.isNotEmpty())
            dialogs.message ("Couldn't use \"" + p->name + "\"", error);
        refresh();
        return;
    }
    if (! maingraph::replaceDefinition (g, maingraph::voiceNodeId, standalone, p->name.toStdString()))
        return;
    std::string err;
    doc.exitToTop();
    if (doc.importJson (g.toJson().toStdString(), &err))
    {
        engine.getLibrary().setActiveId (libraryId);
        selection.clear();
        commit();
    }
    else
        dialogs.message ("Couldn't use \"" + p->name + "\"", juce::String (err));
    graphRowKey = ~std::uint64_t {};
    updateGraphRow();
}

void GraphEditor::insertAsSubgraph (const juce::String& name, const NodeGraph& standalone)
{
    // A library graph, template or imported file becomes a subgraph of the
    // graph being edited, in the middle of the view (wire it up yourself).
    flushTextSettings();
    if (doc.inGesture())
        doc.endGesture();
    const auto& m = metrics();
    const auto at = canvas->toWorld (canvas->getLocalBounds().getCentre().toFloat())
                    - juce::Point<float> (m.graphNodeWidth * 0.5f, m.graphNodeHeight * 0.5f);
    const float grid = m.graphGrid;
    std::string why;
    const auto clip = maingraph::asSubgraphClip (standalone, name.toStdString());
    const auto fresh = doc.paste (clip.toJson().toStdString(), std::round (at.x / grid) * grid, std::round (at.y / grid) * grid, &why);
    if (fresh.empty())
    {
        dialogs.message ("Couldn't add \"" + name + "\"", why.empty() ? juce::String ("It isn't a usable graph.") : juce::String (why));
        return;
    }
    selection = { fresh.begin(), fresh.end() };
    commit();
}

std::string GraphEditor::selectedDefinition() const
{
    // The selected subgraph, else the one being edited, else the Voice.
    if (selection.size() == 1)
        if (const auto* n = doc.view().findNode (*selection.begin()); n != nullptr && n->type == "subgraph")
            if (auto it = n->props.find ("def"); it != n->props.end())
                return it->second;
    if (doc.inSubgraph())
        return doc.scopePath().back();
    if (const auto* n = doc.graph().findNode (maingraph::voiceNodeId); n != nullptr && n->type == "subgraph")
        if (auto it = n->props.find ("def"); it != n->props.end())
            return it->second;
    return {};
}

void GraphEditor::saveNow()
{
    flushTextSettings();
    engine.saveNow();
}

void GraphEditor::saveAs()
{
    flushTextSettings();
    const auto defId = selectedDefinition();
    const auto* d = doc.graph().findSubgraph (defId);
    if (d == nullptr)
    {
        dialogs.message ("Save to My Library", "Select a subgraph first: My Library keeps subgraphs (the Voice, or one you made with Ctrl+G).");
        return;
    }
    auto& lib = engine.getLibrary();
    dialogs.prompt ("Save to My Library", "NAME", lib.uniqueName (juce::String (d->name)), "Save",
                    [safe = juce::Component::SafePointer<GraphEditor> (this), defId] (const juce::String& name)
                    {
                        if (safe == nullptr)
                            return;
                        if (safe->engine.saveSubgraphToLibrary (defId, name.trim().isEmpty() ? juce::String ("My graph") : name.trim()).empty())
                            safe->dialogs.message ("My Library is full", "Delete some graphs to make room.");
                        safe->graphRowKey = ~std::uint64_t {};
                        safe->updateGraphRow();
                    },
                    VoiceLibrary::kMaxNameLength);
}

void GraphEditor::showGraphMenu()
{
    juce::PopupMenu menu;
    menu.addItem (1, "Add node...    (right-click the canvas, Ctrl+F)");
    juce::PopupMenu sub;
    const bool canGroup = ! selection.empty();
    const auto* one = selection.size() == 1 ? doc.view().findNode (*selection.begin()) : nullptr;
    const bool isSub = one != nullptr && one->type == "subgraph";
    sub.addItem (40, "New empty subgraph...");
    sub.addItem (41, "Make subgraph from the selected nodes   Ctrl+G", canGroup);
    sub.addItem (42, "Open the selected subgraph   Enter", isSub);
    sub.addItem (43, "Ungroup the selected subgraph   Ctrl+Shift+G", isSub);
    menu.addSubMenu ("Subgraph", sub);
    menu.addSeparator();

    // My Library and templates come in as subgraphs (D38): there is one graph.
    auto& lib = engine.getLibrary();
    std::vector<std::string> libIds;
    juce::PopupMenu fromLib, asVoice, removeLib;
    for (const bool builtin : { false, true })
    {
        fromLib.addSectionHeader (builtin ? "Starters" : "My Library");
        asVoice.addSectionHeader (builtin ? "Starters" : "My Library");
        for (const auto* v : lib.all())
            if (v->builtin == builtin)
            {
                libIds.push_back (v->id);
                const int k = (int) libIds.size() - 1;
                fromLib.addItem (1000 + k, v->name);
                asVoice.addItem (3000 + k, v->name, true, v->name == engine.getVoiceName());
                if (! builtin)
                    removeLib.addItem (5000 + k, v->name);
            }
    }
    menu.addSubMenu ("Use as the Voice", asVoice);
    menu.addSubMenu ("Add from My Library (as a subgraph)", fromLib);
    juce::PopupMenu fresh;
    const auto& templates = graphTemplates();
    for (size_t i = 0; i < templates.size(); ++i)
        fresh.addItem (100 + (int) i, juce::String (templates[i].name) + "  -  "
                                          + juce::String (templates[i].description).upToFirstOccurrenceOf (".", false, false));
    menu.addSubMenu ("Add a template (as a subgraph)", fresh);
    menu.addSeparator();
    menu.addItem (20, "Save now   Ctrl+S   (changes save automatically)");
    menu.addItem (21, "Save the selected subgraph to My Library...", selectedDefinition().size() > 0);
    menu.addSubMenu ("Delete from My Library", removeLib, removeLib.getNumItems() > 0);
    menu.addSeparator();
    menu.addItem (30, "Import a graph file (as a subgraph)...");
    menu.addItem (31, "Export the main graph...");
    menu.addSeparator();
    menu.addItem (32, "Arrange nodes");
    menu.addItem (33, "Fit to view   F");
    menu.addItem (34, "Remove all effects (keeps channels and outputs, undoable)");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton),
                        [safe = juce::Component::SafePointer<GraphEditor> (this), libIds] (int r)
    {
        if (safe == nullptr || r <= 0)
            return;
        auto& ed = *safe;
        const auto& list = graphTemplates();
        auto libraryGraph = [&ed] (const std::string& id) -> std::optional<std::pair<juce::String, NodeGraph>>
        {
            const auto* v = ed.engine.getLibrary().find (id);
            if (v == nullptr)
                return std::nullopt;
            return std::make_pair (v->name, v->isGraphVoice() ? *v->graph : voice::buildGraph (v->effects));
        };
        if (r == 1)
        {
            const auto& m = metrics();
            const float step = m.graphGrid * (float) (ed.addCount++ % 5);
            const auto at = ed.canvas->getLocalBounds().getCentre().toFloat()
                            + juce::Point<float> (step - m.graphNodeWidth * 0.5f, step - m.graphNodeHeight * 0.5f) * ed.canvas->zoom;
            ed.canvas->showAddMenu (at, &ed.menuButton);
        }
        else if (r >= 100 && r - 100 < (int) list.size())
            ed.insertAsSubgraph (juce::String (list[(size_t) r - 100].name), list[(size_t) r - 100].graph);
        else if (r >= 1000 && r - 1000 < (int) libIds.size())
        {
            if (const auto g = libraryGraph (libIds[(size_t) r - 1000]))
                ed.insertAsSubgraph (g->first, g->second);
        }
        else if (r >= 3000 && r - 3000 < (int) libIds.size())
            ed.useAsVoice (libIds[(size_t) r - 3000]);
        else if (r >= 5000 && r - 5000 < (int) libIds.size())
        {
            const auto id = libIds[(size_t) r - 5000];
            if (const auto* v = ed.engine.getLibrary().find (id))
                ed.dialogs.confirm ("Delete \"" + v->name + "\"?", "It's removed from My Library. Subgraphs made from it stay in the main graph.", "Delete",
                                    [safe, id]
                                    {
                                        if (safe != nullptr)
                                        {
                                            safe->engine.getLibrary().remove (id);
                                            safe->graphRowKey = ~std::uint64_t {};
                                            safe->updateGraphRow();
                                        }
                                    }, true);
        }
        else if (r == 20)
            ed.saveNow();
        else if (r == 21)
            ed.saveAs();
        else if (r == 30)
            ed.importGraph();
        else if (r == 31)
            ed.exportGraph();
        else if (r == 32)
        {
            if (ed.doc.autoArrange (metrics().graphNodeWidth + metrics().graphGrid * 2.0f, metrics().graphNodeHeight + metrics().graphGrid * 2.0f))
            {
                ed.commit();
                ed.canvas->fit();
            }
        }
        else if (r == 33)
            ed.canvas->fit();
        else if (r == 34)
            ed.clearGraph();
        else if (r == 40)
            ed.newEmptySubgraph();
        else if (r == 41)
            ed.canvas->makeSubgraph();
        else if (r == 42 && ed.selection.size() == 1)
            ed.enterSubgraph (*ed.selection.begin());
        else if (r == 43)
            ed.canvas->expandSelected();
    });
}

} // namespace vc::ui
