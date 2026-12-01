#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace vc::ui {

/** Vector icons, drawn from simple geometry on a 24x24 grid (original designs). */
enum class Icon
{
    none, mic, micOff, speaker, power, eq, wand, grid, graph, gear, plus, play, stop, loop,
    more, search, chevronDown, chevronRight, star, starFilled, close, folder, waveform, clock,
    warning, check, palette, trash, copy, edit, info, reset, keyboard, layers, bolt, headphones,
    arrowUp, arrowDown, menu, denoise, trigger, bell, subgraph, sine
};

/** Draws `icon` fitted into `area` in colour `c`. */
void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour c, float strokeScale = 1.0f);

} // namespace vc::ui
