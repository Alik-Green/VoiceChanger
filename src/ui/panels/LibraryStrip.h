#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Chrome.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

namespace vc::ui {

/**
    "My Library" strip above the Voice view: pick a voice (starter presets and
    the user's own), see whether the live chain differs from it ("Modified"),
    Save / Save as / Rename / Duplicate / Delete / Revert.

    Starter presets are read-only: "Save" on a changed starter becomes
    "Save as new voice" (duplicate to edit). Applying a voice replaces the
    voice chain through AudioEngine::setVoiceEffects (crossfaded, state
    preserved for unchanged effects). Message thread only.
*/
class LibraryStrip final : public juce::Component
{
public:
    LibraryStrip (AudioEngine& engine, DialogHost& dialogs);

    /** After a voice was applied (the panel refreshes its rows). */
    std::function<void()> onApplied;

    /** UI timer: refreshes the list and the "Modified" state. */
    void tick();
    /** Ctrl+S: Save (user voice) or Save as (starter / unsaved). */
    void save();
    void saveAs();
    void apply (const std::string& id);

    void paint (juce::Graphics&) override;
    void resized() override;

    /** For tests / screenshots. */
    bool isModified() const noexcept { return modified; }

private:
    void rebuildItems();
    void showMenu();
    const VoicePreset* activePreset() const;

    AudioEngine& engine;
    DialogHost& dialogs;
    TextLabel caption { "MY LIBRARY", TextLabel::Style::caps };
    Dropdown voiceBox;
    StatusChip state;
    PushButton saveButton { "Save", PushButton::Kind::neutral, Icon::star };
    PushButton saveAsButton { "Save as...", PushButton::Kind::ghost, Icon::plus };
    PushButton menuButton { {}, PushButton::Kind::ghost, Icon::more };
    std::uint64_t seenChange = ~std::uint64_t (0);
    bool modified = false;
    juce::String lastState;
};

} // namespace vc::ui
