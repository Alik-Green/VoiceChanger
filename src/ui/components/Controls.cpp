#include "Controls.h"

#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
juce::Colour roleColour (int role, Role fallback)
{
    return col (role < 0 ? fallback : (Role) role);
}

float textWidth (const juce::Font& f, const juce::String& s)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, s, 0.0f, 0.0f);
    // Slack: paint code fits text into exactly this width, and fitted text with
    // no horizontal squashing truncates on a sub-pixel overflow.
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 4.0f;
}
} // namespace

//==============================================================================
Knob::Knob (juce::String c, double min, double max, double def, double interval) : caption (std::move (c))
{
    knob.setRange (min, max, interval);
    knob.setValue (def, juce::dontSendNotification);
    knob.setDoubleClickReturnValue (true, def);
    knob.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    knob.setMouseDragSensitivity (180);
    knob.setVelocityBasedMode (false);
    knob.onValueChange = [this]
    {
        repaint();
        if (onChange)
            onChange (knob.getValue());
    };
    knob.setPopupDisplayEnabled (false, false, nullptr);
    addAndMakeVisible (knob);
}

void Knob::resized()
{
    auto r = getLocalBounds();
    r.removeFromBottom (30);
    knob.setBounds (r.withSizeKeepingCentre (juce::jmin (r.getWidth(), r.getHeight()), juce::jmin (r.getWidth(), r.getHeight())));
}

void Knob::paint (juce::Graphics& g)
{
    auto r = getLocalBounds();
    auto text = r.removeFromBottom (30);
    const auto& t = Theme::get();
    g.setFont (t.small (true));
    g.setColour (isEnabled() ? col (Role::text) : col (Role::textDisabled));
    g.drawText (formatter ? formatter (knob.getValue()) : juce::String (knob.getValue(), 2), text.removeFromTop (15),
                juce::Justification::centred);
    g.setFont (t.small());
    g.setColour (col (Role::textSecondary));
    g.drawText (caption, text, juce::Justification::centredTop);
}

//==============================================================================
Fader::Fader (bool horizontal, double min, double max, double def, double interval)
    : juce::Slider (horizontal ? juce::Slider::LinearHorizontal : juce::Slider::LinearVertical, juce::Slider::NoTextBox)
{
    setRange (min, max, interval);
    setValue (def, juce::dontSendNotification);
    setDoubleClickReturnValue (true, def);
    setPopupDisplayEnabled (true, true, nullptr);
    setVelocityBasedMode (false);
}

//==============================================================================
ToggleChip::ToggleChip (juce::String text, Icon i) : juce::Button (text), icon (i)
{
    setClickingTogglesState (true);
}

void styleTextField (juce::TextEditor& e)
{
    e.setFont (Theme::get().body());
    e.setJustification (juce::Justification::centredLeft);
    e.setIndents (metrics().space2, 0);
}

int ToggleChip::getIdealWidth() const
{
    if (compact)
        return 26;
    const float tw = getButtonText().isEmpty() ? 0.0f : textWidth (Theme::get().body (true), getButtonText());
    if (checkStyle)
        return (int) tw + 22 + 22;
    return (int) tw + (icon != Icon::none ? 22 : 0) + 24;
}

void ToggleChip::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const bool on = getToggleState();
    if (checkStyle)
    {
        const auto accent = roleColour (onRole, Role::accent);
        auto fill = col (Role::raised);
        if (down)
            fill = t.pressedOf (fill);
        else if (highlighted && isEnabled())
            fill = t.hoverOf (fill);
        const float rad = t.m().radiusControl;
        g.setColour (fill);
        g.fillRoundedRectangle (r, rad);
        g.setColour (on && isEnabled() ? accent : col (Role::divider));
        g.drawRoundedRectangle (r, rad, on ? 1.5f : t.m().divider);
        if (hasKeyboardFocus (false))
        {
            g.setColour (col (Role::focus));
            g.drawRoundedRectangle (r.expanded (1.0f), rad + 1.0f, 1.5f);
        }
        auto content = r.reduced (8.0f, 0.0f);
        const auto box = content.removeFromLeft (16.0f).withSizeKeepingCentre (16.0f, 16.0f);
        if (on)
        {
            g.setColour (isEnabled() ? accent : col (Role::textDisabled));
            g.fillRoundedRectangle (box, 3.0f);
            drawIcon (g, Icon::check, box.reduced (2.0f), juce::Colour (theme::readableOn (accent.getARGB())));
        }
        else
        {
            g.setColour (isEnabled() ? col (Role::textSecondary) : col (Role::textDisabled));
            g.drawRoundedRectangle (box.reduced (0.75f), 3.0f, 1.5f);
        }
        content.removeFromLeft (7.0f);
        g.setColour (! isEnabled() ? col (Role::textDisabled) : on ? col (Role::text) : col (Role::textSecondary));
        g.setFont (t.body (true));
        g.drawFittedText (getButtonText(), content.toNearestInt(), juce::Justification::centredLeft, 1);
        return;
    }
    const auto onColour = roleColour (onRole, Role::accent);
    auto fill = on ? onColour : col (Role::raised);
    if (! isEnabled())
        fill = fill.withMultipliedAlpha (0.5f);
    else if (down)
        fill = t.pressedOf (fill);
    else if (highlighted)
        fill = t.hoverOf (fill);

    const float rad = compact ? t.m().radiusControl - 2.0f : r.getHeight() * 0.5f;
    g.setColour (fill);
    g.fillRoundedRectangle (r, rad);
    if (! on)
    {
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, rad, t.m().divider);
    }
    if (hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (r.expanded (1.0f), rad + 1.0f, 1.5f);
    }

    const auto fg = ! isEnabled() ? col (Role::textDisabled)
                  : on ? juce::Colour (theme::readableOn (onColour.getARGB()))
                       : col (Role::text);
    auto content = r.reduced (compact ? 2.0f : 10.0f, 0.0f);
    if (icon != Icon::none)
    {
        const float s = juce::jmin (16.0f, r.getHeight() - 8.0f);
        if (getButtonText().isEmpty())
        {
            drawIcon (g, icon, content.withSizeKeepingCentre (s, s), fg);
            return;
        }
        drawIcon (g, icon, content.removeFromLeft (s).withSizeKeepingCentre (s, s), fg);
        content.removeFromLeft (6.0f);
    }
    g.setColour (fg);
    g.setFont (t.body (true));
    g.drawFittedText (getButtonText(), content.toNearestInt(),
                      compact || icon == Icon::none ? juce::Justification::centred : juce::Justification::centredLeft, 1, 1.0f);
}

//==============================================================================
IconButton::IconButton (Icon i, juce::String tip) : juce::Button (tip), icon (i)
{
    setTooltip (tip);
}

void IconButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    const bool on = getToggleState();
    if (on)
    {
        g.setColour (roleColour (onRole, Role::accent).withAlpha (0.18f));
        g.fillRoundedRectangle (r, t.m().radiusControl);
    }
    else if (highlighted || down)
    {
        g.setColour (down ? t.pressedOf (col (Role::hover)) : col (Role::hover));
        g.fillRoundedRectangle (r, t.m().radiusControl);
    }
    if (hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (r, t.m().radiusControl, 1.5f);
    }
    const auto c = ! isEnabled() ? col (Role::textDisabled)
                 : on ? roleColour (onRole, Role::accent)
                 : highlighted ? col (Role::text) : col (Role::textSecondary);
    const float s = juce::jmin (18.0f, juce::jmin (r.getWidth(), r.getHeight()) - 8.0f);
    drawIcon (g, icon, r.withSizeKeepingCentre (s, s), c);
}

//==============================================================================
PushButton::PushButton (juce::String text, Kind k, Icon i) : juce::Button (text), kind (k), icon (i) {}

int PushButton::getIdealWidth() const
{
    const float tw = getButtonText().isEmpty() ? 0.0f : textWidth (Theme::get().body (true), getButtonText());
    return (int) tw + (icon != Icon::none ? 24 : 0) + 28;
}

void PushButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    juce::Colour fill, fg;
    switch (kind)
    {
        case Kind::primary: fill = col (Role::accent); fg = col (Role::accentText); break;
        case Kind::danger:  fill = col (Role::danger); fg = juce::Colour (theme::readableOn (col (Role::danger).getARGB())); break;
        case Kind::ghost:   fill = juce::Colour(); fg = col (Role::text); break;
        case Kind::neutral: fill = col (Role::raised); fg = col (Role::text); break;
    }
    if (kind == Kind::ghost && (highlighted || down))
        fill = col (Role::hover);
    else if (down)
        fill = t.pressedOf (fill);
    else if (highlighted)
        fill = t.hoverOf (fill);
    if (! isEnabled())
    {
        fill = fill.withMultipliedAlpha (0.5f);
        fg = col (Role::textDisabled);
    }

    g.setColour (fill);
    g.fillRoundedRectangle (r, t.m().radiusControl);
    if (kind == Kind::neutral)
    {
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, t.m().radiusControl, t.m().divider);
    }
    if (hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (r.expanded (1.0f), t.m().radiusControl + 1.0f, 1.5f);
    }

    auto content = r.reduced (12.0f, 0.0f);
    const float tw = textWidth (t.body (true), getButtonText());
    const float iconW = icon != Icon::none ? (getButtonText().isEmpty() ? 16.0f : 22.0f) : 0.0f;
    content = content.withSizeKeepingCentre (juce::jmin (content.getWidth(), tw + iconW), content.getHeight());
    if (icon != Icon::none)
        drawIcon (g, icon, content.removeFromLeft (16.0f).withSizeKeepingCentre (16.0f, 16.0f), fg);
    if (getButtonText().isNotEmpty())
    {
        if (icon != Icon::none)
            content.removeFromLeft (6.0f);
        g.setColour (fg);
        g.setFont (t.body (true));
        g.drawFittedText (getButtonText(), content.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);
    }
}

//==============================================================================
SegmentedControl::SegmentedControl (juce::StringArray i) : items (std::move (i))
{
    setWantsKeyboardFocus (true);
}

void SegmentedControl::setItems (juce::StringArray i)
{
    items = std::move (i);
    selected = juce::jlimit (0, juce::jmax (0, items.size() - 1), selected);
    repaint();
}

int SegmentedControl::getIdealWidth() const
{
    float w = 8.0f;
    for (int i = 0; i < items.size(); ++i)
        w += textWidth (Theme::get().body (true), items[i]) + 28.0f + ((size_t) i < segmentIcons.size() ? 20.0f : 0.0f);
    return (int) w;
}

void SegmentedControl::setSelectedIndex (int i, juce::NotificationType n)
{
    i = juce::jlimit (0, juce::jmax (0, items.size() - 1), i);
    if (i == selected)
        return;
    selected = i;
    repaint();
    if (auto* h = getAccessibilityHandler())
        h->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    if (n != juce::dontSendNotification && onChange)
        onChange (selected);
}

int SegmentedControl::getRowsForWidth (int width) const
{
    if (! segmentIcons.empty() || items.size() <= 1)
        return 1;
    const float avail = (float) width - 6.0f;
    for (int rows = 1; rows < items.size(); ++rows)
    {
        const int cols = (items.size() + rows - 1) / rows;
        bool fits = true;
        for (int r = 0; r < rows && fits; ++r)
        {
            float w = 0.0f;
            for (int k = r * cols; k < juce::jmin (items.size(), (r + 1) * cols); ++k)
                w += textWidth (Theme::get().body (true), items[k]) + 24.0f;
            fits = w <= avail;
        }
        if (fits)
            return rows;
    }
    return items.size();
}

bool SegmentedControl::isIconsOnly() const
{
    return ! segmentIcons.empty() && getWidth() < getIdealWidth() - 2;
}

juce::String SegmentedControl::getTooltip()
{
    // Labels are hidden in icons-only mode, so name the hovered segment.
    if (juce::isPositiveAndBelow (hovered, itemTips.size()) && itemTips[hovered].isNotEmpty())
        return itemTips[hovered];
    if (isIconsOnly() && juce::isPositiveAndBelow (hovered, items.size()))
        return items[hovered];
    return juce::SettableTooltipClient::getTooltip();
}

juce::Rectangle<float> SegmentedControl::segmentBounds (int i) const
{
    auto r = getLocalBounds().toFloat().reduced (3.0f);
    if (isIconsOnly())   // equal widths when only icons are drawn
    {
        const float w = r.getWidth() / (float) juce::jmax (1, items.size());
        return { r.getX() + w * (float) i, r.getY(), w, r.getHeight() };
    }
    // Rows (when the labels don't fit on one), then widths proportional to
    // text within each row so long labels fit.
    const int rows = getRowsForWidth (getWidth());
    const int cols = (items.size() + rows - 1) / rows;
    const int row = i / cols;
    const float rowH = r.getHeight() / (float) rows;
    const int first = row * cols, last = juce::jmin (items.size(), first + cols);
    float total = 0.0f;
    std::vector<float> widths;
    for (int k = first; k < last; ++k)
    {
        widths.push_back (textWidth (Theme::get().body (true), items[k]) + 24.0f + ((size_t) k < segmentIcons.size() ? 20.0f : 0.0f));
        total += widths.back();
    }
    float x = r.getX();
    for (int k = first; k < i; ++k)
        x += r.getWidth() * widths[(size_t) (k - first)] / total;
    return { x, r.getY() + rowH * (float) row, r.getWidth() * widths[(size_t) (i - first)] / total, rowH };
}

int SegmentedControl::indexAt (juce::Point<int> p) const
{
    for (int i = 0; i < items.size(); ++i)
        if (segmentBounds (i).contains (p.toFloat()))
            return i;
    return -1;
}

void SegmentedControl::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (r, t.m().radiusControl + 2.0f);
    g.setColour (col (Role::divider));
    g.drawRoundedRectangle (r, t.m().radiusControl + 2.0f, t.m().divider);

    for (int i = 0; i < items.size(); ++i)
    {
        auto s = segmentBounds (i);
        const bool sel = i == selected;
        if (sel)
        {
            g.setColour (col (Role::raised));
            g.fillRoundedRectangle (s, t.m().radiusControl);
            g.setColour (col (Role::accent));
            g.fillRoundedRectangle (s.removeFromBottom (2.0f).reduced (s.getWidth() * 0.25f, 0.0f), 1.0f);
            s = segmentBounds (i);
        }
        else if (i == hovered)
        {
            g.setColour (col (Role::hover).withAlpha (0.6f));
            g.fillRoundedRectangle (s, t.m().radiusControl);
        }
        const auto fg = ! isEnabled() ? col (Role::textDisabled) : sel ? col (Role::text) : col (Role::textSecondary);
        auto content = s.reduced (8.0f, 0.0f);
        const bool hasIcon = (size_t) i < segmentIcons.size() && segmentIcons[(size_t) i] != Icon::none;
        if (hasIcon && isIconsOnly())
        {
            drawIcon (g, segmentIcons[(size_t) i], s.withSizeKeepingCentre (17.0f, 17.0f), sel ? col (Role::accent) : fg);
            continue;
        }
        const float tw = textWidth (t.body (true), items[i]);
        content = content.withSizeKeepingCentre (juce::jmin (content.getWidth(), tw + (hasIcon ? 22.0f : 0.0f)), content.getHeight());
        if (hasIcon)
        {
            drawIcon (g, segmentIcons[(size_t) i], content.removeFromLeft (16.0f).withSizeKeepingCentre (16.0f, 16.0f),
                      sel ? col (Role::accent) : fg);
            content.removeFromLeft (6.0f);
        }
        g.setColour (fg);
        g.setFont (t.body (true));
        g.drawFittedText (items[i], content.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);
    }

    if (hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (r, t.m().radiusControl + 2.0f, 1.5f);
    }
}

void SegmentedControl::mouseMove (const juce::MouseEvent& e)
{
    const int h = indexAt (e.getPosition());
    if (h != hovered)
    {
        hovered = h;
        repaint();
    }
}

void SegmentedControl::mouseExit (const juce::MouseEvent&)
{
    hovered = -1;
    repaint();
}

void SegmentedControl::mouseDown (const juce::MouseEvent& e)
{
    if (const int i = indexAt (e.getPosition()); i >= 0 && isEnabled())
        setSelectedIndex (i);
}

bool SegmentedControl::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::leftKey || k == juce::KeyPress::upKey) { setSelectedIndex (selected - 1); return true; }
    if (k == juce::KeyPress::rightKey || k == juce::KeyPress::downKey) { setSelectedIndex (selected + 1); return true; }
    return false;
}

//==============================================================================
Card::Card (juce::String t) : title (std::move (t)) {}

juce::Rectangle<int> Card::getTitleBounds() const
{
    return title.isEmpty() ? juce::Rectangle<int>() : getLocalBounds().reduced (metrics().space4, 0).withHeight (44).translated (0, 2);
}

juce::Rectangle<int> Card::getContentBounds() const
{
    auto r = getLocalBounds().reduced (metrics().space4);
    if (title.isNotEmpty())
        r.removeFromTop (34);
    return r;
}

void Card::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (r, t.m().radiusCard);
    g.setColour (highlighted ? col (Role::accent) : col (Role::divider));
    g.drawRoundedRectangle (r, t.m().radiusCard, highlighted ? 1.5f : t.m().divider);

    if (title.isNotEmpty())
    {
        auto tr = getTitleBounds();
        g.setColour (col (Role::text));
        g.setFont (t.title());
        g.drawText (title, tr, juce::Justification::centredLeft);
        if (subtitle.isNotEmpty())
        {
            g.setColour (col (Role::textSecondary));
            g.setFont (t.small());
            const float tw = textWidth (t.title(), title);
            g.drawText (subtitle, tr.withTrimmedLeft ((int) tw + 10), juce::Justification::centredLeft);
        }
    }
}

//==============================================================================
Swatch::Swatch (juce::Colour c, juce::String name) : juce::Button (name), colour (c)
{
    setTooltip (name);
    setClickingTogglesState (false);
}

void Swatch::paintButton (juce::Graphics& g, bool highlighted, bool)
{
    auto r = getLocalBounds().toFloat().reduced (3.0f);
    const float d = juce::jmin (r.getWidth(), r.getHeight());
    auto circle = r.withSizeKeepingCentre (d, d);
    if (getToggleState())
    {
        g.setColour (col (Role::text));
        g.drawEllipse (circle.expanded (2.0f), 2.0f);
    }
    else if (highlighted)
    {
        g.setColour (col (Role::textSecondary));
        g.drawEllipse (circle.expanded (2.0f), 1.0f);
    }
    if (plus)
    {
        juce::ColourGradient grad (col (Role::brandA), circle.getTopLeft(), col (Role::brandC), circle.getBottomRight(), false);
        grad.addColour (0.5, col (Role::brandB));
        g.setGradientFill (grad);
        g.fillEllipse (circle);
        drawIcon (g, Icon::plus, circle.reduced (d * 0.22f), col (Role::onColour));
        return;
    }
    g.setColour (colour);
    g.fillEllipse (circle);
    if (getToggleState())
        drawIcon (g, Icon::check, circle.reduced (d * 0.25f), juce::Colour (theme::readableOn (colour.getARGB())));
}

//==============================================================================
TextLabel::TextLabel (juce::String t, Style s) : text (std::move (t)), style (s)
{
    setInterceptsMouseClicks (false, false);
}

void TextLabel::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    juce::Font f = t.body();
    Role role = Role::text;
    juce::String s = text;
    switch (style)
    {
        case Style::body: break;
        case Style::secondary: role = Role::textSecondary; break;
        case Style::small: f = t.small(); role = Role::textSecondary; break;
        case Style::title: f = t.title(); break;
        case Style::display: f = t.display(); break;
        case Style::caps: f = t.mono (t.m().fontSmall, true); role = Role::textSecondary; s = text.toUpperCase(); break;   // studio look: mono caps
    }
    g.setFont (f);
    g.setColour (colourRole >= 0 ? col ((Role) colourRole) : col (role));
    g.drawFittedText (s, getLocalBounds(), just, juce::jmax (1, getHeight() / (int) (f.getHeight() + 2.0f)), 0.9f);
}

//==============================================================================
// Accessibility (Phase 8): the custom-drawn controls expose a role and value.

namespace {
class SegmentValue final : public juce::AccessibilityTextValueInterface
{
public:
    explicit SegmentValue (SegmentedControl& c) : control (c) {}
    bool isReadOnly() const override { return false; }
    juce::String getCurrentValueAsString() const override { return control.getItems()[control.getSelectedIndex()]; }
    void setValueAsString (const juce::String& v) override
    {
        const int i = control.getItems().indexOf (v, true);
        if (i >= 0)
            control.setSelectedIndex (i);
    }

private:
    SegmentedControl& control;
};

class LabelValue final : public juce::AccessibilityTextValueInterface
{
public:
    explicit LabelValue (TextLabel& l) : label (l) {}
    bool isReadOnly() const override { return true; }
    juce::String getCurrentValueAsString() const override { return label.getText(); }
    void setValueAsString (const juce::String&) override {}

private:
    TextLabel& label;
};
} // namespace

std::unique_ptr<juce::AccessibilityHandler> SegmentedControl::createAccessibilityHandler()
{
    auto next = [this]
    {
        if (items.size() > 0)
            setSelectedIndex ((selected + 1) % items.size());
    };
    return std::make_unique<juce::AccessibilityHandler> (
        *this, juce::AccessibilityRole::comboBox,
        juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, next),
        juce::AccessibilityHandler::Interfaces { std::make_unique<SegmentValue> (*this) });
}

std::unique_ptr<juce::AccessibilityHandler> TextLabel::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (
        *this, juce::AccessibilityRole::staticText, juce::AccessibilityActions(),
        juce::AccessibilityHandler::Interfaces { std::make_unique<LabelValue> (*this) });
}

} // namespace vc::ui
