#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"

#include <functional>

namespace vc::ui {

/** Read-only pill showing a short status (latency tier, CPU/xruns). */
class StatusChip final : public juce::Component,
                         public juce::SettableTooltipClient
{
public:
    explicit StatusChip (Icon icon = Icon::none) : chipIcon (icon) { setInterceptsMouseClicks (true, false); }
    void set (const juce::String& text, int colourRole);
    int getIdealWidth() const;
    void paint (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    juce::String text;
    int role = -1;
    Icon chipIcon;
};

/**
    Full-width notice under the top bar (warning / error / info) with up to two
    action buttons and a dismiss button. Used for input-health problems and the
    first-launch feedback guard.
*/
class Banner final : public juce::Component
{
public:
    enum class Kind { info, warning, error };

    Banner();
    void show (Kind kind, const juce::String& text, const juce::String& action1 = {}, std::function<void()> onAction1 = {},
               const juce::String& action2 = {}, std::function<void()> onAction2 = {});
    std::function<void()> onDismiss;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    Kind kind = Kind::warning;
    TextLabel text { {}, TextLabel::Style::body };
    PushButton action1 { {}, PushButton::Kind::neutral }, action2 { {}, PushButton::Kind::ghost };
    IconButton dismiss { Icon::close, "Hide this message" };
};

/** App logo + chevron; opens the app menu. */
class AppMenuButton final : public juce::Button
{
public:
    AppMenuButton();
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
};

} // namespace vc::ui
