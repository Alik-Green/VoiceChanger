#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

namespace vc::ui {

/**
    Settings > Monitor: an optional second output to hear yourself (voice +
    sounds, exactly what the main output carries) on headphones while the main
    output goes to a virtual cable. On / off, device, level, and a live status:
    estimated mic-to-ears latency (warns above 30 ms), the clock drift being
    corrected, resampling, and dropouts. Message thread only.
*/
class MonitorPanel final : public juce::Component,
                           private juce::Timer
{
public:
    explicit MonitorPanel (AudioEngine& engine);
    ~MonitorPanel() override;

    void refresh();
    void resized() override;

    /** Status text for the current state (also used by the Mixer row tooltip). */
    static juce::String describe (const MonitorOutput::Status& s, bool enabled);

private:
    void timerCallback() override { refresh(); }
    void apply (const MonitorSettings& s);

    AudioEngine& engine;
    ToggleChip enable { "Monitor on", Icon::headphones };
    TextLabel deviceLabel { "Monitor device", TextLabel::Style::secondary },
        levelLabel { "Monitor level", TextLabel::Style::secondary };
    Dropdown deviceBox;
    Fader level { true, -60.0, 6.0, -6.0, 0.5 };
    TextLabel levelValue { {}, TextLabel::Style::body };
    TextLabel statusText { {}, TextLabel::Style::body }, detailText { {}, TextLabel::Style::small },
        notesText { {}, TextLabel::Style::small };
    juce::String lastDevicesKey;
    int deviceRefreshCountdown = 0;
};

} // namespace vc::ui
