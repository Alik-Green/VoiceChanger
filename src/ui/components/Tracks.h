#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"
#include "Meter.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

/**
    Left header of a track row: colour tab, icon + name, mute button, slim
    horizontal meter, level fader with dB readout. Content goes to the right.
*/
class RowHeader final : public juce::Component
{
public:
    /** `trackRole`: Role::trackMic / trackSoundboard / trackOutput (follows the theme). */
    RowHeader (juce::String name, Icon icon, Role trackRole);

    Meter& meter() noexcept { return levelMeter; }
    Fader& fader() noexcept { return level; }
    IconButton& muteButton() noexcept { return mute; }
    void setShowMute (bool s) { mute.setVisible (s); resized(); }
    void setSubtitle (juce::String s) { subtitle = std::move (s); repaint(); }
    void setSelected (bool s) { selected = s; repaint(); }
    /** Replaces the fader row with another control (e.g. a Bypass chip). */
    void setAccessory (juce::Component* c);
    /** Greys the meter out with a tooltip-style note (no signal tap yet). */
    void setMeterUnavailable (const juce::String& why);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::Rectangle<int> contentArea() const;
    juce::String name, subtitle;
    Icon icon;
    Role colourRole;
    bool selected = false;
    juce::Component* accessory = nullptr;
    juce::String meterNote;
    IconButton mute { Icon::micOff, "Mute" };
    Meter levelMeter { Meter::Orientation::horizontal, true };
    Fader level { true, -60.0, 12.0, 0.0, 0.1 };
    TextLabel levelText { {}, TextLabel::Style::small };
};

/** Pastel clip-style block (tinted fill, same-hue waveform or text). */
class ClipBlock final : public juce::Component
{
public:
    /** Hue = the theme colour `role`, optionally rotated (0..1) to tell blocks apart. */
    ClipBlock (juce::String title, Role role, float hueShift = 0.0f);
    void setTitle (juce::String t) { title = std::move (t); repaint(); }
    void setBody (juce::String b) { body = std::move (b); repaint(); }
    /** Draws a decorative waveform (seeded) instead of body text. */
    void setWaveformSeed (int seed) { waveSeed = seed; repaint(); }
    void setDashed (bool d) { dashed = d; repaint(); }
    void paint (juce::Graphics&) override;

private:
    juce::String title, body;
    Role role;
    float hueShift = 0.0f;
    int waveSeed = 0;
    bool dashed = false;
};

/** Row = header (fixed width) + content. Draws the divider below. */
class TrackRow final : public juce::Component
{
public:
    TrackRow (RowHeader& header, juce::Component& content);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    RowHeader& header;
    juce::Component& content;
};

} // namespace vc::ui
