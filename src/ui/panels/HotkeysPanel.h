#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <memory>
#include <vector>

namespace vc::ui {

/**
    A field that shows a key combination and records a new one: click it (or
    press Enter / Space on it), then press the keys. Esc cancels, Backspace
    clears.

    On Windows it reads the key state itself (the same GetAsyncKeyState the
    hotkeys use), so mouse buttons 4 / 5, a single modifier such as Left Shift
    and keys JUCE has no name for can be recorded too. Elsewhere it falls back
    to JUCE key presses (letters, digits, F-keys, navigation keys).
*/
class KeyCaptureField final : public juce::Component,
                              public juce::SettableTooltipClient,
                              private juce::Timer
{
public:
    KeyCaptureField();
    ~KeyCaptureField() override;

    /** Reads one key (Windows virtual-key code); empty = use JUCE key presses. */
    std::function<bool (int vkCode)> isKeyDown;
    /** A new combination was recorded (empty chord = cleared). */
    std::function<void (const hotkeys::KeyChord&)> onCapture;
    /** Listening started / stopped (the owner pauses the hotkeys meanwhile). */
    std::function<void (bool listening)> onListeningChanged;

    void setChord (const hotkeys::KeyChord& c) { chord = c; repaint(); }
    const hotkeys::KeyChord& getChord() const noexcept { return chord; }
    void setProblem (bool p) { if (p != problem) { problem = p; repaint(); } }
    void startListening();
    void stopListening();
    bool isListening() const noexcept { return listening; }

    /** JUCE key press -> Windows virtual-key chord (non-Windows fallback, tests). */
    static hotkeys::KeyChord fromKeyPress (const juce::KeyPress& k);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusLost (FocusChangeType) override;

private:
    void timerCallback() override;
    void finish (const hotkeys::KeyChord& c);

    hotkeys::KeyChord chord;
    bool listening = false, problem = false;
    // Polling state: wait for every key to be up, then record.
    bool armed = false;
    int modsSeen = 0, singleModifier = 0, modifierKeysSeen = 0;
    double startedAt = 0.0;
    juce::String hint;
};

/**
    Settings > Hotkeys: global hotkeys that work while another app (a game,
    Discord) has the focus. One row per binding: action (+ voice or sound),
    keys, "Games still see the key", remove, and a live status line that
    explains conflicts. Message thread only; every edit applies and saves at
    once.
*/
class HotkeysPanel final : public juce::Component,
                           private juce::Timer
{
public:
    explicit HotkeysPanel (AudioEngine& engine);
    ~HotkeysPanel() override;

    void resized() override;
    /** Screenshots: shows the capture field of `row` listening. */
    void showListening (int row);

    /** Short text for a binding's status (also used in tests / tooltips). */
    static juce::String describe (const GlobalHotkeys::Status& s, const hotkeys::Binding& b);

private:
    class Row;
    void timerCallback() override;
    void apply (bool rebuildRows);
    void rebuildRows();
    void refreshStatus();
    std::vector<DropdownItem> targetItems (const std::string& action) const;

    AudioEngine& engine;
    hotkeys::Settings settings;
    ToggleChip enable { "Global hotkeys on", Icon::keyboard };
    PushButton addButton { "Add hotkey", PushButton::Kind::neutral, Icon::plus },
        suggestButton { "Add suggested keys", PushButton::Kind::ghost, Icon::wand };
    TextLabel summary { {}, TextLabel::Style::body }, micState { {}, TextLabel::Style::small },
        notes { {}, TextLabel::Style::small }, emptyText { {}, TextLabel::Style::secondary };
    juce::Viewport viewport;
    juce::Component list;
    std::vector<std::unique_ptr<Row>> rows;
    std::uint64_t targetsKey = 0;
    int listeningRows = 0;
};

} // namespace vc::ui
