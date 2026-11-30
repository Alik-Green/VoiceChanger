#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "nodes/ParametricEqNode.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <array>
#include <memory>

namespace vc::ui {

/**
    Frequency-response view of a ParametricEqNode with draggable band handles.
    Drag = frequency + gain, mouse wheel = Q (peaks), double-click = enable/disable.
    Reads the node's TARGET settings (message thread); writes parameters atomically.
*/
class EqCurve final : public juce::Component
{
public:
    void setNode (std::shared_ptr<ParametricEqNode> n) { node = std::move (n); repaint(); }
    void setSelectedBand (int b) { selectedBand = b; repaint(); }
    std::function<void (int band)> onBandSelected;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    static constexpr float minHz = 20.0f, maxHz = 20000.0f, rangeDb = 24.0f;

private:
    juce::Rectangle<float> plotArea() const;
    float xForFreq (float f) const;
    float freqForX (float x) const;
    float yForDb (float db) const;
    float dbForY (float y) const;
    juce::Point<float> handlePos (int band) const;
    int bandAt (juce::Point<float>) const;

    std::shared_ptr<ParametricEqNode> node;
    int selectedBand = -1, hoverBand = -1, dragBand = -1;
};

/** One band: enable chip + frequency / gain / Q knobs. */
class EqBandStrip final : public juce::Component
{
public:
    EqBandStrip (int band);
    void bind (std::shared_ptr<ParametricEqNode> n);
    void syncFromNode();
    void setSelected (bool s) { selected = s; repaint(); }
    std::function<void()> onSelect;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override { if (onSelect) onSelect(); }

private:
    int band;
    std::shared_ptr<ParametricEqNode> node;
    ToggleChip enable;
    std::unique_ptr<Knob> freq, gain, q;
    bool selected = false;
};

/**
    Advanced inspector of one Equalizer voice effect: bypass, reset, response
    curve with draggable handles, and six band strips.
    Zero latency in every setting (minimum-phase IIR).
*/
class EqPanel final : public juce::Component
{
public:
    EqPanel (DialogHost& dialogs);

    /** The Equalizer effect to edit (nullptr = nothing). `name` is used in prompts. */
    void setNode (std::shared_ptr<ParametricEqNode> eq, juce::String name);
    std::shared_ptr<ParametricEqNode> getNode() const { return node; }
    /** Called after bypass changes from this panel. */
    std::function<void()> onBypassChanged;

    /** UI timer: pull node state into the controls. */
    void tick();

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    std::shared_ptr<ParametricEqNode> current() const { return node; }
    void selectBand (int b);

    DialogHost& dialogs;
    std::shared_ptr<ParametricEqNode> node;
    juce::String nodeName;
    int selectedBand = 2;
    ToggleChip bypass { "Bypass", Icon::power };
    PushButton reset { "Reset", PushButton::Kind::ghost, Icon::reset };
    TextLabel latencyNote { "Zero latency", TextLabel::Style::small };
    EqCurve curve;
    std::array<std::unique_ptr<EqBandStrip>, ParametricEqNode::numBands> strips;
    juce::uint64 lastHash = 0;
};

} // namespace vc::ui
