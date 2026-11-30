#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

namespace vc::ui {

/** Settings > Audio tab content: device mode, input, output, sample rate (Auto),
    max auto rate, buffer, auto-buffer, and "Why this latency?" (preference vs
    actual, probe results, fallback reason, Copy report). */
class DevicePanel final : public juce::Component,
                          private juce::ChangeListener,
                          private juce::Timer
{
public:
    explicit DevicePanel (AudioEngine&);
    /** Called after diagnostics were copied (e.g. to show a toast). */
    std::function<void()> onDiagnosticsCopied;
    ~DevicePanel() override;

    void refresh();
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }
    void timerCallback() override;

    AudioEngine& engine;
    TextLabel modeLabel { "Device mode", TextLabel::Style::secondary }, inputLabel { "Microphone", TextLabel::Style::secondary },
        outputLabel { "Output", TextLabel::Style::secondary }, rateLabel { "Sample rate", TextLabel::Style::secondary },
        bufferLabel { "Buffer size", TextLabel::Style::secondary }, maxRateLabel { "Max auto rate", TextLabel::Style::secondary };
    Dropdown modeBox, inputBox, outputBox, rateBox, maxRateBox, bufferBox;
    juce::ToggleButton autoBuffer { "Auto: smallest buffer without dropouts" };
    TextLabel statusText { {}, TextLabel::Style::body }, healthText { {}, TextLabel::Style::body },
        notesText { {}, TextLabel::Style::small };
    PushButton copyDiagnostics { "Copy diagnostics", PushButton::Kind::ghost };

    // "Why this latency?"
    TextLabel latencySummary { {}, TextLabel::Style::body };
    PushButton whyButton { "Why this latency?", PushButton::Kind::neutral },
        copyReport { "Copy report", PushButton::Kind::ghost }, retryButton { "Retry preferred", PushButton::Kind::ghost };
    juce::TextEditor reportView;
    bool showingReport = false;
    juce::String summaryKey;
    void updateLatencySummary();
    void layoutReport();
    bool refreshing = false;
    juce::String refreshKey;
    /** Runs a device change after the popup has closed and repainted
        (opening a Windows audio device blocks for a moment). */
    void deferDeviceChange (std::function<void()> change);
};

} // namespace vc::ui
