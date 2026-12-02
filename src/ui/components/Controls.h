#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Icons.h"

#include <functional>

namespace vc::ui {

/** Single-line text field look: body font, text vertically centred, side
    indent from the spacing tokens. Colours come from the look-and-feel. */
void styleTextField (juce::TextEditor& editor);

/** Rotary knob with a caption and value text. Double-click resets to default. */
class Knob final : public juce::Component
{
public:
    Knob (juce::String caption, double min, double max, double defaultValue, double interval = 0.0);

    juce::Slider& slider() noexcept { return knob; }
    void setValue (double v, juce::NotificationType n = juce::dontSendNotification) { knob.setValue (v, n); }
    double getValue() const { return knob.getValue(); }
    void setFormatter (std::function<juce::String (double)> f) { formatter = std::move (f); repaint(); }
    void setSkewForCentre (double centre) { knob.setSkewFactorFromMidPoint (centre); }
    std::function<void (double)> onChange;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String caption;
    juce::Slider knob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    std::function<juce::String (double)> formatter;
};

/** Linear fader (horizontal or vertical) with accent fill and round thumb. */
class Fader final : public juce::Slider
{
public:
    Fader (bool horizontal, double min, double max, double defaultValue, double interval = 0.0);
    std::function<juce::String (double)> formatter;
    juce::String getTextFromValue (double v) override { return formatter ? formatter (v) : juce::Slider::getTextFromValue (v); }
};

/** Pill-shaped toggle with optional icon. On = filled with `onColour` (accent by default). */
class ToggleChip final : public juce::Button
{
public:
    explicit ToggleChip (juce::String text, Icon icon = Icon::none);
    void setOnColourRole (int role) { onRole = role; repaint(); }
    void setIcon (Icon i) { icon = i; repaint(); }
    /** Compact square variant (e.g. "M" mute buttons in row headers). */
    void setCompact (bool c) { compact = c; repaint(); }
    /** Checkbox look: a ticked or empty box before the label, no coloured
        fill, so on / off reads at a glance (red fills read as "muted"). */
    void setCheckStyle (bool c) { checkStyle = c; repaint(); }
    int getIdealWidth() const;

    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    Icon icon;
    int onRole = -1;        // Role as int; -1 = accent
    bool compact = false;
    bool checkStyle = false;
};

/** Icon-only button with hover background. Optional toggle colouring. */
class IconButton final : public juce::Button
{
public:
    explicit IconButton (Icon icon, juce::String tooltip = {});
    void setIcon (Icon i) { icon = i; repaint(); }
    void setOnColourRole (int role) { onRole = role; repaint(); }
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    Icon icon;
    int onRole = -1;
};

/** Accent "primary" or neutral push button with optional icon. */
class PushButton final : public juce::Button
{
public:
    enum class Kind { primary, neutral, danger, ghost };
    PushButton (juce::String text, Kind kind = Kind::neutral, Icon icon = Icon::none);
    void setKind (Kind k) { kind = k; repaint(); }
    int getIdealWidth() const;
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    Kind kind;
    Icon icon;
};

/** A row of mutually-exclusive segments. */
class SegmentedControl final : public juce::Component,
                               public juce::SettableTooltipClient
{
public:
    explicit SegmentedControl (juce::StringArray items = {});
    void setItems (juce::StringArray items);
    void setIcons (std::vector<Icon> icons) { segmentIcons = std::move (icons); repaint(); }
    /** Optional per-segment tooltips (shown while hovering that segment). */
    void setItemTooltips (juce::StringArray tips) { itemTips = std::move (tips); }
    void setSelectedIndex (int i, juce::NotificationType n = juce::sendNotification);
    int getSelectedIndex() const noexcept { return selected; }
    int getIdealWidth() const;
    /** Narrower than ideal + has icons: draws icons only (labels become tooltips). */
    bool isIconsOnly() const;
    int getMinimumWidth() const { return 44 * items.size() + 6; }
    /** Text-only controls wrap onto more rows instead of truncating labels:
        the rows needed at `width` (1 when everything fits or icons are used).
        The owner gives the control rows * its normal row height. */
    int getRowsForWidth (int width) const;
    juce::String getTooltip() override;
    std::function<void (int)> onChange;

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    /** Screen readers: a combo box whose value is the selected segment
        (settable by name; "press" moves to the next one). */
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    const juce::StringArray& getItems() const noexcept { return items; }

private:
    int indexAt (juce::Point<int>) const;
    juce::Rectangle<float> segmentBounds (int i) const;
    juce::StringArray items;
    std::vector<Icon> segmentIcons;
    juce::StringArray itemTips;
    int selected = 0, hovered = -1;
};

/** Rounded surface with an optional title row. Children are laid out by the owner
    inside getContentBounds(). */
class Card : public juce::Component
{
public:
    explicit Card (juce::String title = {});
    void setTitle (juce::String t) { title = std::move (t); repaint(); }
    void setSubtitle (juce::String s) { subtitle = std::move (s); repaint(); }
    void setHighlighted (bool h) { highlighted = h; repaint(); }
    juce::Rectangle<int> getContentBounds() const;
    juce::Rectangle<int> getTitleBounds() const;
    void paint (juce::Graphics&) override;

protected:
    juce::String title, subtitle;
    bool highlighted = false;
};

/** Round colour swatch (accent picker, pad colours). */
class Swatch final : public juce::Button
{
public:
    explicit Swatch (juce::Colour c, juce::String name);
    void setColour (juce::Colour c) { colour = c; repaint(); }
    juce::Colour getSwatchColour() const noexcept { return colour; }
    void setShowsPlus (bool p) { plus = p; repaint(); }
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;

private:
    juce::Colour colour;
    bool plus = false;
};

/** Small secondary text label that follows the theme. */
class TextLabel final : public juce::Component,
                        public juce::SettableTooltipClient
{
public:
    enum class Style { body, secondary, small, title, display, caps };
    explicit TextLabel (juce::String text = {}, Style s = Style::body);
    void setText (juce::String t) { if (t != text) { text = std::move (t); repaint(); } }
    const juce::String& getText() const noexcept { return text; }
    void setStyle (Style s) { style = s; repaint(); }
    void setJustification (juce::Justification j) { just = j; repaint(); }
    void setColourRole (int role) { colourRole = role; repaint(); }
    /** Sets a tooltip and lets the label receive the mouse so it can show. */
    void setTip (const juce::String& tip) { setTooltip (tip); setInterceptsMouseClicks (tip.isNotEmpty(), false); }
    void paint (juce::Graphics&) override;
    /** Screen readers: static text. */
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    juce::String text;
    Style style;
    juce::Justification just = juce::Justification::centredLeft;
    int colourRole = -1;
};

} // namespace vc::ui
