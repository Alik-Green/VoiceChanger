#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "graph/GraphRuntime.h"
#include "ui/components/Controls.h"

namespace vc::ui {

/**
    Read-only view of the live voice graph: nodes laid out by topological depth,
    connections as curves, per-node latency and bypass state. Left: node palette
    (including the disabled "Neural Voice (coming soon)" entry). Editing the
    graph arrives with the Stage 2 node-graph editor.
*/
class GraphView final : public juce::Component
{
public:
    explicit GraphView (GraphRuntime& graph);

    /** Re-reads the graph snapshot (cheap; call on the UI timer at a low rate). */
    void refresh();
    void paint (juce::Graphics&) override;
    void resized() override { layout(); }

private:
    struct PlacedNode
    {
        NodeSpec spec;
        juce::Rectangle<float> box;
        int latency = 0;
        bool bypassed = false;
    };
    void layout();
    juce::Rectangle<float> canvas() const;

    GraphRuntime& graph;
    NodeGraph snapshot;
    std::vector<PlacedNode> placed;
    juce::String lastJson;
};

} // namespace vc::ui
