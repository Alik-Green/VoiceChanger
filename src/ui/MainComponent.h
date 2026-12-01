#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "core/EventLog.h"
#include "ui/components/Chrome.h"
#include "ui/components/Controls.h"
#include "ui/components/Meter.h"
#include "ui/components/Overlays.h"
#include "ui/components/Tracks.h"

#include <memory>

namespace vc::ui {

class ChannelsPanel;
class GraphEditor;
class SoundboardPanel;
class VoicePanel;

/**
    The main window content.

    Layout: top bar (brand, workspace switcher, customisable toolbar, settings)
    | workspace content + master meter strip on the right | status bar with the
    latency readout. Dialogs and toasts are drawn by the app (DialogHost,
    ToastHost), never native message boxes.

    Message thread only. A 30 fps timer drives engine.tick(), meters and status.
*/
class MainComponent final : public juce::Component,
                            public juce::TooltipClient,
                            public OverlayRoot,
                            private juce::Timer,
                            private juce::ChangeListener
{
public:
    enum class Workspace { mixer, voice, soundboard, graph };

    explicit MainComponent (AudioEngine& engine);
    ~MainComponent() override;

    void setWorkspace (Workspace w, bool persist = true);
    Workspace getWorkspace() const noexcept { return workspace; }

    enum class SettingsTab { audio, monitor, hotkeys, general };
    /** The Settings dialog (Audio / Monitor / Hotkeys / General tabs). */
    void showSettings (SettingsTab tab = SettingsTab::audio);
    void showAbout();
    void closeDialogs() { dialogs.close(); }
    /** Shows the Voice workspace with this effect selected in the inspector. */
    void selectVoiceEffect (const juce::String& effectId);
    /** Copies AudioEngine::getDiagnostics() to the clipboard and confirms with a toast. */
    void copyDiagnostics();
    /** Persists the native window state (juce::DocumentWindow::getWindowStateAsString). */
    void setWindowState (const juce::String& state);

    /** Screenshot/preview mode: fixed meter levels and a sample status, no engine ticks. */
    void setPreviewMode (bool preview);
    /** Screenshot mode only: the microphone health shown in the sample status. */
    void setPreviewInputHealth (InputHealth::State s);

    /** Applies + persists UI settings (theme, accent, toolbar, workspace). */
    void applyUiSettings (const UiSettings& s, bool persist);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    /** In-app shortcuts (see Shortcuts.h); keys bubble up here from focused children. */
    bool keyPressed (const juce::KeyPress&) override;
    void parentHierarchyChanged() override;
    /** The keyboard shortcut list (F1). */
    void showShortcuts();
    SoundboardPanel* getSoundboardPanel() noexcept { return soundboardPanel.get(); }
    VoicePanel* getVoicePanel() noexcept { return voicePanel.get(); }
    GraphEditor* getGraphEditor() noexcept { return graphView.get(); }
    ChannelsPanel* getChannelsPanel() noexcept { return channelsPanel.get(); }

    static juce::String workspaceId (Workspace w);
    static Workspace workspaceFromId (const juce::String& id);

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void rebuildToolbar();
    void updateStatus (const AudioEngine::Status& s);
    void updateTrackContent();
    void bindFader (Fader& f, const char* paramId);
    AudioEngine::Status currentStatus() const;
    void refreshMicList();
    void updateMicHealth (const AudioEngine::Status& s);
    void updateBanner (const AudioEngine::Status& s);
    /** Records new warnings/errors (fallbacks, failed opens, dropouts, input problems). */
    void logEvents (const AudioEngine::Status& s);
public:
    /** One pasteable block for bug reports: app + Windows version, diagnostics,
        settings summary and recent warnings/errors, with personal paths and
        names removed. */
    juce::String buildFeedbackReport() const;
    void copyFeedbackReport();
private:
    EventLog events;
    juce::String loggedMessage, loggedFallback;
    int loggedXruns = 0;
    InputHealth::State loggedHealth = InputHealth::State::unknown;

    AudioEngine& engine;
    UiSettings ui;
    Workspace workspace = Workspace::mixer;
    bool preview = false;
    InputHealth::State previewHealth = InputHealth::State::ok;

    // Top bar
    SegmentedControl workspaces { { "Mixer", "Voice", "Soundboard", "Graph" } };
    IconButton settingsButton { Icon::gear, "Settings" }, aboutButton { Icon::info, "About VoiceChanger" };
    ToggleChip bypassChip { "Bypass", Icon::power }, muteChip { "Mute mic", Icon::micOff }, eqChip { "EQ", Icon::eq },
        monitorChip { "Monitor", Icon::headphones };
    void toggleMonitor();
    void updateMonitorChip();
    PushButton stopAllButton { "Stop all", PushButton::Kind::ghost, Icon::stop };
    TextLabel latencyChip { {}, TextLabel::Style::body };
    juce::Array<juce::Component*> toolbarItems;

    // Notices: input-health problems, first-launch feedback guard
    Banner banner;
    enum class BannerReason { none, health, feedback, graph };
    BannerReason bannerReason = BannerReason::none;
    InputHealth::State dismissedHealth = InputHealth::State::unknown;
    bool feedbackDismissed = false;
    juce::String dismissedGraphProblem;
    juce::String micListKey;

    // Master strip
    Meter inMeter { Meter::Orientation::vertical, true }, outMeter { Meter::Orientation::vertical, true };

    // Workspaces
    juce::Component mixerPage, voicePage, soundboardPage, graphPage;

    // Mixer: track rows
    // (No soundboard row: sounds are mixed per channel by its graph, D31.)
    RowHeader micHeader, outHeader;
    class MicContent;
    class OutputContent;
    std::unique_ptr<MicContent> micContent;
    std::unique_ptr<OutputContent> outContent;
    std::unique_ptr<TrackRow> micRow, outRow;
    std::unique_ptr<ChannelsPanel> channelsPanel;
    int seenAutosaveNotes = 0;

    // Voice: effect chain + inspector (the Equalizer's inspector is the EQ editor)
    std::unique_ptr<VoicePanel> voicePanel;
    void setGlobalBypass (bool b);

    // Soundboard
    std::unique_ptr<SoundboardPanel> soundboardPanel;

    // Graph
    std::unique_ptr<GraphEditor> graphView;

    // Status bar text (painted)
    juce::String statusLeft, statusLatency, statusTier, statusDropouts, statusTooltip;
    bool statusFallback = false;
    /** Status bar tooltip: preferred vs actual mode/rate and any fallback reason. */
    juce::String getTooltip() override;
    bool statusDeviceOpen = false, statusTierZero = true, statusDropoutsBad = false;
    juce::Rectangle<int> statusDropRect;   // the dropouts text (a link when a larger buffer is offered)
    int offerBufferSize = 0;
    std::string lastTriggerVoice;          // active voice when a trigger last ran               // "use a larger buffer" offer (0 = none)
    void offerLargerBuffer();

    // Overlays (last = on top)
    ToastHost toasts;
    DialogHost dialogs;
    juce::TooltipWindow tooltips { this, 600 };

    int tickCount = 0;
    bool lastMuted = false;
};

} // namespace vc::ui
