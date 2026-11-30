#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "graph/GraphDocument.h"
#include "graph/GraphRules.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <map>
#include <memory>
#include <set>

namespace vc::ui {

class CatalogueBrowser;
class EffectInspector;

/**
    The Graph workspace: a node editor for the live voice.

    Left: palette (search + categories; drag a node onto the canvas or
    double-click it). Centre: canvas with nodes and wires - drag nodes to move
    them, drag from an output port (right side) to an input port (left side) to
    connect, click a wire or node and press Delete to remove it, right-click
    for more. Wheel zooms, dragging the background pans. Right: the selected
    node's settings (the same inspector as the Voice view).

    Edits are LIVE: after each change the graph is checked (GraphRules) and, if
    it has no errors, applied with a click-free swap (nodes keep their state).
    While it has errors the previous working graph keeps playing and the
    problem is shown. Undo / Redo (Ctrl+Z / Ctrl+Y) cover structure, moves,
    switching nodes on/off, templates and imports. Templates, JSON import and
    export are in the toolbar.

    Message thread only.
*/
class GraphEditor final : public juce::Component,
                          public juce::DragAndDropContainer
{
public:
    GraphEditor (AudioEngine& engine, DialogHost& dialogs);
    ~GraphEditor() override;

    /** UI timer (~5 Hz while visible): picks up voice changes made elsewhere
        (Voice view, library), live values and per-node latency. */
    void refresh();

    /** After the editor changed the running voice (other views refresh). */
    std::function<void()> onGraphChanged;
    /** "Save voice" (stores the graph in My Library, like Ctrl+S). */
    std::function<void()> onSave;

    // Screenshot / test hooks
    void selectNode (const std::string& id);
    void fitToView();
    GraphDocument& getDocument() noexcept { return doc; }
    /** Applies a template like the toolbar menu (undoable). */
    void loadTemplate (const std::string& templateId);
    /** Shows a rubber-band connection from (node, output port) to a canvas point (screenshots). */
    void previewConnection (const std::string& node, int port, juce::Point<float> to);
    /** Checks the document and applies it if it has no errors (after any edit). */
    void commit (bool notify = true);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Canvas;
    friend class Canvas;

    void updateInspector();
    void updateToolbar();
    void showTemplatesMenu();
    void importGraph();
    void exportGraph();
    void addNodeAt (const std::string& type, juce::Point<float> world);
    juce::String statusText() const;

    AudioEngine& engine;
    DialogHost& dialogs;
    GraphDocument doc;
    NodeGraph lastApplied;            // what the engine runs (structure + layout)
    std::vector<GraphIssue> issues;
    juce::String applyError;          // engine refused (rare)
    std::set<std::string> selection;
    int paletteAdds = 0;

    std::unique_ptr<Canvas> canvas;
    std::unique_ptr<CatalogueBrowser> palette;
    std::unique_ptr<EffectInspector> inspector;
    Card paletteCard { "Nodes" }, inspectorCard { "Node" };
    PushButton undoButton { "Undo", PushButton::Kind::ghost, Icon::reset };
    PushButton redoButton { "Redo", PushButton::Kind::ghost };
    PushButton templatesButton { "Templates", PushButton::Kind::neutral, Icon::layers };
    PushButton importButton { "Import", PushButton::Kind::ghost, Icon::folder };
    PushButton exportButton { "Export", PushButton::Kind::ghost, Icon::copy };
    PushButton arrangeButton { "Arrange", PushButton::Kind::ghost, Icon::grid };
    PushButton fitButton { "Fit", PushButton::Kind::ghost, Icon::search };
    PushButton saveButton { "Save voice", PushButton::Kind::primary, Icon::star };
    TextLabel nodeTitle { {}, TextLabel::Style::body };
    TextLabel nodeInfo { {}, TextLabel::Style::small };
    PushButton bypassButton { "Switch off", PushButton::Kind::neutral, Icon::power };
    PushButton deleteButton { "Delete", PushButton::Kind::danger, Icon::trash };
    std::unique_ptr<juce::FileChooser> chooser;
    std::string inspectedId;
};

} // namespace vc::ui
