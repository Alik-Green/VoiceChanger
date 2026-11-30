#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Controls.h"

#include <memory>

namespace vc::ui {

class DevicePanel;
class MonitorPanel;
class HotkeysPanel;
class SettingsPanel;

/**
    The single Settings dialog: "Audio" tab (device mode, microphone, output,
    rate, buffer, diagnostics), "Monitor" tab (optional second output),
    "Hotkeys" tab (global hotkeys) and "General" tab (theme, accent, toolbar).
    Only the visible tab exists: the Audio tab's device queries and timer don't
    run while General is shown.
*/
class SettingsDialog final : public juce::Component
{
public:
    enum class Tab { audio, monitor, hotkeys, general };

    SettingsDialog (AudioEngine& engine, UiSettings ui, Tab initial);
    ~SettingsDialog() override;

    void showTab (Tab t);
    Tab getTab() const noexcept { return tab; }
    HotkeysPanel* getHotkeysPanel() const noexcept { return hotkeys.get(); }

    std::function<void (const UiSettings&)> onUiChange;
    std::function<void()> onDiagnosticsCopied;
    std::function<void()> onCopyFeedbackReport;

    void resized() override;

private:
    AudioEngine& engine;
    UiSettings ui;
    Tab tab = Tab::audio;
    SegmentedControl tabs { { "Audio", "Monitor", "Hotkeys", "General" } };
    std::unique_ptr<DevicePanel> audio;
    std::unique_ptr<MonitorPanel> monitor;
    std::unique_ptr<HotkeysPanel> hotkeys;
    std::unique_ptr<SettingsPanel> general;
};

} // namespace vc::ui
