#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "core/SettingsStore.h"
#include "ui/components/Controls.h"

namespace vc::ui {

/** Toolbar items that can be shown, hidden and reordered. */
struct ToolbarItemInfo
{
    juce::String id, name;
};
const std::vector<ToolbarItemInfo>& allToolbarItems();
juce::StringArray defaultToolbar();
/** Drops unknown ids and duplicates; empty -> default set. */
juce::StringArray sanitiseToolbar (const juce::StringArray& items);

/** Hue bar + saturation/value square + hex field. Drawn entirely by the app. */
class ColourPicker final : public juce::Component,
                           private juce::TextEditor::Listener
{
public:
    ColourPicker();
    void setColour (juce::Colour c, juce::NotificationType n = juce::dontSendNotification);
    juce::Colour getColour() const { return juce::Colour::fromHSV (hue, sat, val, 1.0f); }
    std::function<void (juce::Colour)> onChange;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    void textEditorReturnKeyPressed (juce::TextEditor&) override;
    void textEditorFocusLost (juce::TextEditor&) override;
    void update (juce::Point<float>, bool fromDown);
    void changed();
    juce::Rectangle<float> svArea() const;
    juce::Rectangle<float> hueArea() const;

    float hue = 0.6f, sat = 0.6f, val = 1.0f;
    int dragging = 0;   // 1 = sv, 2 = hue
    juce::TextEditor hex;
    juce::Image svImage;
    float svImageHue = -1.0f;
};

/** Appearance + toolbar settings (dialog content). Applies changes live. */
class SettingsPanel final : public juce::Component
{
public:
    explicit SettingsPanel (UiSettings initial);
    std::function<void (const UiSettings&)> onChange;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void emit();
    void syncAccentButtons();
    void rebuildToolbarRows();

    UiSettings settings;
    TextLabel themeLabel { "Theme", TextLabel::Style::caps }, accentLabel { "Accent", TextLabel::Style::caps },
        toolbarLabel { "Toolbar", TextLabel::Style::caps };
    SegmentedControl themeControl { { "Dark", "Light", "High contrast" } };
    juce::OwnedArray<Swatch> swatches;
    Swatch customSwatch { juce::Colours::white, "Custom colour" };
    ColourPicker picker;
    TextLabel customHint { "Pick any colour for a custom accent. Text on it stays readable automatically.", TextLabel::Style::small };

    struct ToolbarRow : public juce::Component
    {
        juce::ToggleButton show;
        IconButton up { Icon::arrowUp, "Move up" }, down { Icon::arrowDown, "Move down" };
        juce::String id;
        ToolbarRow()
        {
            addAndMakeVisible (show);
            addAndMakeVisible (up);
            addAndMakeVisible (down);
        }
        void resized() override;
    };
    juce::OwnedArray<ToolbarRow> toolbarRows;
    PushButton resetToolbar { "Reset toolbar", PushButton::Kind::ghost, Icon::reset };
};

} // namespace vc::ui
