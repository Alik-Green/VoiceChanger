#pragma once

#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "graph/GraphDocument.h"
#include "graph/GraphRules.h"
#include "ui/components/Chrome.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <map>
#include <memory>
#include <set>

namespace vc::ui {

class EffectInspector;

/**
    The Graph workspace: a node editor for the live voice.

    Centre: canvas with nodes and wires. Right-click (or double-click) the
    background, or use Add node, for the add menu (categories, icons in the
    category hue). Drag nodes to move them, drag from an output port (right
    side) to an input port (left side) to connect - an input takes one wire, a
    new one replaces it - click a wire or node and press Delete to remove it,
    right-click a node or wire for more. Node outlines use the category hue. Wheel zooms, dragging the background pans. Right: the selected
    node's settings (the same inspector as the Voice view).

    Edits are LIVE: after each change the graph is checked (GraphRules) and, if
    it has no errors, applied with a click-free swap (nodes keep their state).
    While it has errors the previous working graph keeps playing and the
    problem is shown. Undo / Redo (Ctrl+Z / Ctrl+Y) cover structure, moves,
    switching nodes on/off, templates, New (clear / simple chain) and imports.
    Everything else (Add node, New graph, templates, saved graphs, Save /
    Save as, import, export, arrange, subgraphs) is in the Graph menu.

    ONE main graph (D38): Channel nodes (the microphone, other inputs, Master
    and app channels) on the left, Output nodes (the virtual mic, headphones)
    on the right, effects and nestable subgraphs in between. The "Voice"
    subgraph (Microphone -> Voice -> Virtual mic) is what the Voice picker and
    voice hotkeys swap; My Library graphs, templates and imported files come
    in as subgraphs, and any subgraph can be saved to My Library. Every edit
    is saved automatically.

    Message thread only.
*/
class GraphEditor final : public juce::Component
{
public:
    GraphEditor (AudioEngine& engine, DialogHost& dialogs);
    ~GraphEditor() override;

    /** UI timer (~5 Hz while visible): picks up voice changes made elsewhere
        (Voice view, library), live values and per-node latency. */
    void refresh();

    /** After the editor changed the running voice (other views refresh). */
    std::function<void()> onGraphChanged;
    /** Ctrl+S / Graph > Save: saves now (edits are saved automatically anyway). */
    void saveNow();
    /** Save to My Library: the selected subgraph (or the one being edited, or the Voice). */
    void saveAs();
    /** Runs a My Library graph as the Voice subgraph (undoable). */
    void useAsVoice (const std::string& libraryId);
    /** Adds a standalone graph (library, template, file) as a subgraph in the middle of the view. */
    void insertAsSubgraph (const juce::String& name, const NodeGraph& standalone);
    /** Opens the Graph menu (screenshots: shows nothing offscreen). */
    void showGraphMenu();

    // Screenshot / test hooks
    void selectNode (const std::string& id);
    void fitToView();
    /** Screenshots: a fixed view (zoom, world point at the canvas's top-left). */
    void zoomTo (float zoom, juce::Point<float> worldTopLeft);
    GraphDocument& getDocument() noexcept { return doc; }
    /** Makes a template the Voice subgraph (undoable). */
    void loadTemplate (const std::string& templateId);
    /** Removes every effect: channel and output nodes stay, the mic plays on the main output (undoable). */
    void clearGraph();
    /** A new empty subgraph (asks for a name). */
    void newGraph();
    /** Screenshots: a static rendering of the add-node menu with `openCategory`'s submenu open. */
    static std::unique_ptr<juce::Component> createAddMenuPreview (const juce::String& openCategory);
    /** Shows a rubber-band connection from (node, output port) to a canvas point (screenshots). */
    void previewConnection (const std::string& node, int port, juce::Point<float> to);
    /** Checks the document and applies it if it has no errors (after any
        edit). `pullValues` first copies the live parameter values into the
        document (off after undo / redo, which restore values). */
    void commit (bool notify = true, bool pullValues = true);
    /** Undo (or redo) one step, values included. */
    void undoRedo (bool redo);
    /** Edit inside a subgraph instance (double-click); back out to `level` (0 = top). */
    void enterSubgraph (const std::string& instanceId);
    void leaveSubgraphTo (int level);
    /** Opens the Voice subgraph (from anywhere); false if the main graph has none. */
    bool openVoice();
    /** Screenshots: copy the selection to the clipboard and paste it at a canvas point. */
    void copyAndPasteSelection (juce::Point<float> at);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Canvas;
    friend class Canvas;

    void updateInspector();
    void updateToolbar();
    void showTemplatesMenu();
    void showSubgraphMenu();
    /** Asks for a name, adds an empty subgraph (Input -> Output) at `world`
        (or the middle of the view) and opens it. */
    void newEmptySubgraph (std::optional<juce::Point<float>> world = std::nullopt);
    /** The bar: the Voice picker and the hint. */
    void updateGraphRow();
    /** The definition "Save to My Library" saves ("" = none). */
    std::string selectedDefinition() const;
    void importGraph();
    void exportGraph();
    void addNodeAt (const std::string& type, juce::Point<float> world);
    /** Runtime id of a node in the view (inside a subgraph: the first instance's copy). */
    std::string runtimeId (const std::string& viewId) const;
    void buildNodeExtras (const NodeSpec* spec, const std::shared_ptr<IAudioNode>& node);
    void recordReference();
    void choosePad (juce::Component* anchor, const std::string& nodeId);
    void chooseSoundFile (const std::string& nodeId);
    juce::String statusText() const;

    AudioEngine& engine;
    DialogHost& dialogs;
    GraphDocument doc;
    NodeGraph lastApplied;            // what the engine runs (structure + layout)
    std::vector<GraphIssue> issues;
    juce::String applyError;          // engine refused (rare)
    std::set<std::string> selection;
    int addCount = 0;

    std::unique_ptr<Canvas> canvas;
    std::unique_ptr<EffectInspector> inspector;
    Card inspectorCard { "Node" };
    PushButton menuButton { "Graph", PushButton::Kind::primary, Icon::menu };
    PushButton undoButton { "Undo", PushButton::Kind::ghost, Icon::reset };
    PushButton redoButton { "Redo", PushButton::Kind::ghost };
    TextLabel graphCaption { "Graph", TextLabel::Style::secondary };
    Dropdown graphBox;
    PushButton saveAsButton { "Save to My Library...", PushButton::Kind::ghost, Icon::star };
    TextLabel runsOn { {}, TextLabel::Style::small };
    std::uint64_t graphRowKey = ~std::uint64_t {};
    TextLabel nodeTitle { {}, TextLabel::Style::body };
    TextLabel nodeInfo { {}, TextLabel::Style::small };
    PushButton bypassButton { "Switch off", PushButton::Kind::neutral, Icon::power };
    std::unique_ptr<juce::FileChooser> chooser;
    std::string inspectedId;
    juce::String lastStatus;
    std::string runtimePrefix;
    struct LampMemo { int fires = -1; juce::uint32 until = 0; };
    std::map<std::string, LampMemo> lampMemo;   // trigger lamps: last fire count, lit until     // "" at the top level, "<instance>/" inside a subgraph

    // Node extras in the inspector: text settings (keyword, sound file, pad,
    // message, port name) and action buttons (Fire, Record reference).
    struct TextSetting
    {
        std::string nodeId, prop;
        std::unique_ptr<TextLabel> caption;
        std::unique_ptr<juce::TextEditor> field;
        std::unique_ptr<PushButton> pick;   // "Pick pad" / "Choose file"
    };
    std::vector<std::unique_ptr<TextSetting>> textSettings;
    /** Saves every text field whose text differs from the graph (a field being
        edited when the user clicks elsewhere). JUCE delivers a TextEditor's
        focus loss ASYNCHRONOUSLY, so a field deleted by a selection change in
        the same click would otherwise lose the edit. */
    void flushTextSettings();
    bool flushingText = false;
    std::unique_ptr<PushButton> fireButton, recordButton, openSubgraphButton;
    /** Keyword trigger: the recent matches and why each did or didn't fire. */
    std::unique_ptr<TextLabel> matchLog;
    void updateMatchLog();
    std::string extrasFor;         // node id the extras were built for
    int extrasHeight = 0;
    bool recording = false;
};

} // namespace vc::ui
