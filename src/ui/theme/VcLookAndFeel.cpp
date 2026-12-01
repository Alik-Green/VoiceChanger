#include "VcLookAndFeel.h"

#include "Theme.h"
#include "ui/components/Icons.h"

namespace vc::ui {

VcLookAndFeel::VcLookAndFeel()
{
#if JUCE_WINDOWS
    setDefaultSansSerifTypefaceName ("Segoe UI");
#endif
    applyTheme();
    Theme::get().addChangeListener (this);
}

VcLookAndFeel::~VcLookAndFeel()
{
    Theme::get().removeChangeListener (this);
}

void VcLookAndFeel::applyTheme()
{
    const auto window = col (Role::window), panel = col (Role::panel), raised = col (Role::raised);
    const auto text = col (Role::text), dim = col (Role::textSecondary), accent = col (Role::accent);
    const auto divider = col (Role::divider), hover = col (Role::hover);

    using namespace juce;
    const std::pair<int, Colour> ids[] = {
        { ResizableWindow::backgroundColourId, window },
        { DocumentWindow::textColourId, text },
        { TextButton::buttonColourId, raised },
        { TextButton::buttonOnColourId, accent },
        { TextButton::textColourOffId, text },
        { TextButton::textColourOnId, col (Role::accentText) },
        { ToggleButton::textColourId, text },
        { ToggleButton::tickColourId, accent },
        { ToggleButton::tickDisabledColourId, divider },
        { Label::textColourId, text },
        { Label::backgroundColourId, Colours::transparentBlack },
        { Label::outlineColourId, Colours::transparentBlack },
        { Slider::backgroundColourId, raised },
        { Slider::trackColourId, accent },
        { Slider::thumbColourId, text },
        { Slider::rotarySliderFillColourId, accent },
        { Slider::rotarySliderOutlineColourId, raised },
        { Slider::textBoxTextColourId, text },
        { Slider::textBoxBackgroundColourId, Colours::transparentBlack },
        { Slider::textBoxOutlineColourId, Colours::transparentBlack },
        { Slider::textBoxHighlightColourId, accent.withAlpha (0.4f) },
        { ComboBox::backgroundColourId, raised },
        { ComboBox::textColourId, text },
        { ComboBox::outlineColourId, divider },
        { ComboBox::arrowColourId, dim },
        { ComboBox::focusedOutlineColourId, accent },
        { PopupMenu::backgroundColourId, raised },
        { PopupMenu::textColourId, text },
        { PopupMenu::highlightedBackgroundColourId, hover },
        { PopupMenu::highlightedTextColourId, text },
        { PopupMenu::headerTextColourId, dim },
        { TextEditor::backgroundColourId, panel },
        { TextEditor::textColourId, text },
        { TextEditor::highlightColourId, accent.withAlpha (0.35f) },
        { TextEditor::highlightedTextColourId, text },
        { TextEditor::outlineColourId, divider },
        { TextEditor::focusedOutlineColourId, accent },
        { CaretComponent::caretColourId, accent },
        { ScrollBar::thumbColourId, hover },
        { ScrollBar::trackColourId, Colours::transparentBlack },
        { TooltipWindow::backgroundColourId, raised },
        { TooltipWindow::textColourId, text },
        { TooltipWindow::outlineColourId, divider },
        { ListBox::backgroundColourId, Colours::transparentBlack },
        { ListBox::textColourId, text },
        { ListBox::outlineColourId, Colours::transparentBlack },
        { AlertWindow::backgroundColourId, panel },
        { AlertWindow::textColourId, text },
        { AlertWindow::outlineColourId, divider },
        { ProgressBar::backgroundColourId, raised },
        { ProgressBar::foregroundColourId, accent },
        { GroupComponent::outlineColourId, divider },
        { GroupComponent::textColourId, dim },
        { HyperlinkButton::textColourId, accent },
    };
    for (const auto& [id, c] : ids)
        setColour (id, c);

    getCurrentColourScheme().setUIColour (ColourScheme::windowBackground, window);
    getCurrentColourScheme().setUIColour (ColourScheme::widgetBackground, raised);
    getCurrentColourScheme().setUIColour (ColourScheme::menuBackground, raised);
    getCurrentColourScheme().setUIColour (ColourScheme::outline, divider);
    getCurrentColourScheme().setUIColour (ColourScheme::defaultText, text);
    getCurrentColourScheme().setUIColour (ColourScheme::defaultFill, accent);
    getCurrentColourScheme().setUIColour (ColourScheme::highlightedText, text);
    getCurrentColourScheme().setUIColour (ColourScheme::highlightedFill, hover);
    getCurrentColourScheme().setUIColour (ColourScheme::menuText, text);
}

//==============================================================================
void VcLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& backgroundColour,
                                          bool highlighted, bool down)
{
    const auto& t = Theme::get();
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const bool on = b.getToggleState();
    auto fill = on ? b.findColour (juce::TextButton::buttonOnColourId) : backgroundColour;
    if (! b.isEnabled())
        fill = fill.withMultipliedAlpha (0.5f);
    else if (down)
        fill = t.pressedOf (fill);
    else if (highlighted)
        fill = t.hoverOf (fill);

    const float radius = juce::jmin (t.m().radiusControl, r.getHeight() * 0.5f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, radius);

    if (! on && t.mode() != theme::Mode::dark)
    {
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, radius, t.m().divider);
    }
    if (b.hasKeyboardFocus (false) && b.isShowing())
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.5f);
    }
}

juce::Font VcLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return Theme::get().font (juce::jmin (Theme::get().m().fontBody, (float) buttonHeight * 0.55f), false);
}

void VcLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    auto c = b.findColour (b.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId);
    if (! b.isEnabled())
        c = col (Role::textDisabled);
    g.setColour (c);
    g.setFont (getTextButtonFont (b, b.getHeight()));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (8, 2), juce::Justification::centred, 1, 1.0f);
}

void VcLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool down)
{
    // Rendered as a switch: pill track + knob, label to the right.
    auto r = b.getLocalBounds().toFloat();
    const float h = juce::jmin (18.0f, r.getHeight() - 4.0f);
    const float w = h * 1.8f;
    auto track = juce::Rectangle<float> (r.getX() + 2.0f, r.getCentreY() - h * 0.5f, w, h);
    drawTickBox (g, b, track.getX(), track.getY(), track.getWidth(), track.getHeight(), b.getToggleState(),
                 b.isEnabled(), highlighted, down);

    g.setColour (b.isEnabled() ? col (Role::text) : col (Role::textDisabled));
    g.setFont (Theme::get().body());
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().withTrimmedLeft ((int) (w + 12.0f)),
                      juce::Justification::centredLeft, 2, 1.0f);
}

void VcLookAndFeel::drawTickBox (juce::Graphics& g, juce::Component& c, float x, float y, float w, float h,
                                 bool ticked, bool isEnabled, bool highlighted, bool)
{
    const auto& t = Theme::get();
    juce::Rectangle<float> track (x, y, w, h);
    if (w < h * 1.4f)
    {
        // Square checkbox (e.g. inside a list).
        auto box = track.withSizeKeepingCentre (h, h);
        g.setColour (ticked ? col (Role::accent) : col (Role::raised));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (col (Role::divider));
        if (! ticked)
            g.drawRoundedRectangle (box.reduced (0.5f), 4.0f, 1.0f);
        if (ticked)
            drawIcon (g, Icon::check, box.reduced (2.0f), col (Role::accentText), 1.2f);
        return;
    }

    auto fill = ticked ? col (Role::accent) : col (Role::hover);
    if (highlighted)
        fill = t.hoverOf (fill);
    if (! isEnabled)
        fill = fill.withMultipliedAlpha (0.45f);
    g.setColour (fill);
    g.fillRoundedRectangle (track, h * 0.5f);

    const float d = h - 4.0f;
    const float kx = ticked ? track.getRight() - d - 2.0f : track.getX() + 2.0f;
    g.setColour (ticked ? col (Role::accentText) : col (Role::text).withMultipliedAlpha (isEnabled ? 0.9f : 0.4f));
    g.fillEllipse (kx, track.getY() + 2.0f, d, d);

    if (c.hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (track.expanded (2.0f), h * 0.5f + 2.0f, 1.5f);
    }
}

//==============================================================================
int VcLookAndFeel::getSliderThumbRadius (juce::Slider& s)
{
    return s.isVertical() ? 10 : s.isHorizontal() ? 7 : 0;   // vertical: half the fader cap
}

juce::Label* VcLookAndFeel::createSliderTextBox (juce::Slider& s)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (s);
    l->setFont (Theme::get().small());
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    return l;
}

void VcLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                      float, float, juce::Slider::SliderStyle style, juce::Slider& s)
{
    if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, 0, 0, style, s);
        return;
    }

    const bool horizontal = style == juce::Slider::LinearHorizontal;
    const auto accent = s.isEnabled() ? s.findColour (juce::Slider::trackColourId) : col (Role::textDisabled);
    if (! horizontal)
    {
        // Hardware fader: a dark slot with dB ticks and a light cap with a red
        // (accent) line, like a mixing desk.
        juce::Rectangle<float> area ((float) x, (float) y, (float) width, (float) height);
        const float capH = juce::jlimit (12.0f, 20.0f, area.getWidth() * 0.55f);
        const float capW = juce::jmin (area.getWidth() - 2.0f, 30.0f);
        auto slot = area.withSizeKeepingCentre (4.0f, area.getHeight());
        g.setColour (col (Role::meterBackground));
        g.fillRoundedRectangle (slot, 2.0f);
        g.setColour (col (Role::divider));
        for (double v : { 12.0, 0.0, -12.0, -24.0, -36.0, -48.0 })
            if (v >= s.getMinimum() && v <= s.getMaximum())
            {
                const float ty = (float) s.getPositionOfValue (v);
                const float w = v == 0.0 ? capW * 0.5f : capW * 0.32f;
                g.fillRect (slot.getCentreX() - w, ty - 0.5f, w * 2.0f, 1.0f);
            }
        auto cap = juce::Rectangle<float> (capW, capH).withCentre ({ slot.getCentreX(), sliderPos });
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillRoundedRectangle (cap.translated (0.0f, 1.5f), 3.0f);
        const bool active = s.isMouseOverOrDragging() && s.isEnabled();
        const auto light = Theme::get().mode() == theme::Mode::light ? juce::Colour (0xFFFFFFFF) : juce::Colour (0xFFDADADF);
        const auto face = s.isEnabled() ? (active ? light.brighter (0.2f) : light) : col (Role::textDisabled);
        g.setGradientFill (juce::ColourGradient (face, cap.getTopLeft(), face.darker (0.18f), cap.getBottomLeft(), false));
        g.fillRoundedRectangle (cap, 3.0f);
        g.setColour (juce::Colours::black.withAlpha (0.25f));
        g.drawRoundedRectangle (cap.reduced (0.5f), 3.0f, 1.0f);
        g.setColour (s.isEnabled() ? col (Role::accent) : col (Role::panel));
        g.fillRect (cap.withSizeKeepingCentre (cap.getWidth() * 0.62f, 2.0f));
        if (s.hasKeyboardFocus (false))
        {
            g.setColour (col (Role::focus));
            g.drawRoundedRectangle (cap.expanded (2.5f), 4.0f, 1.5f);
        }
        return;
    }
    const float thickness = 4.0f;
    juce::Rectangle<float> area ((float) x, (float) y, (float) width, (float) height);

    juce::Rectangle<float> track = horizontal
        ? area.withSizeKeepingCentre (area.getWidth(), thickness)
        : area.withSizeKeepingCentre (thickness, area.getHeight());

    g.setColour (col (Role::hover));
    g.fillRoundedRectangle (track, thickness * 0.5f);

    // Fill from the "origin": 0 dB for bipolar ranges, else the minimum.
    const double origin = s.getMinimum() < 0.0 && s.getMaximum() > 0.0 ? 0.0 : s.getMinimum();
    const float originPos = horizontal
        ? (float) s.getPositionOfValue (origin)
        : (float) s.getPositionOfValue (origin);

    juce::Rectangle<float> filled = horizontal
        ? juce::Rectangle<float>::leftTopRightBottom (juce::jmin (originPos, sliderPos), track.getY(),
                                                      juce::jmax (originPos, sliderPos), track.getBottom())
        : juce::Rectangle<float>::leftTopRightBottom (track.getX(), juce::jmin (originPos, sliderPos),
                                                      track.getRight(), juce::jmax (originPos, sliderPos));
    g.setColour (accent);
    g.fillRoundedRectangle (filled, thickness * 0.5f);

    const float r = (float) getSliderThumbRadius (s);
    const auto centre = horizontal ? juce::Point<float> (sliderPos, track.getCentreY())
                                   : juce::Point<float> (track.getCentreX(), sliderPos);
    const bool active = s.isMouseOverOrDragging() && s.isEnabled();
    g.setColour (juce::Colours::black.withAlpha (0.25f));
    g.fillEllipse (juce::Rectangle<float> (r * 2.0f + 2.0f, r * 2.0f + 2.0f).withCentre (centre.translated (0.0f, 1.0f)));
    g.setColour (active ? Theme::get().hoverOf (accent) : accent);
    g.fillEllipse (juce::Rectangle<float> (r * 2.0f, r * 2.0f).withCentre (centre));
    g.setColour (col (Role::accentText));
    g.fillEllipse (juce::Rectangle<float> (r * 0.7f, r * 0.7f).withCentre (centre));

    if (s.hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawEllipse (juce::Rectangle<float> (r * 2.0f + 5.0f, r * 2.0f + 5.0f).withCentre (centre), 1.5f);
    }
}

void VcLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                                      float startAngle, float endAngle, juce::Slider& s)
{
    auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (3.0f);
    const float size = juce::jmin (bounds.getWidth(), bounds.getHeight());
    auto box = bounds.withSizeKeepingCentre (size, size);
    const auto centre = box.getCentre();
    const float radius = size * 0.5f;
    const float lineW = juce::jmax (2.5f, size * 0.09f);
    const float arcR = radius - lineW * 0.5f;
    const auto accent = s.isEnabled() ? s.findColour (juce::Slider::rotarySliderFillColourId) : col (Role::textDisabled);

    juce::Path bg;
    bg.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, startAngle, endAngle, true);
    g.setColour (col (Role::hover));
    g.strokePath (bg, juce::PathStrokeType (lineW, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const double origin = s.getMinimum() < 0.0 && s.getMaximum() > 0.0 ? 0.0 : s.getMinimum();
    const float originProp = (float) s.valueToProportionOfLength (origin);
    const float a0 = startAngle + originProp * (endAngle - startAngle);
    const float a1 = startAngle + pos * (endAngle - startAngle);
    if (std::abs (a1 - a0) > 0.001f)
    {
        juce::Path v;
        v.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, juce::jmin (a0, a1), juce::jmax (a0, a1), true);
        g.setColour (accent);
        g.strokePath (v, juce::PathStrokeType (lineW, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Knob body + pointer.
    const float bodyR = arcR - lineW * 1.1f;
    g.setColour (s.isMouseOverOrDragging() ? col (Role::hover) : col (Role::raised));
    g.fillEllipse (juce::Rectangle<float> (bodyR * 2.0f, bodyR * 2.0f).withCentre (centre));
    const juce::Point<float> tip (centre.x + std::sin (a1) * bodyR * 0.8f, centre.y - std::cos (a1) * bodyR * 0.8f);
    const juce::Point<float> base (centre.x + std::sin (a1) * bodyR * 0.25f, centre.y - std::cos (a1) * bodyR * 0.25f);
    g.setColour (s.isEnabled() ? col (Role::text) : col (Role::textDisabled));
    g.drawLine ({ base, tip }, juce::jmax (1.8f, size * 0.05f));

    if (s.hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawEllipse (box.expanded (1.0f), 1.5f);
    }
}

//==============================================================================
void VcLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool down, int, int, int, int,
                                  juce::ComboBox& box)
{
    const auto& t = Theme::get();
    auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
    auto fill = col (Role::raised);
    if (box.isMouseOver (true))
        fill = t.hoverOf (fill);
    if (down)
        fill = t.pressedOf (fill);
    g.setColour (fill);
    g.fillRoundedRectangle (r, t.m().radiusControl);
    g.setColour (box.hasKeyboardFocus (true) ? col (Role::focus) : col (Role::divider));
    g.drawRoundedRectangle (r, t.m().radiusControl, box.hasKeyboardFocus (true) ? 1.5f : t.m().divider);
    drawIcon (g, Icon::chevronDown, r.removeFromRight ((float) height).reduced ((float) height * 0.28f),
              box.isEnabled() ? col (Role::textSecondary) : col (Role::textDisabled));
}

juce::Font VcLookAndFeel::getComboBoxFont (juce::ComboBox&)
{
    return Theme::get().body();
}

void VcLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (8, 1, box.getWidth() - box.getHeight() - 8, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

void VcLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    const auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);
    g.fillAll (col (Role::raised));
    g.setColour (col (Role::divider));
    g.drawRect (r, 1.0f);
}

int VcLookAndFeel::getPopupMenuBorderSize() { return 4; }

juce::Font VcLookAndFeel::getPopupMenuFont() { return Theme::get().body(); }

void VcLookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int, int& w, int& h)
{
    if (isSeparator)
    {
        w = 50;
        h = 9;
        return;
    }
    juce::GlyphArrangement ga;
    ga.addLineOfText (getPopupMenuFont(), text, 0.0f, 0.0f);
    w = (int) ga.getBoundingBox (0, -1, true).getWidth() + 56;
    h = 28;
}

void VcLookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                                       bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                       const juce::String& text, const juce::String& shortcut,
                                       const juce::Drawable* icon, const juce::Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour (col (Role::divider));
        g.fillRect (area.reduced (8, 0).withSizeKeepingCentre (area.getWidth() - 16, 1));
        return;
    }

    auto r = area.reduced (4, 1);
    if (isHighlighted && isActive)
    {
        g.setColour (col (Role::hover));
        g.fillRoundedRectangle (r.toFloat(), Theme::get().m().radiusControl - 2.0f);
    }

    const auto c = ! isActive ? col (Role::textDisabled) : textColour != nullptr ? *textColour : col (Role::text);
    auto left = r.removeFromLeft (26);
    if (isTicked)
        drawIcon (g, Icon::check, left.toFloat().reduced (6.0f), col (Role::accent));
    else if (icon != nullptr)
        icon->drawWithin (g, left.toFloat().reduced (5.0f), juce::RectanglePlacement::centred, 1.0f);

    if (hasSubMenu)
        drawIcon (g, Icon::chevronRight, r.removeFromRight (20).toFloat().reduced (4.0f), col (Role::textSecondary));

    g.setFont (getPopupMenuFont());
    if (shortcut.isNotEmpty())
    {
        g.setColour (col (Role::textSecondary));
        g.drawText (shortcut, r.removeFromRight (90).reduced (6, 0), juce::Justification::centredRight);
    }
    g.setColour (c);
    g.drawFittedText (text, r.reduced (2, 0), juce::Justification::centredLeft, 1, 1.0f);
}

void VcLookAndFeel::drawPopupMenuSectionHeader (juce::Graphics& g, const juce::Rectangle<int>& area,
                                                const juce::String& name)
{
    g.setColour (col (Role::textSecondary));
    g.setFont (Theme::get().small (true));
    g.drawText (name.toUpperCase(), area.reduced (12, 0), juce::Justification::bottomLeft);
}

//==============================================================================
void VcLookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                                   bool vertical, int thumbStart, int thumbSize, bool isMouseOver, bool isMouseDown)
{
    juce::Rectangle<float> thumb = vertical
        ? juce::Rectangle<float> ((float) x, (float) thumbStart, (float) width, (float) thumbSize)
        : juce::Rectangle<float> ((float) thumbStart, (float) y, (float) thumbSize, (float) height);
    thumb = thumb.reduced (vertical ? 2.5f : 1.0f, vertical ? 1.0f : 2.5f);
    auto c = col (Role::hover);
    if (isMouseOver || isMouseDown)
        c = col (Role::textSecondary).withAlpha (0.6f);
    g.setColour (c);
    g.fillRoundedRectangle (thumb, juce::jmin (thumb.getWidth(), thumb.getHeight()) * 0.5f);
}

void VcLookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height, juce::TextEditor& e)
{
    g.setColour (e.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height),
                            Theme::get().m().radiusControl);
}

void VcLookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height, juce::TextEditor& e)
{
    const bool focused = e.hasKeyboardFocus (true) && ! e.isReadOnly();
    g.setColour (focused ? col (Role::focus) : col (Role::divider));
    g.drawRoundedRectangle (juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f),
                            Theme::get().m().radiusControl, focused ? 1.5f : 1.0f);
}

namespace {

// Tooltip text layout, shared by getTooltipBounds() and drawTooltip() so the
// drawn text always fits the measured box. (Measuring with balanced lines and
// then drawing into a width rounded DOWN re-wrapped the longest line onto an
// extra line, which was cut off at the bottom.)
constexpr float tooltipPadX = 10.0f, tooltipPadY = 7.0f, tooltipMaxTextWidth = 340.0f;

juce::TextLayout layoutTooltip (const juce::String& text, float maxWidth)
{
    juce::AttributedString s;
    s.append (text, Theme::get().small(), col (Role::text));
    s.setWordWrap (juce::AttributedString::byWord);
    juce::TextLayout tl;
    tl.createLayout (s, maxWidth);
    return tl;
}

} // namespace

juce::Rectangle<int> VcLookAndFeel::getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos,
                                                      juce::Rectangle<int> parentArea)
{
    const auto maxText = juce::jmin (tooltipMaxTextWidth, (float) parentArea.getWidth() - tooltipPadX * 2.0f - 8.0f);
    const auto tl = layoutTooltip (tipText, maxText);
    // Round UP, plus a pixel of slack: drawTooltip lays out in exactly this width.
    const int w = (int) std::ceil (tl.getWidth() + tooltipPadX * 2.0f) + 2;
    const int h = (int) std::ceil (tl.getHeight() + tooltipPadY * 2.0f) + 1;
    return juce::Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12) : screenPos.x + 24,
                                 screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 6) : screenPos.y + 6, w, h)
        .constrainedWithin (parentArea);
}

void VcLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);
    g.setColour (col (Role::raised));
    g.fillRoundedRectangle (r, Theme::get().m().radiusControl);
    g.setColour (col (Role::divider));
    g.drawRoundedRectangle (r.reduced (0.5f), Theme::get().m().radiusControl, 1.0f);

    // The box was sized for this text with greedy wrapping at <= the measured
    // width, so laying out at the full inner width never adds a line.
    const auto tl = layoutTooltip (text, (float) width - tooltipPadX * 2.0f);
    tl.draw (g, r.reduced (tooltipPadX, tooltipPadY));
}

void VcLookAndFeel::drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics& g, const juce::Path& path, juce::Image&)
{
    g.setColour (juce::Colours::black.withAlpha (0.3f));
    g.fillPath (path, juce::AffineTransform::translation (0.0f, 2.0f));
    g.setColour (col (Role::raised));
    g.fillPath (path);
    g.setColour (col (Role::divider));
    g.strokePath (path, juce::PathStrokeType (1.0f));
}

void VcLookAndFeel::drawCornerResizer (juce::Graphics& g, int w, int h, bool isMouseOver, bool isMouseDragging)
{
    g.setColour (isMouseOver || isMouseDragging ? col (Role::textSecondary) : col (Role::divider));
    for (int i = 0; i < 3; ++i)
    {
        const float o = 4.0f + 4.0f * (float) i;
        g.drawLine ((float) w - o, (float) h - 2.0f, (float) w - 2.0f, (float) h - o, 1.2f);
    }
}

void VcLookAndFeel::drawProgressBar (juce::Graphics& g, juce::ProgressBar&, int width, int height, double progress,
                                     const juce::String& text)
{
    auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);
    const float rad = juce::jmin (r.getHeight() * 0.5f, Theme::get().m().radiusControl);
    g.setColour (col (Role::hover));
    g.fillRoundedRectangle (r, rad);
    if (progress >= 0.0 && progress <= 1.0)
    {
        g.setColour (col (Role::accent));
        g.fillRoundedRectangle (r.withWidth (r.getWidth() * (float) progress), rad);
    }
    if (text.isNotEmpty())
    {
        g.setColour (col (Role::text));
        g.setFont (Theme::get().small());
        g.drawText (text, r, juce::Justification::centred);
    }
}

void VcLookAndFeel::drawAlertBox (juce::Graphics& g, juce::AlertWindow& w, const juce::Rectangle<int>& textArea,
                                  juce::TextLayout& tl)
{
    // The app uses its own Dialog component; this only styles any system-created AlertWindow.
    auto r = w.getLocalBounds().toFloat();
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (r, Theme::get().m().radiusCard);
    g.setColour (col (Role::divider));
    g.drawRoundedRectangle (r.reduced (0.5f), Theme::get().m().radiusCard, 1.0f);
    tl.draw (g, textArea.toFloat());
}

juce::Font VcLookAndFeel::getLabelFont (juce::Label& l)
{
    return l.getFont();
}

} // namespace vc::ui
