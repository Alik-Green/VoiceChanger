#pragma once

#include <juce_core/juce_core.h>

#include <vector>

namespace vc::ui {

/** In-app keyboard shortcuts (work while the window has focus). Global
    hotkeys that work in games are separate (Settings > Hotkeys, Windows only). */
struct ShortcutInfo
{
    juce::String keys, action;
};

inline const std::vector<ShortcutInfo>& inAppShortcuts()
{
    static const std::vector<ShortcutInfo> list {
        { "Ctrl+1 .. Ctrl+4", "Mixer, Voice, Soundboard, Graph" },
        { "1 .. 9, 0", "Play the first ten soundboard pads" },
        { "Esc", "Stop all sounds" },
        { "Ctrl+B", "Bypass effects on / off" },
        { "Ctrl+M", "Mute microphone on / off" },
        { "Ctrl+H", "Monitor (hear yourself) on / off" },
        { "Ctrl+S", "Save now (every change is saved to My Library automatically)" },
        { "Ctrl+,", "Settings" },
        { "F1", "This list" },
    };
    return list;
}

} // namespace vc::ui
