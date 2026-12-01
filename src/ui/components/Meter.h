#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "core/LevelMeter.h"

#include <functional>

namespace vc::ui {

/**
    Peak meter (vertical or horizontal, mono or stereo).

    - Source: a StereoLevelMeter written by the audio thread; tick() (UI timer,
      ~30 fps) reads and resets it. Ballistics are UI-side only: instant
      attack, ~20 dB/s release, 1.5 s peak hold, latched clip LED (click to reset).
    - dB scale 0 to -60 with optional tick labels.
    - Colours: success up to -12 dB, warning to -3 dB, danger above.
*/
class Meter final : public juce::Component,
                    public juce::SettableTooltipClient
{
public:
    enum class Orientation { vertical, horizontal };

    Meter (Orientation o = Orientation::vertical, bool stereo = true);

    void setSource (StereoLevelMeter* src) noexcept { source = src; }
    void setShowScale (bool shouldShow) { showScale = shouldShow; repaint(); }
    void setShowClip (bool shouldShow) { showClip = shouldShow; repaint(); }

    /** UI timer. Reads the source and advances ballistics. */
    void tick();

    /** For previews/screenshots: fixed levels in dBFS. */
    void setDemoLevels (float leftDb, float rightDb);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    /** Screen readers: read-only text value with the current peak level(s). */
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    juce::String describeLevels() const;

    static constexpr float floorDb = -60.0f;
    /** Width needed for the scale labels (vertical). */
    static constexpr int scaleWidth = 24;

private:
    struct Channel
    {
        float displayDb = -100.0f, holdDb = -100.0f;
        int holdFrames = 0;
        bool clipped = false;
        void push (float linear);
    };

    void paintBar (juce::Graphics&, juce::Rectangle<float> r, const Channel& ch) const;
    float proportion (float db) const noexcept { return juce::jlimit (0.0f, 1.0f, (db - floorDb) / -floorDb); }

    Orientation orientation;
    bool stereo;
    bool showScale = false, showClip = true;
    StereoLevelMeter* source = nullptr;
    Channel left, right;
};

} // namespace vc::ui
