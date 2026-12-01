#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "graph/NodeRegistry.h"
#include "Controls.h"
#include "Icons.h"

#include <functional>
#include <vector>

namespace vc::ui {

/** Icon for a node type (catalogue rows, graph nodes, chain rows). */
Icon iconForNodeType (const std::string& type);

struct CatalogueEntry
{
    juce::String id, name, category, description;
    bool enabled = true;
    juce::String note;   // e.g. "coming soon", "adds latency"
    Icon icon = Icon::graph;
};

/** Catalogue entries from the node registry. `effectsOnly` = the voice
    effect catalogue; otherwise every placeable graph node type (the graph
    editor's add menu), including disabled "coming soon" types. */
std::vector<CatalogueEntry> catalogueEntries (const NodeRegistry& registry, bool effectsOnly);

/**
    Searchable, categorised list of node types: a search field (type to
    filter by name, category or description), category chips (All + one per
    category) and rows with a description. Disabled entries are shown but
    can't be chosen. Arrows + Enter, double-click or a single click choose.
*/
class CatalogueBrowser final : public juce::Component,
                               private juce::ListBoxModel,
                               private juce::TextEditor::Listener
{
public:
    explicit CatalogueBrowser (std::vector<CatalogueEntry> entries, bool singleClickChooses = true);
    ~CatalogueBrowser() override;

    std::function<void (const juce::String& id)> onChoose;
    void focusSearch();
    void setSearchText (const juce::String& t);
    void setSearchPlaceholder (const juce::String& t);
    /** Rows can be dragged (description "node:<id>") onto a DragAndDropTarget
        inside the nearest DragAndDropContainer. (Was the Graph editor's
        palette; since v0.2.0 the editor uses its add menu instead.) */
    void setDragEnabled (bool shouldDrag) { dragEnabled = shouldDrag; }
    int getNumVisible() const noexcept { return (int) visible.size(); }

    void resized() override;

private:
    int getNumRows() override { return (int) visible.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void returnKeyPressed (int row) override;
    void textEditorTextChanged (juce::TextEditor&) override { refilter(); }
    void textEditorReturnKeyPressed (juce::TextEditor&) override { choose (list.getSelectedRow()); }
    bool keyPressed (const juce::KeyPress&) override;
    juce::String getNameForRow (int row) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override;
    bool dragEnabled = false;

    void refilter();
    void choose (int row);

    std::vector<CatalogueEntry> entries;
    std::vector<int> visible;
    juce::StringArray categories;
    juce::String category;   // "" = All
    bool singleClick;
    juce::TextEditor search;
    juce::OwnedArray<ToggleChip> chips;
    juce::ListBox list { "Catalogue", this };
};

} // namespace vc::ui
