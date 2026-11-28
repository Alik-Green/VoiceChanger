#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"

namespace vc::ui {

/** Dark theme used across the app. */
class DarkLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    DarkLookAndFeel();
};

/** Vertical peak meter fed from a lock-free LevelMeter, repainted by the owner's timer. */
class MeterBar final : public juce::Component
{
public:
    explicit MeterBar (juce::String label) : name (std::move (label)) {}
    void setPeak (float linearPeak);
    void paint (juce::Graphics&) override;

private:
    juce::String name;
    float displayDb = -100.0f;
    float holdDb = -100.0f;
    int holdFrames = 0;
};

/** Devices tab: Device mode, input, output, sample rate, buffer size, auto-buffer. */
class DevicePanel final : public juce::Component,
                          private juce::ChangeListener
{
public:
    explicit DevicePanel (AudioEngine&);
    ~DevicePanel() override;

    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();
    void updateStatus (const AudioEngine::Status&);

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    AudioEngine& engine;
    juce::Label modeLabel { {}, "Device mode" }, inputLabel { {}, "Input (mic)" },
                outputLabel { {}, "Output" }, rateLabel { {}, "Sample rate" },
                bufferLabel { {}, "Buffer size" };
    juce::ComboBox modeBox, inputBox, outputBox, rateBox, bufferBox;
    juce::ToggleButton autoBuffer { "Auto: smallest buffer without dropouts" };
    juce::Label statusText, notesText;
    bool refreshing = false;
};

/** Persistent bottom bar: meters, latency, tier, xruns, Bypass / Mute / Stop all. */
class BottomBar final : public juce::Component
{
public:
    explicit BottomBar (AudioEngine&);
    void resized() override;
    void paint (juce::Graphics&) override;
    void update (const AudioEngine::Status&);

private:
    AudioEngine& engine;
    MeterBar inMeter { "IN" }, outMeter { "OUT" };
    juce::Label latencyText, tierText, xrunText;
    juce::TextButton bypassButton { "Bypass" }, muteButton { "Mute mic" }, stopAllButton { "Stop all" },
                     aboutButton { "About" };
};

/** Top-level content: tabs + bottom bar. Owns the 30 fps UI timer. */
class MainComponent final : public juce::Component,
                            private juce::Timer
{
public:
    explicit MainComponent (AudioEngine&);
    ~MainComponent() override;

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;

    AudioEngine& engine;
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    DevicePanel* devicePanel = nullptr;   // owned by tabs
    BottomBar bottomBar;
    juce::Label banner;
};

/** Shows the About box (version, licences, links). */
void showAboutBox();

} // namespace vc::ui
