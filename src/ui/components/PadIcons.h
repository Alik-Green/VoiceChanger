#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <string>

namespace vc::ui {

/** The soundboard's embedded icons (Lucide, ISC; PadIconData.h). */
struct PadIconInfo { std::string id; juce::String label; };
const std::vector<PadIconInfo>& padIcons();
bool isPadIcon (const std::string& id);
/** The icon a pad shows: its own, or the one picked from its name. */
std::string effectivePadIcon (const std::string& icon, const juce::String& padName);
/** Draws icon `id` (unknown: the generic sound icon) fitted into `area`. */
void drawPadIcon (juce::Graphics& g, const std::string& id, juce::Rectangle<float> area, juce::Colour colour);

/** Pad colours: 6 soft hues of the soundboard track (the v0.5 palette, kept
    for existing pads) and 12 stronger studio colours. */
constexpr int kPadColours = 18;

} // namespace vc::ui
