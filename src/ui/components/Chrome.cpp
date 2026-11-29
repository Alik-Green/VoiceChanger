#include "Chrome.h"

#include "ui/theme/Theme.h"

#include <cmath>

namespace vc::ui {

namespace {
float measure (const juce::Font& f, const juce::String& s)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, s, 0.0f, 0.0f);
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 4.0f;
}

class StaticTextValue final : public juce::AccessibilityTextValueInterface
{
public:
    explicit StaticTextValue (std::function<juce::String()> g) : getter (std::move (g)) {}
    bool isReadOnly() const override { return true; }
    juce::String getCurrentValueAsString() const override { return getter(); }
    void setValueAsString (const juce::String&) override {}

private:
    std::function<juce::String()> getter;
};
} // namespace

//==============================================================================
void StatusChip::set (const juce::String& t, int colourRole)
{
    if (t == text && colourRole == role)
        return;
    text = t;
    role = colourRole;
    repaint();
}

int StatusChip::getIdealWidth() const
{
    return (int) measure (Theme::get().small (true), text) + 22 + (chipIcon != Icon::none ? 18 : 0);
}

void StatusChip::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().withSizeKeepingCentre ((float) getWidth(), juce::jmin ((float) getHeight(), 26.0f));
    const auto c = role < 0 ? col (Role::textSecondary) : col ((Role) role);
    g.setColour (c.withAlpha (0.14f));
    g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    g.setColour (c.withAlpha (0.35f));
    g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
    auto content = r.reduced (11.0f, 0.0f);
    if (chipIcon != Icon::none)
    {
        drawIcon (g, chipIcon, content.removeFromLeft (14.0f).withSizeKeepingCentre (14.0f, 14.0f), c);
        content.removeFromLeft (4.0f);
    }
    g.setColour (c);
    g.setFont (t.small (true));
    g.drawFittedText (text, content.toNearestInt(), juce::Justification::centred, 1, 1.0f);
}

std::unique_ptr<juce::AccessibilityHandler> StatusChip::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (
        *this, juce::AccessibilityRole::staticText, juce::AccessibilityActions(),
        juce::AccessibilityHandler::Interfaces { std::make_unique<StaticTextValue> ([this] { return text; }) });
}

//==============================================================================
Banner::Banner()
{
    text.setJustification (juce::Justification::centredLeft);
    addAndMakeVisible (text);
    addChildComponent (action1);
    addChildComponent (action2);
    dismiss.onClick = [this]
    {
        setVisible (false);
        if (onDismiss)
            onDismiss();
    };
    addAndMakeVisible (dismiss);
}

void Banner::show (Kind k, const juce::String& t, const juce::String& a1, std::function<void()> on1, const juce::String& a2,
                   std::function<void()> on2)
{
    kind = k;
    text.setText (t);
    action1.setButtonText (a1);
    action1.onClick = std::move (on1);
    action1.setVisible (a1.isNotEmpty());
    action2.setButtonText (a2);
    action2.onClick = std::move (on2);
    action2.setVisible (a2.isNotEmpty());
    resized();
    repaint();
}

void Banner::paint (juce::Graphics& g)
{
    const auto role = kind == Kind::error ? Role::danger : kind == Kind::warning ? Role::warning : Role::accent;
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (col (role).withAlpha (0.13f));
    g.fillRoundedRectangle (r, metrics().radiusCard);
    g.setColour (col (role).withAlpha (0.6f));
    g.drawRoundedRectangle (r, metrics().radiusCard, 1.0f);
    drawIcon (g, kind == Kind::info ? Icon::info : Icon::warning, r.removeFromLeft (44.0f).withSizeKeepingCentre (20.0f, 20.0f),
              col (role));
}

void Banner::resized()
{
    auto r = getLocalBounds().reduced (8, 6);
    r.removeFromLeft (36);
    dismiss.setBounds (r.removeFromRight (28).withSizeKeepingCentre (28, 28));
    r.removeFromRight (6);
    for (auto* b : { &action2, &action1 })
        if (b->isVisible())
        {
            const int w = b->getIdealWidth();
            b->setBounds (r.removeFromRight (w).withSizeKeepingCentre (w, 30));
            r.removeFromRight (8);
        }
    r.removeFromRight (4);
    text.setBounds (r);
}

//==============================================================================
AppMenuButton::AppMenuButton() : juce::Button ("Menu")
{
    setTooltip ("Menu: audio setup, settings, diagnostics, about (Alt)");
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setWantsKeyboardFocus (true);
}

void AppMenuButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat();
    if (highlighted || down)
    {
        g.setColour (down ? t.pressedOf (col (Role::panel)) : t.hoverOf (col (Role::panel)));
        g.fillRoundedRectangle (r, t.m().radiusControl);
    }
    auto mark = r.withWidth (r.getHeight()).reduced (4.0f);
    g.setColour (col (Role::accent));
    g.fillRoundedRectangle (mark, 7.0f);
    drawIcon (g, Icon::waveform, mark.reduced (5.0f), col (Role::accentText));
    drawIcon (g, Icon::chevronDown, r.removeFromRight (16.0f).withSizeKeepingCentre (12.0f, 12.0f), col (Role::textSecondary));
    if (hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), t.m().radiusControl, 1.5f);
    }
}

} // namespace vc::ui
