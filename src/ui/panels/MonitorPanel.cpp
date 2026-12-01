#include "MonitorPanel.h"

#include "monitor/MonitorPolicy.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

MonitorPanel::MonitorPanel (AudioEngine& e) : engine (e)
{
    const auto& pref = engine.getMonitorSettings();
    enable.setToggleState (pref.enabled, juce::dontSendNotification);
    enable.setTooltip ("Hear your voice and sounds on a second device (e.g. headphones) while the main output goes to Discord/OBS");
    enable.onClick = [this]
    {
        auto s = engine.getMonitorSettings();
        s.enabled = enable.getToggleState();
        apply (s);
    };

    deviceBox.setTitle ("Monitor device");
    deviceBox.setPlaceholder ("Choose headphones or speakers...");
    deviceBox.onChange = [this] (const juce::String& id)
    {
        auto s = engine.getMonitorSettings();
        s.device = id;
        apply (s);
    };

    level.setTitle ("Monitor level");
    level.formatter = [] (double v) { return v <= -60.0 ? juce::String ("Silent") : juce::String (v, 1) + " dB"; };
    level.setValue (pref.levelDb, juce::dontSendNotification);
    level.onValueChange = [this]
    {
        auto s = engine.getMonitorSettings();
        s.levelDb = (float) level.getValue();
        apply (s);
        levelValue.setText (level.getTextFromValue (level.getValue()));
    };

    levelValue.setJustification (juce::Justification::centredRight);
    levelValue.setText (level.getTextFromValue (level.getValue()));
    statusText.setJustification (juce::Justification::topLeft);
    detailText.setJustification (juce::Justification::topLeft);
    notesText.setJustification (juce::Justification::topLeft);
    notesText.setText ("The monitor carries exactly what the main output sends (voice + sounds). It runs on its own "
                       "clock: the app corrects the drift between the two devices, so it adds a little latency of its "
                       "own (shown above, an estimate). The main output is never delayed or resampled by it, and if "
                       "the monitor fails or is unplugged the voice keeps running.");
    for (auto* c : std::initializer_list<juce::Component*> { &enable, &deviceLabel, &deviceBox, &levelLabel, &level, &levelValue,
                                                              &statusText, &detailText, &notesText })
        addAndMakeVisible (c);
    refresh();
    startTimerHz (4);
}

MonitorPanel::~MonitorPanel() = default;

void MonitorPanel::apply (const MonitorSettings& s)
{
    engine.setMonitorSettings (s);
    refresh();
}

juce::String MonitorPanel::describe (const MonitorOutput::Status& s, bool enabled)
{
    using State = MonitorOutput::State;
    if (! enabled || s.state == State::off)
        return "Monitor off.";
    switch (s.state)
    {
        case State::running:
            return "Monitoring on " + s.device + ": about " + juce::String (s.totalMs, 1) + " ms from mic to ears (estimate)"
                   + (s.warnLatency ? ". That's above " + juce::String ((int) MonitorPolicy::warnLatencyMs)
                                          + " ms and may feel distracting: a smaller main buffer or fewer latency-adding effects help."
                                    : ".");
        case State::waiting:   return "Starting the monitor...";
        default:               return s.message;
    }
}

void MonitorPanel::refresh()
{
    const auto& pref = engine.getMonitorSettings();
    const auto main = engine.getStatus();

    // Device list: refresh every ~2 s (cheap) and when the main output changes.
    if (--deviceRefreshCountdown <= 0 && ! deviceBox.isPopupOpen())
    {
        deviceRefreshCountdown = 8;
        const auto names = engine.getMonitorDevices();
        const auto key = names.joinIntoString ("|") + "#" + main.outputDevice + "#" + pref.device;
        if (key != lastDevicesKey)
        {
            lastDevicesKey = key;
            std::vector<DropdownItem> items;
            for (const auto& n : names)
            {
                const bool isMain = n == main.outputDevice;
                items.push_back ({ n, n, {}, ! isMain, isMain ? juce::String ("main output") : juce::String() });
            }
            if (pref.device.isNotEmpty() && ! names.contains (pref.device))
                items.push_back ({ pref.device, pref.device, {}, true, "not connected" });
            deviceBox.setItems (std::move (items));
        }
    }
    if (! deviceBox.isPopupOpen())
        deviceBox.setSelectedId (pref.device);
    enable.setToggleState (pref.enabled, juce::dontSendNotification);

    const auto s = engine.getMonitorStatus();
    statusText.setText (describe (s, pref.enabled));
    const bool problem = pref.enabled && s.state != MonitorOutput::State::running;
    statusText.setColourRole ((int) (problem ? Role::warning : (s.warnLatency ? Role::warning : Role::text)));

    juce::String detail;
    if (pref.enabled && s.state == MonitorOutput::State::running)
    {
        const auto& b = s.bridge;
        detail << s.deviceType << ", " << juce::String (s.sampleRate / 1000.0, 1) << " kHz, buffer " << s.bufferSize
               << " (output latency " << juce::String (s.outputLatencyMs, 1) << " ms, reported by the driver)\n"
               << "Drift buffer " << juce::String (b.fillMs, 1) << " ms (target " << juce::String (b.targetMs, 1)
               << " ms); clock difference " << juce::String (juce::roundToInt (b.correctionPpm)) << " ppm"
               << (b.resampling() ? "; resampled " + juce::String (b.sourceRate / 1000.0, 1) + " -> "
                                        + juce::String (b.monitorRate / 1000.0, 1) + " kHz (monitor only)"
                                  : juce::String())
               << "\nMonitor dropouts " << (int) b.underruns << ", skips " << (int) b.resyncs << ", reconnects " << s.reopens;
    }
    detailText.setText (detail);
    deviceBox.setEnabled (true);
    level.setEnabled (pref.enabled);
    if (! level.isMouseButtonDown())
    {
        level.setValue (pref.levelDb, juce::dontSendNotification);
        levelValue.setText (level.getTextFromValue (level.getValue()));
    }
}

void MonitorPanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    enable.setBounds (r.removeFromTop (m.inputHeight).withWidth (enable.getIdealWidth()));
    r.removeFromTop (m.space4);
    const auto row = [&] (TextLabel& label, juce::Component& c)
    {
        auto line = r.removeFromTop (m.inputHeight);
        label.setBounds (line.removeFromLeft (m.labelColumn));
        c.setBounds (line);
        r.removeFromTop (m.space3);
    };
    row (deviceLabel, deviceBox);
    {
        auto line = r.removeFromTop (m.inputHeight);
        levelLabel.setBounds (line.removeFromLeft (m.labelColumn));
        levelValue.setBounds (line.removeFromRight (m.labelColumn / 2));
        level.setBounds (line.withTrimmedRight (m.space3));
        r.removeFromTop (m.space3);
    }
    r.removeFromTop (m.space2);
    statusText.setBounds (r.removeFromTop (m.captionHeight * 2));
    r.removeFromTop (m.space2);
    detailText.setBounds (r.removeFromTop (m.captionHeight * 3));
    r.removeFromTop (m.space4);
    notesText.setBounds (r.removeFromTop (m.captionHeight * 4));
}

} // namespace vc::ui
