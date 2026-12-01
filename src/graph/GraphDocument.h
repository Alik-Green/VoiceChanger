#pragma once

#include "NodeGraph.h"
#include "NodeRegistry.h"

#include <map>
#include <string>
#include <vector>

namespace vc {

/**
    The Graph editor's document: a NodeGraph plus undo / redo. Pure (no JUCE
    GUI, no engine), message thread, unit-tested.

    Every edit is one undo step (named for the Edit menu / tooltips). Drags are
    gestures: beginGesture() before the first move, endGesture() after the
    last; the whole drag is one step. Parameter values are NOT undo steps (they
    change continuously from the inspector); call syncValues() with the live
    graph before an edit so undo snapshots carry the current values.

    History holds at most kMaxUndo snapshots per direction.
*/
class GraphDocument
{
public:
    static constexpr int kMaxUndo = 100;

    explicit GraphDocument (const NodeRegistry& registry = builtinNodeRegistry());

    const NodeGraph& graph() const noexcept { return doc; }
    /** Replaces the document and clears the history (e.g. after the voice was
        changed outside the editor). */
    void reset (const NodeGraph& g);
    /** Copies params / bypass from `live` into nodes with the same id and type
        (values only, never structure). Not an undo step. Returns true if
        anything changed. */
    bool syncValues (const NodeGraph& live);

    /** Adds a node of `type` at (x, y). Returns its new id ("type_N"), or "" if
        the type is unknown or unavailable (e.g. Neural Voice). */
    std::string addNode (const std::string& type, float x, float y);
    /** Removes nodes and their connections (one step). */
    bool removeNodes (const std::vector<std::string>& ids);
    /** Connects an output port to an input port. `why` explains a refusal in
        plain language (cycle, port, duplicate). An input takes ONE wire:
        connecting an input that is already fed replaces its wire (one undo
        step). Mixing is done with an Add / Blend / Mixer node. */
    bool connect (const PortRef& from, const PortRef& to, std::string* why = nullptr);
    bool disconnect (const Connection& c);
    /** Removes every connection to or from `id` (one step). */
    bool disconnectAll (const std::string& id);
    bool setBypassed (const std::string& id, bool bypassed);
    /** Copies nodes (values included) offset by one grid step, with the
        connections between them. Returns the new ids. */
    std::vector<std::string> duplicate (const std::vector<std::string>& ids, float offset = 48.0f);
    /** Arranges the nodes in columns by signal depth (one step). */
    bool autoArrange (float columnWidth = 200.0f, float rowHeight = 110.0f);

    /** Moves (absolute positions). Inside a gesture no step is recorded per
        call; outside one, each call is a step. */
    bool moveNodes (const std::map<std::string, std::pair<float, float>>& positions);
    void beginGesture (const std::string& name);
    void endGesture();
    bool inGesture() const noexcept { return gesture; }

    /** Replaces the document with `json` (one step, undoable). Rejects JSON
        that isn't a structurally valid graph of known node types; `error`
        says why. Rule problems (no output...) are allowed: the editor shows
        them and doesn't apply the graph until they are fixed. */
    bool importJson (const std::string& json, std::string* error = nullptr);
    std::string exportJson() const { return doc.toJson().toStdString(); }

    bool canUndo() const noexcept { return ! undoStack.empty(); }
    bool canRedo() const noexcept { return ! redoStack.empty(); }
    std::string undoName() const { return canUndo() ? undoStack.back().name : std::string(); }
    std::string redoName() const { return canRedo() ? redoStack.back().name : std::string(); }
    bool undo();
    bool redo();
    /** Increments on every change (edits, undo / redo, reset, import). */
    std::uint64_t getRevision() const noexcept { return revision; }

    /** Display name: the registry's name, numbered when the type repeats
        ("Pitch Shift 2"); "Soundboard" for the soundboard source. */
    static std::string displayName (const NodeGraph& g, const NodeSpec& n, const NodeRegistry& registry = builtinNodeRegistry());
    /** Input / output port labels ("Voice", "Soundboard", "A", "B", or ""). */
    static std::string inputPortName (const std::string& type, int port);

private:
    struct Step
    {
        std::string name;
        NodeGraph before;
    };
    void record (std::string name);   // snapshot `doc` before an edit
    void changed() { ++revision; }

    const NodeRegistry& registry;
    NodeGraph doc;
    std::vector<Step> undoStack, redoStack;
    bool gesture = false;
    Step gestureStart;
    std::uint64_t revision = 0;
};

} // namespace vc
