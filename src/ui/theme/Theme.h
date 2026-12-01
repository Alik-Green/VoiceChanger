#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "ThemeTokens.h"

namespace vc::ui {

/** Colour roles; see theme::Palette. */
enum class Role
{
    window, panel, raised, hover, divider,
    text, textSecondary, textDisabled,
    accent, accentText, success, warning, danger, focus,
    meterBackground,
    trackMic, trackSoundboard, trackOutput, scrim, shadow, brandA, brandB, brandC, onColour, onColourOutline
};

/**
    The live theme: design tokens as JUCE types. Message thread only.

    One app-wide instance (Theme::get()). Changing mode or accent rebuilds the
    tokens and broadcasts a change; the top-level window then calls
    sendLookAndFeelChange() so every component repaints with the new tokens.
    Components must read colours/metrics from here at paint time - never cache
    or hard-code them.
*/
class Theme final : public juce::ChangeBroadcaster
{
public:
    static Theme& get();

    void set (theme::Mode mode, const juce::String& accentId, theme::Argb customAccent);
    const theme::Tokens& tokens() const noexcept { return current; }
    const theme::Metrics& m() const noexcept { return current.metrics; }
    theme::Mode mode() const noexcept { return current.mode; }
    theme::Argb customAccent() const noexcept { return custom; }

    juce::Colour c (Role r) const noexcept;
    static juce::Colour toColour (theme::Argb a) noexcept { return juce::Colour (a); }

    juce::Font font (float size, bool bold = false) const;
    /** "Segoe UI" on Windows, the platform default sans-serif elsewhere. */
    static juce::String uiTypefaceName();
    juce::Font small (bool bold = false) const { return font (current.metrics.fontSmall, bold); }
    juce::Font body (bool bold = false) const { return font (current.metrics.fontBody, bold); }
    juce::Font title (bool bold = true) const { return font (current.metrics.fontTitle, bold); }
    juce::Font display (bool bold = true) const { return font (current.metrics.fontDisplay, bold); }
    juce::Font tiny (bool bold = false) const { return font (current.metrics.fontTiny, bold); }
    /** Monospaced font (reports, logs). */
    juce::Font mono (float size, bool bold = false) const;
    juce::Font mono() const { return mono (current.metrics.fontSmall); }

    /** Hue of a node category (NodeRegistry category name: "EQ", "Space", ...). */
    juce::Colour nodeHue (const juce::String& category) const noexcept;
    /** Hue of a node type (looks its category up in the built-in registry). */
    juce::Colour nodeTypeHue (const std::string& typeId) const noexcept;

    /** Hover / pressed variants of a fill colour (lighter on dark, darker on light). */
    juce::Colour hoverOf (juce::Colour base) const noexcept;
    juce::Colour pressedOf (juce::Colour base) const noexcept;

private:
    Theme();
    theme::Tokens current;
    theme::Argb custom = theme::defaultCustomAccent;
};

/** Shorthand used in paint() code. */
inline juce::Colour col (Role r) { return Theme::get().c (r); }
inline const theme::Metrics& metrics() { return Theme::get().m(); }

} // namespace vc::ui
