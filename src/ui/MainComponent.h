#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Controls.h"
#include "ui/components/Meter.h"
#include "ui/components/Overlays.h"
#include "ui/components/Tracks.h"

#include <memory>

namespace vc::ui {

class EqPanel;
class GraphView;

/**
    The main window content.

    Layout: top bar (brand, workspace switcher, customisable toolbar, settings)
    | workspace content + master meter strip on the right | status bar with the
    latency readout. Dialogs and toasts are drawn by the app (DialogHost,
    ToastHost), never native message boxes.

    Message thread only. A 30 fps timer drives engine.tick(), meters and status.
*/
class MainComponent final : public juce::Component,
                            public OverlayRoot,
                            private juce::Timer,
                            private juce::ChangeListener
{
public:
    enum class Workspace { simple, voice, soundboard, graph };

    explicit MainComponent (AudioEngine& engine);
    ~MainComponent() override;

    void setWorkspace (Workspace w, bool persist = true);
    Workspace getWorkspace() const noexcept { return workspace; }

    void showSettings();
    void showAudioSetup();
    void showAbout();

    /** Screenshot/preview mode: fixed meter levels and a sample status, no engine ticks. */
    void setPreviewMode (bool preview);

    /** Applies + persists UI settings (theme, accent, toolbar, workspace). */
    void applyUiSettings (const UiSettings& s, bool persist);

    void paint (juce::Graphics&) override;
    void resized() override;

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

    AudioEngine& engine;
    UiSettings ui;
    Workspace workspace = Workspace::simple;
    bool preview = false;

    // Top bar
    SegmentedControl workspaces { { "Simple", "Voice", "Soundboard", "Graph" } };
    IconButton settingsButton { Icon::gear, "Settings" }, aboutButton { Icon::info, "About VoiceChanger" };
    PushButton audioSetupButton { "Audio setup", PushButton::Kind::ghost, Icon::speaker };
    ToggleChip bypassChip { "Bypass", Icon::power }, muteChip { "Mute mic", Icon::micOff }, eqChip { "EQ", Icon::eq };
    PushButton stopAllButton { "Stop all", PushButton::Kind::ghost, Icon::stop };
    TextLabel latencyChip { {}, TextLabel::Style::body };
    juce::Array<juce::Component*> toolbarItems;

    // Feedback banner
    class Banner;
    std::unique_ptr<Banner> banner;

    // Master strip
    Meter inMeter { Meter::Orientation::vertical, true }, outMeter { Meter::Orientation::vertical, true };

    // Workspaces
    juce::Component simplePage, voicePage, soundboardPage, graphPage;

    // Simple: track rows
    RowHeader micHeader, sbHeader, outHeader;
    class MicContent;
    class SoundboardContent;
    class OutputContent;
    std::unique_ptr<MicContent> micContent;
    std::unique_ptr<SoundboardContent> sbContent;
    std::unique_ptr<OutputContent> outContent;
    std::unique_ptr<TrackRow> micRow, sbRow, outRow;

    // Voice
    Card effectCard { "Voice effect" };
    TextLabel effectText { {}, TextLabel::Style::secondary };
    ToggleChip effectBypass { "Bypass effect", Icon::power };
    Card eqCard { "Equalizer" };
    std::unique_ptr<EqPanel> eqPanel;

    // Soundboard
    Card padsCard { "Soundboard" };
    juce::OwnedArray<ClipBlock> padPlaceholders;

    // Graph
    std::unique_ptr<GraphView> graphView;

    // Status bar text (painted)
    juce::String statusLeft, statusLatency, statusTier, statusDropouts;
    bool statusDeviceOpen = false, statusTierZero = true, statusDropoutsBad = false;

    // Overlays (last = on top)
    ToastHost toasts;
    DialogHost dialogs;
    juce::TooltipWindow tooltips { this, 600 };

    int tickCount = 0;
    bool lastMuted = false;
};

} // namespace vc::ui
