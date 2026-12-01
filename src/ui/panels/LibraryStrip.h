#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Chrome.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

namespace vc::ui {

/**
    "My Library" strip above the Voice view: which graph the channel being
    edited runs, and Save as / Rename / Duplicate / Delete.

    Every edit is saved automatically (D31, AudioEngine::autosaveEdited):
    there is no Modified state and no Save. Editing a starter saves a copy
    ("My <name>") the first time; Save as makes a copy under a new name and
    switches to it. Picking a voice runs it on the channel being edited (the
    current one is already saved). Message thread only.
*/
class LibraryStrip final : public juce::Component
{
public:
    LibraryStrip (AudioEngine& engine, DialogHost& dialogs);

    /** After a voice was applied (the panel refreshes its rows). */
    std::function<void()> onApplied;

    /** UI timer: refreshes the list and the autosave state. */
    void tick();
    /** Ctrl+S: saves now (autosave does it within a second anyway). */
    void save();
    /** Asks for a name and saves a copy that the channel then runs. */
    void saveAs();
    void apply (const std::string& id);

    void paint (juce::Graphics&) override;
    void resized() override;


private:
    void rebuildItems();
    void showMenu();
    const VoicePreset* activePreset() const;

    AudioEngine& engine;
    DialogHost& dialogs;
    TextLabel caption { "MY LIBRARY", TextLabel::Style::caps };
    Dropdown voiceBox;
    StatusChip state;
    PushButton saveAsButton { "Save as...", PushButton::Kind::neutral, Icon::star };
    PushButton menuButton { {}, PushButton::Kind::ghost, Icon::more };
    std::uint64_t seenChange = ~std::uint64_t (0);
    juce::String lastState;
};

} // namespace vc::ui
