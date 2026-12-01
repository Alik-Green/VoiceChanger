#pragma once

#include "core/Hotkeys.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include "sound/SoundboardEngine.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <memory>

namespace vc::ui {

/** Colour of pad `index` (the soundboard track hue rotated by a token step). */
juce::Colour padColour (int index);

/** Draws a clip's min/max peaks into `area` (bins resampled to the width). */
void drawPeaks (juce::Graphics& g, const std::vector<std::pair<float, float>>& peaks, juce::Rectangle<float> area,
                juce::Colour colour, double fromFraction = 0.0, double toFraction = 1.0);

/**
    One soundboard pad: name, waveform (trimmed region highlighted), duration,
    playback progress, keyboard number. Click = play (per its mode); the ...
    button or right-click opens the pad menu.
*/
class PadTile final : public juce::Component,
                      public juce::SettableTooltipClient
{
public:
    explicit PadTile (int number);
    void setInfo (const SoundboardEngine::PadInfo& info);
    const std::string& getPadId() const noexcept { return info.settings.id; }
    void setCompact (bool c) { compact = c; repaint(); }

    std::function<void()> onPlay;
    std::function<void()> onMenu;
    std::function<void()> onFavorite;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    bool keyPressed (const juce::KeyPress&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    SoundboardEngine::PadInfo info;
    int number;
    bool compact = false, pressed = false;
    IconButton menuButton { Icon::more, "Pad options" };
    IconButton starButton { Icon::star, "Add to Favorites" };
};

/**
    The Soundboard workspace: pad grid, Add sounds, Stop all, drag-and-drop of
    audio files, pad editor (name, trim, fades, gain, play mode, loop, colour).
    Message thread only; the engine's tick() runs in AudioEngine::tick().
*/
class SoundboardPanel final : public juce::Component,
                              public juce::FileDragAndDropTarget
{
public:
    SoundboardPanel (SoundboardEngine& engine, DialogHost& dialogs);
    ~SoundboardPanel() override;

    /** UI timer: pad states, progress, playing highlight. */
    void tick();
    /** Opens the pad editor (also used by screenshots). */
    void editPad (const std::string& id);
    /** Triggers the n-th pad (0-based, keyboard 1..9, 0). */
    void triggerPad (int index);
    void addFiles (const juce::StringArray& paths);

    /** Pad editor "Hotkey" row (global hotkey, the same as Settings >
        Hotkeys > Play sound). Wired by the main window; unset = no row. */
    std::function<hotkeys::KeyChord (const std::string& padId)> getPadHotkey;
    /** Sets (empty chord: removes) the pad's hotkey; returns "" or why not. */
    std::function<juce::String (const std::string& padId, const hotkeys::KeyChord&)> setPadHotkey;
    std::function<bool (int vkCode)> isKeyDown;
    std::function<void (bool listening)> onHotkeyListening;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

    static bool isAudioFile (const juce::String& path);

private:
    void rebuild();
    void showPadMenu (const std::string& id);
    void toggleFavorite (const std::string& id);
    void chooseFiles();
    void relink (const std::string& id);

    SoundboardEngine& engine;
    DialogHost& dialogs;
    Card card { "Soundboard" };
    PushButton addButton { "Add sounds", PushButton::Kind::primary, Icon::plus };
    PushButton stopButton { "Stop all", PushButton::Kind::neutral, Icon::stop };
    TextLabel hint { {}, TextLabel::Style::secondary };
    juce::Viewport viewport;
    juce::Component grid;
    juce::OwnedArray<PadTile> tiles;
    TextLabel favCaption { "FAVORITES", TextLabel::Style::caps }, favHint { {}, TextLabel::Style::small };
    juce::OwnedArray<PadTile> favTiles;   // compact copies of the starred pads
    std::vector<std::string> favIds;
    std::vector<std::string> shownIds;
    bool dragOver = false;
    std::unique_ptr<juce::FileChooser> chooser;
};

} // namespace vc::ui
