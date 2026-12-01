#include "Theme.h"

#include "graph/NodeRegistry.h"

namespace vc::ui {

Theme& Theme::get()
{
    static Theme instance;
    return instance;
}

Theme::Theme() : current (theme::makeTokens (theme::Mode::dark, "red")) {}

void Theme::set (theme::Mode mode, const juce::String& accentId, theme::Argb customAccent)
{
    custom = customAccent;
    current = theme::makeTokens (mode, accentId.toStdString(), customAccent);
    sendSynchronousChangeMessage();
}

juce::Colour Theme::c (Role r) const noexcept
{
    const auto& p = current.colours;
    switch (r)
    {
        case Role::window:          return toColour (p.window);
        case Role::panel:           return toColour (p.panel);
        case Role::raised:          return toColour (p.raised);
        case Role::hover:           return toColour (p.hover);
        case Role::divider:         return toColour (p.divider);
        case Role::text:            return toColour (p.text);
        case Role::textSecondary:   return toColour (p.textSecondary);
        case Role::textDisabled:    return toColour (p.textDisabled);
        case Role::accent:          return toColour (p.accent);
        case Role::accentText:      return toColour (p.accentText);
        case Role::success:         return toColour (p.success);
        case Role::warning:         return toColour (p.warning);
        case Role::danger:          return toColour (p.danger);
        case Role::focus:           return toColour (p.focusRing);
        case Role::meterBackground: return toColour (p.meterBackground);
        case Role::trackMic:        return toColour (p.trackMic);
        case Role::trackSoundboard: return toColour (p.trackSoundboard);
        case Role::trackOutput:     return toColour (p.trackOutput);
        case Role::scrim:           return toColour (p.scrim);
        case Role::shadow:          return toColour (p.shadow);
        case Role::brandA:          return toColour (p.brandA);
        case Role::brandB:          return toColour (p.brandB);
        case Role::brandC:          return toColour (p.brandC);
        case Role::onColour:        return toColour (p.onColour);
        case Role::onColourOutline: return toColour (p.onColourOutline);
    }
    return toColour (p.text);
}

juce::Colour Theme::nodeHue (const juce::String& category) const noexcept
{
    return toColour (current.colours.nodeHues[(std::size_t) theme::nodeHueFor (category.toStdString())]);
}

juce::Colour Theme::nodeTypeHue (const std::string& typeId) const noexcept
{
    const auto* info = builtinNodeRegistry().find (typeId);
    return toColour (current.colours.nodeHues[(std::size_t) theme::nodeHueFor (info != nullptr ? info->category : std::string())]);
}

juce::String Theme::uiTypefaceName()
{
   #if JUCE_WINDOWS
    return "Segoe UI";   // Windows system UI font (Vista+); JUCE falls back to the default sans-serif if missing
   #else
    return juce::Font::getDefaultSansSerifFontName();
   #endif
}

juce::Font Theme::font (float size, bool bold) const
{
    const auto& family = current.metrics.fontFamily;
    return juce::Font (juce::FontOptions (family.empty() ? uiTypefaceName() : juce::String (family), size,
                                          bold ? juce::Font::bold : juce::Font::plain));
}

juce::Font Theme::mono (float size, bool bold) const
{
    const auto& family = current.metrics.fontFamilyMono;
    return juce::Font (juce::FontOptions (family.empty() ? juce::Font::getDefaultMonospacedFontName() : juce::String (family),
                                          size, bold ? juce::Font::bold : juce::Font::plain));
}

juce::Colour Theme::hoverOf (juce::Colour base) const noexcept
{
    return current.mode == theme::Mode::light ? base.darker (0.06f) : base.brighter (0.12f);
}

juce::Colour Theme::pressedOf (juce::Colour base) const noexcept
{
    return current.mode == theme::Mode::light ? base.darker (0.14f) : base.darker (0.12f);
}

} // namespace vc::ui
