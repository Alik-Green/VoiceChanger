#include "MainComponent.h"

#include "core/DeviceModePolicy.h"
#include "core/Redact.h"
#include "nodes/ParametricEqNode.h"
#include "ui/panels/DevicePanel.h"
#include "graph/VoiceChain.h"
#include "ui/panels/GraphEditor.h"
#include "ui/panels/MonitorPanel.h"
#include "ui/panels/SoundboardPanel.h"
#include "ui/Shortcuts.h"
#include "ui/panels/SettingsDialog.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/panels/VoicePanel.h"
#include "ui/theme/Theme.h"
#include "version.h"

namespace vc::ui {

namespace {

juce::String fmtMs (double ms) { return juce::String (ms, 2) + " ms"; }

/** "Equalizer > Robot" or "No effects" for the Mixer's voice block. */
juce::String voiceSummary (AudioEngine& engine)
{
    const auto fx = engine.getAdjustableNodes();
    if (fx.empty())
        return engine.isCustomGraph() ? juce::String ("Custom graph without adjustable nodes. Click to edit.")
                                      : juce::String ("No effects: clean, zero app latency. Click to add effects.");
    juce::StringArray names;
    for (const auto& f : fx)
    {
        auto n = VoicePanel::displayName (fx, f);
        if (auto node = engine.getGraph().getNode (f.id); node != nullptr && node->isBypassed())
            n << " (off)";
        names.add (n);
    }
    return (engine.isBypassed() ? "Bypassed: " : "") + (engine.isCustomGraph() ? juce::String ("Custom graph: ") : juce::String())
           + names.joinIntoString (engine.isCustomGraph() ? ", " : "  >  ") + ". Click to edit.";
}

} // namespace

//==============================================================================
class MainComponent::MicContent final : public juce::Component
{
public:
    MicContent()
    {
        addAndMakeVisible (voice);
        addAndMakeVisible (deviceTitle);
        addAndMakeVisible (device);
        addAndMakeVisible (health);
        deviceTitle.setColourRole ((int) Role::textSecondary);
        device.setPlaceholder ("Choose a microphone...");
        device.setTitle ("Microphone device");
        device.setTooltip ("The microphone this app listens to");
        health.setJustification (juce::Justification::topLeft);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setTitle ("Microphone chain");
    }
    void paint (juce::Graphics& g) override
    {
        g.setColour (col (Role::panel));
        g.fillRoundedRectangle (deviceArea.toFloat(), metrics().radiusControl);
    }
    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds();
        deviceArea = r.removeFromLeft (juce::jlimit (m.mixerSidePanelMin, m.mixerSidePanelMax, r.getWidth() * 36 / 100));
        auto d = deviceArea.reduced (m.space3, m.space2);
        deviceTitle.setBounds (d.removeFromTop (m.captionHeight));
        d.removeFromTop (m.space1 / 2);
        device.setBounds (d.removeFromTop (m.inputHeight));
        d.removeFromTop (m.space1);
        health.setBounds (d);
        r.removeFromLeft (m.space2);
        voice.setBounds (r);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (onOpen && e.mouseWasClicked() && ! deviceArea.contains (e.getPosition()))
            onOpen();
    }
    ClipBlock voice { "Voice", Role::trackMic };
    TextLabel deviceTitle { "INPUT DEVICE", TextLabel::Style::caps }, health { {}, TextLabel::Style::small };
    Dropdown device;
    juce::Rectangle<int> deviceArea;
    std::function<void()> onOpen;
};

class MainComponent::SoundboardContent final : public juce::Component
{
public:
    explicit SoundboardContent (SoundboardEngine& e) : engine (e)
    {
        empty.setBody ("No sounds yet. Open the soundboard to add MP3, WAV, FLAC, OGG or AIFF files. "
                       "Sounds mix in with zero added mic latency.");
        empty.setDashed (true);
        addAndMakeVisible (empty);
        open.onClick = [this] { if (onOpen) onOpen(); };
        addAndMakeVisible (open);
    }
    void update()
    {
        const auto pads = engine.getPads();
        const int shown = std::min ((int) pads.size(), maxTiles());
        if (shown != tiles.size())
        {
            tiles.clear();
            for (int i = 0; i < shown; ++i)
            {
                auto* t = tiles.add (new PadTile (i + 1));
                t->setCompact (true);
                t->onPlay = [this, i] { const auto p = engine.getPads(); if (i < (int) p.size()) engine.play (p[(size_t) i].settings.id); };
                addAndMakeVisible (t);
            }
            resized();
        }
        for (int i = 0; i < shown; ++i)
            tiles[i]->setInfo (pads[(size_t) i]);
        empty.setVisible (pads.empty());
    }
    int maxTiles() const
    {
        const auto& m = metrics();
        return std::max (1, (getWidth() - open.getIdealWidth() - m.space2) / (m.padMinWidth * 3 / 4 + m.space2));
    }
    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds();
        open.setBounds (r.removeFromRight (open.getIdealWidth()).withSizeKeepingCentre (open.getIdealWidth(), m.rowHeight));
        r.removeFromRight (m.space2);
        empty.setBounds (r);
        const int n = std::max (1, tiles.size());
        const int w = std::min (m.padMinWidth, (r.getWidth() - (n - 1) * m.space2) / n);
        const int h = std::min (r.getHeight(), m.padHeight);
        for (auto* t : tiles)
        {
            t->setBounds (r.removeFromLeft (w).withSizeKeepingCentre (w, h));
            r.removeFromLeft (m.space2);
        }
    }
    SoundboardEngine& engine;
    ClipBlock empty { "Soundboard", Role::trackSoundboard };
    PushButton open { "Open soundboard", PushButton::Kind::ghost, Icon::grid };
    juce::OwnedArray<PadTile> tiles;
    std::function<void()> onOpen;
};

class MainComponent::OutputContent final : public juce::Component
{
public:
    OutputContent()
    {
        addAndMakeVisible (limiter);
        limiter.setBody ("Safety limiter, no lookahead (zero latency).");
        latencyTitle.setColourRole ((int) Role::textSecondary);
        for (auto* c : std::initializer_list<juce::Component*> { &latencyTitle, &latencyValue, &latencyDetail, &tier })
            addAndMakeVisible (c);
        latencyDetail.setJustification (juce::Justification::topLeft);
        latencyValue.setTip ("Total = input + app + output. Input/output are reported by the driver and may be inexact. "
                             "Virtual cables (e.g. VB-Cable) and the receiving app (Discord, OBS) add latency this app cannot see.");
        tier.setJustification (juce::Justification::centredRight);
    }
    void paint (juce::Graphics& g) override
    {
        g.setColour (col (Role::panel));
        g.fillRoundedRectangle (latencyArea.toFloat(), metrics().radiusControl);
    }
    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds();
        latencyArea = r.removeFromRight (juce::jmin (m.latencyCardMax, r.getWidth() / 2));
        auto la = latencyArea.reduced (m.space3, m.space2);
        auto top = la.removeFromTop (m.captionHeight + m.space1);
        latencyTitle.setBounds (top.removeFromLeft (top.getWidth() / 2));
        tier.setBounds (top);
        latencyValue.setBounds (la.removeFromTop (m.inputHeight));
        latencyDetail.setBounds (la);
        r.removeFromRight (m.space2);
        limiter.setBounds (r);
    }
    ClipBlock limiter { "Limiter", Role::trackOutput };
    TextLabel latencyTitle { "LATENCY", TextLabel::Style::caps }, latencyValue { {}, TextLabel::Style::display },
        latencyDetail { {}, TextLabel::Style::small }, tier { {}, TextLabel::Style::small };
    juce::Rectangle<int> latencyArea;
};

//==============================================================================
MainComponent::MainComponent (AudioEngine& e)
    : engine (e),
      micHeader ("Microphone", Icon::mic, Role::trackMic),
      sbHeader ("Soundboard", Icon::grid, Role::trackSoundboard),
      outHeader ("Output", Icon::speaker, Role::trackOutput)
{
    setOpaque (true);
    ui = engine.getUiSettings();
    ui.toolbar = sanitiseToolbar (ui.toolbar);

    // --- Top bar ---------------------------------------------------------
    workspaces.setIcons ({ Icon::mic, Icon::wand, Icon::grid, Icon::graph });
    workspaces.onChange = [this] (int i) { setWorkspace ((Workspace) i); };
    addAndMakeVisible (workspaces);
    settingsButton.onClick = [this] { showSettings(); };
    aboutButton.onClick = [this] { showAbout(); };
    addAndMakeVisible (settingsButton);
    addAndMakeVisible (aboutButton);

    bypassChip.setTooltip ("Skip every voice effect: clean, zero-latency path. Each effect's own on/off is kept.");
    bypassChip.setOnColourRole ((int) Role::warning);
    bypassChip.onClick = [this] { setGlobalBypass (bypassChip.getToggleState()); };
    muteChip.setTooltip ("Mute the microphone (the soundboard still plays).");
    muteChip.setOnColourRole ((int) Role::danger);
    muteChip.onClick = [this] { engine.setMuted (muteChip.getToggleState()); };
    eqChip.setTooltip ("Turn every Equalizer effect in the voice on or off. Off = skipped entirely (bit-exact, zero latency).");
    eqChip.onClick = [this]
    {
        for (const auto& f : engine.getAdjustableNodes())
            if (f.type == "eq")
                if (auto n = engine.getGraph().getNode (f.id))
                    n->setBypassed (! eqChip.getToggleState());
        voicePanel->refresh();
        updateTrackContent();
    };
    monitorChip.onClick = [this] { toggleMonitor(); };
    stopAllButton.setTooltip ("Stop every soundboard sound (Esc)");
    stopAllButton.onClick = [this] { engine.getSoundboard().stopAll(); };
    stopAllButton.setEnabled (false);
    latencyChip.setJustification (juce::Justification::centred);
    latencyChip.setTip ("Total latency: input + app + output. Device values are reported by the driver.");
    for (auto* c : std::initializer_list<juce::Component*> { &bypassChip, &muteChip, &eqChip, &monitorChip,
                                                             &stopAllButton, &latencyChip })
        addChildComponent (c);

    // --- Banner ------------------------------------------------------------
    banner.onDismiss = [this]
    {
        if (bannerReason == BannerReason::health)
            dismissedHealth = engine.getStatus().inputHealth;
        else if (bannerReason == BannerReason::feedback)
            feedbackDismissed = true;
        else if (bannerReason == BannerReason::graph)
            dismissedGraphProblem = engine.getGraphProblem();
        bannerReason = BannerReason::none;
        resized();
    };
    addChildComponent (banner);

    // --- Master strip ------------------------------------------------------
    inMeter.setSource (&engine.getInputMeter());
    outMeter.setSource (&engine.getOutputMeter());
    inMeter.setShowScale (false);
    outMeter.setShowScale (true);
    addAndMakeVisible (inMeter);
    addAndMakeVisible (outMeter);

    // --- Simple workspace: track rows -------------------------------------
    micContent = std::make_unique<MicContent>();
    micContent->onOpen = [this] { setWorkspace (Workspace::voice); };
    micContent->device.onChange = [this] (const juce::String& id)
    {
        micContent->health.setText ("Opening the microphone...");
        // After the popup has closed and repainted: opening a Windows audio
        // device blocks the message thread for a moment.
        juce::Component::SafePointer<MainComponent> safe (this);
        juce::Timer::callAfterDelay (40, [safe, id]
        {
            if (safe == nullptr)
                return;
            safe->engine.setInputDevice (id);
            safe->micListKey = {};
            safe->refreshMicList();
        });
    };
    sbContent = std::make_unique<SoundboardContent> (engine.getSoundboard());
    sbContent->onOpen = [this] { setWorkspace (Workspace::soundboard); };
    outContent = std::make_unique<OutputContent>();

    micHeader.meter().setSource (&engine.getInputMeter());
    sbHeader.meter().setSource (&engine.getSoundboardMeter());
    outHeader.meter().setSource (&engine.getOutputMeter());
    micHeader.setSubtitle ("Input level");
    micHeader.muteButton().setTooltip ("Mute the microphone (the soundboard still plays)");
    sbHeader.setSubtitle ("Sound level");
    outHeader.setSubtitle ("Master level");
    sbHeader.setShowMute (false);
    outHeader.setShowMute (false);
    micHeader.muteButton().onClick = [this] { engine.setMuted (micHeader.muteButton().getToggleState()); };
    bindFader (micHeader.fader(), "mic_db");
    bindFader (sbHeader.fader(), "sb_db");
    bindFader (outHeader.fader(), "master_db");
    micHeader.setSelected (true);

    micRow = std::make_unique<TrackRow> (micHeader, *micContent);
    sbRow = std::make_unique<TrackRow> (sbHeader, *sbContent);
    outRow = std::make_unique<TrackRow> (outHeader, *outContent);
    mixerPage.addAndMakeVisible (*micRow);
    mixerPage.addAndMakeVisible (*sbRow);
    mixerPage.addAndMakeVisible (*outRow);

    // --- Voice workspace ---------------------------------------------------
    voicePanel = std::make_unique<VoicePanel> (engine, dialogs);
    voicePanel->onBypassClicked = [this] (bool b) { setGlobalBypass (b); };
    voicePanel->onChainChanged = [this] { updateTrackContent(); };
    voicePage.addAndMakeVisible (*voicePanel);

    // --- Soundboard workspace ---------------------------------------------
    soundboardPanel = std::make_unique<SoundboardPanel> (engine.getSoundboard(), dialogs);
    soundboardPage.addAndMakeVisible (*soundboardPanel);
    // Pad editor: its own global hotkey (the same binding as Settings > Hotkeys > Play sound).
    soundboardPanel->getPadHotkey = [this] (const std::string& padId)
    {
        for (const auto& b : engine.getHotkeySettings().bindings)
            if (b.action == "pad" && b.target == padId)
                return b.chord;
        return hotkeys::KeyChord {};
    };
    soundboardPanel->setPadHotkey = [this] (const std::string& padId, const hotkeys::KeyChord& chord) -> juce::String
    {
        auto settings = engine.getHotkeySettings();
        auto& list = settings.bindings;
        list.erase (std::remove_if (list.begin(), list.end(), [&] (const hotkeys::Binding& b) { return b.action == "pad" && b.target == padId; }),
                    list.end());
        if (! chord.isEmpty())
        {
            if ((int) list.size() >= hotkeys::Settings::maxBindings)
                return "You already have " + juce::String (hotkeys::Settings::maxBindings) + " hotkeys; remove one in Settings > Hotkeys first.";
            hotkeys::Binding b;
            b.action = "pad";
            b.target = padId;
            b.chord = chord;
            list.push_back (b);
            for (const auto& issue : hotkeys::check (list))
                if (issue.binding == (int) list.size() - 1 && issue.severity == hotkeys::Severity::error)
                    return juce::String (issue.message);
        }
        engine.setHotkeySettings (settings);
        return {};
    };
    soundboardPanel->isKeyDown = engine.getHotkeys().isSupported()
                                     ? std::function<bool (int)> ([this] (int code) { return engine.getHotkeys().getBackend().isKeyDown (code); })
                                     : std::function<bool (int)> {};
    soundboardPanel->onHotkeyListening = [this] (bool on) { engine.pauseHotkeys (on); };

    // --- Graph workspace ---------------------------------------------------
    graphView = std::make_unique<GraphEditor> (engine, dialogs);
    graphView->onGraphChanged = [this]
    {
        voicePanel->refresh();
        updateTrackContent();
    };
    voicePanel->onOpenGraph = [this] { setWorkspace (Workspace::graph); };
    graphView->onSave = [this] { voicePanel->saveToLibrary(); };
    graphPage.addAndMakeVisible (*graphView);

    for (auto* page : { &mixerPage, &voicePage, &soundboardPage, &graphPage })
        addChildComponent (page);

    // --- Overlays (topmost) -----------------------------------------------
    addAndMakeVisible (toasts);
    addChildComponent (dialogs);

    Theme::get().addChangeListener (this);
    applyUiSettings (ui, false);
    setWorkspace (workspaceFromId (ui.workspace), false);

    lastMuted = engine.isMuted();
    muteChip.setToggleState (lastMuted, juce::dontSendNotification);
    micHeader.muteButton().setToggleState (lastMuted, juce::dontSendNotification);
    bypassChip.setToggleState (engine.isBypassed(), juce::dontSendNotification);
    voicePanel->setBypassState (engine.isBypassed());

    // Global hotkeys (Settings > Hotkeys) change the engine directly; mirror it here.
    engine.onHotkeyAction = [this] (const hotkeys::Binding& b, const juce::String& what)
    {
        const auto& a = b.action;
        if (a == "bypass")
            setGlobalBypass (engine.isBypassed());
        else if (a == "mute")
        {
            lastMuted = engine.isMuted();
            muteChip.setToggleState (lastMuted, juce::dontSendNotification);
            micHeader.muteButton().setToggleState (lastMuted, juce::dontSendNotification);
        }
        else if (a == "monitor")
            updateMonitorChip();
        else if (a == "voice" || a == "next_voice" || a == "prev_voice")
        {
            voicePanel->voiceReplaced();
            graphView->refresh();
            updateTrackContent();
        }
        if (what.isNotEmpty() && a != "pad" && a != "stop_sounds")
            toasts.show (what, what.startsWith ("Couldn't") || what.startsWith ("Choose") ? ToastHost::Kind::warning
                                                                                         : ToastHost::Kind::info);
    };

    // Trigger nodes ("when this happens, do that") act on the app; mirror the
    // states they change and show what happened.
    engine.onTriggerAction = [this] (const juce::String& what)
    {
        if (bypassChip.getToggleState() != engine.isBypassed())
            setGlobalBypass (engine.isBypassed());
        if (const auto id = engine.getLibrary().getActiveId(); id != lastTriggerVoice)
        {
            lastTriggerVoice = id;
            voicePanel->voiceReplaced();
            updateTrackContent();
        }
        if (what.isNotEmpty() && ! what.startsWith ("Sound: "))   // sounds show on the soundboard
            toasts.show (what, what.startsWith ("Trigger: no ") ? ToastHost::Kind::warning : ToastHost::Kind::info);
    };
    lastTriggerVoice = engine.getLibrary().getActiveId();

    setSize (metrics().windowWidth, metrics().windowHeight);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    Theme::get().removeChangeListener (this);
    stopTimer();
    engine.onHotkeyAction = nullptr;
    engine.onTriggerAction = nullptr;
}

void MainComponent::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (offerBufferSize > 0 && statusDropRect.contains (e.getPosition()) ? juce::MouseCursor::PointingHandCursor
                                                                                       : juce::MouseCursor::NormalCursor);
}

void MainComponent::mouseUp (const juce::MouseEvent& e)
{
    if (offerBufferSize > 0 && e.mouseWasClicked() && statusDropRect.contains (e.getPosition()))
        offerLargerBuffer();
}

void MainComponent::offerLargerBuffer()
{
    const auto st = engine.getStatus();
    const int size = engine.getLargerBufferSize();
    if (size <= 0 || st.sampleRate <= 0.0)
        return;
    const auto ms = [&] (int samples) { return juce::String (samples * 1000.0 / st.sampleRate, 1) + " ms"; };
    dialogs.confirm ("Use a larger buffer?",
                     "Dropouts mean the computer can't keep up at " + juce::String (st.bufferSize) + " samples (" + ms (st.bufferSize)
                         + "). A " + juce::String (size) + "-sample buffer (" + ms (size) + ") gives it more time per block: about "
                         + ms (size - st.bufferSize) + " more latency each way, usually no more dropouts.\n\n"
                         "This turns automatic buffer size off; change it any time in Settings > Audio.",
                     "Use " + juce::String (size) + " samples",
                     [this, size]
                     {
                         engine.setBufferSize (size);
                         toasts.show ("Buffer size: " + juce::String (size) + " samples.", ToastHost::Kind::success);
                     });
}

//==============================================================================
juce::String MainComponent::workspaceId (Workspace w)
{
    switch (w)
    {
        case Workspace::voice: return "voice";
        case Workspace::soundboard: return "soundboard";
        case Workspace::graph: return "graph";
        case Workspace::mixer: break;
    }
    return "mixer";
}

MainComponent::Workspace MainComponent::workspaceFromId (const juce::String& id)
{
    if (id == "voice") return Workspace::voice;
    if (id == "soundboard") return Workspace::soundboard;
    if (id == "graph") return Workspace::graph;
    return Workspace::mixer;
}

void MainComponent::setWorkspace (Workspace w, bool persist)
{
    workspace = w;
    workspaces.setSelectedIndex ((int) w, juce::dontSendNotification);
    mixerPage.setVisible (w == Workspace::mixer);
    voicePage.setVisible (w == Workspace::voice);
    soundboardPage.setVisible (w == Workspace::soundboard);
    graphPage.setVisible (w == Workspace::graph);
    if (w == Workspace::graph)
        graphView->refresh();
    if (w == Workspace::soundboard)
        soundboardPanel->tick();
    if (w == Workspace::mixer)
        sbContent->update();
    if (persist && ui.workspace != workspaceId (w))
    {
        ui.workspace = workspaceId (w);
        if (! preview)
            engine.setUiSettings (ui);
    }
}

void MainComponent::bindFader (Fader& f, const char* paramId)
{
    const std::string id (paramId);
    if (auto mixer = engine.getGraph().getNode (chain::mixer))
        f.setValue (mixer->getParameter (id), juce::sendNotificationSync);
    f.onDragStart = nullptr;
    auto previous = f.onValueChange;   // keeps the header's dB readout working
    f.onValueChange = [this, &f, id, previous]
    {
        if (previous)
            previous();
        if (auto mixer = engine.getGraph().getNode (chain::mixer))
            mixer->setParameter (id, (float) f.getValue());
    };
}

void MainComponent::applyUiSettings (const UiSettings& s, bool persist)
{
    ui = s;
    ui.toolbar = sanitiseToolbar (ui.toolbar);
    theme::Argb custom = theme::defaultCustomAccent;
    theme::parseHex (ui.customAccent.toStdString(), custom);
    Theme::get().set (theme::modeFromId (ui.themeMode.toStdString()), ui.accent, custom);
    // UI size multiplies every token (on top of the Windows display scale).
    const auto scale = preview ? 1.0f : (float) juce::jlimit (0.75, 2.0, ui.uiScale);
    if (std::abs (juce::Desktop::getInstance().getGlobalScaleFactor() - scale) > 0.001f)
        juce::Desktop::getInstance().setGlobalScaleFactor (scale);
    rebuildToolbar();
    if (persist && ! preview)
        engine.setUiSettings (ui);
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // Theme changed: the LookAndFeel has already re-applied its colours.
    if (auto* top = getTopLevelComponent())
    {
        top->sendLookAndFeelChange();
        if (auto* w = dynamic_cast<juce::DocumentWindow*> (top))
            w->setBackgroundColour (col (Role::window));
        top->repaint();
    }
    else
    {
        sendLookAndFeelChange();
    }
    repaint();
}

void MainComponent::rebuildToolbar()
{
    for (auto* c : toolbarItems)
        c->setVisible (false);
    toolbarItems.clear();
    for (const auto& id : ui.toolbar)
    {
        juce::Component* c = id == "bypass"      ? (juce::Component*) &bypassChip
                           : id == "mute"        ? (juce::Component*) &muteChip
                           : id == "stop_all"    ? (juce::Component*) &stopAllButton
                           : id == "latency"     ? (juce::Component*) &latencyChip
                           : id == "eq"          ? (juce::Component*) &eqChip
                           : id == "monitor"     ? (juce::Component*) &monitorChip
                                                 : nullptr;
        if (c != nullptr)
        {
            c->setVisible (true);
            toolbarItems.add (c);
        }
    }
    resized();
}

//==============================================================================
void MainComponent::showSettings (SettingsTab tab)
{
    auto panel = std::make_unique<SettingsDialog> (engine, ui, tab == SettingsTab::general   ? SettingsDialog::Tab::general
                                                               : tab == SettingsTab::monitor ? SettingsDialog::Tab::monitor
                                                               : tab == SettingsTab::hotkeys ? SettingsDialog::Tab::hotkeys
                                                                                             : SettingsDialog::Tab::audio);
    panel->onUiChange = [this] (const UiSettings& s) { applyUiSettings (s, true); };
    panel->onDiagnosticsCopied = [this] { toasts.show ("Diagnostics copied to the clipboard.", ToastHost::Kind::success); };
    panel->onCopyFeedbackReport = [this] { copyFeedbackReport(); };
    dialogs.show ("Settings", std::move (panel), { { "Done", PushButton::Kind::primary, {} } });
}

void MainComponent::toggleMonitor()
{
    auto s = engine.getMonitorSettings();
    if (s.device.isEmpty())
    {
        // Nothing to monitor on yet: choose a device first.
        monitorChip.setToggleState (false, juce::dontSendNotification);
        showSettings (SettingsTab::monitor);
        return;
    }
    s.enabled = ! s.enabled;
    engine.setMonitorSettings (s);
    updateMonitorChip();
}

void MainComponent::updateMonitorChip()
{
    const auto& pref = engine.getMonitorSettings();
    const auto st = engine.getMonitorStatus();
    monitorChip.setToggleState (pref.enabled, juce::dontSendNotification);
    const bool problem = pref.enabled && (st.state != MonitorOutput::State::running || st.warnLatency);
    monitorChip.setOnColourRole ((int) (problem ? Role::warning : Role::accent));
    monitorChip.setTooltip ((pref.enabled ? MonitorPanel::describe (st, true)
                                          : juce::String ("Hear yourself on a second device (headphones). "))
                            + " (Ctrl+H; set up in Settings > Monitor)");
}

void MainComponent::setGlobalBypass (bool b)
{
    engine.setBypassed (b);
    bypassChip.setToggleState (b, juce::dontSendNotification);
    voicePanel->setBypassState (b);
    voicePanel->refresh();
    updateTrackContent();
}

void MainComponent::selectVoiceEffect (const juce::String& effectId)
{
    setWorkspace (Workspace::voice, false);
    voicePanel->refresh();
    voicePanel->selectEffect (effectId);
}

void MainComponent::showAbout()
{
    juce::String msg;
    msg << "VoiceChanger " << VC_VERSION_STRING << "\n"
        << "Low-latency voice changer and soundboard\n\n"
        << "Built with " << juce::SystemStats::getJUCEVersion() << ", used under the GNU AGPLv3\n"
        << "Source code: https://github.com/Alik-Green/VoiceChanger\n\n"
        << "Third-party licences are listed in THIRD_PARTY_LICENSES.txt.";
    dialogs.message ("About VoiceChanger", msg);
}

void MainComponent::setPreviewMode (bool p)
{
    preview = p;
    if (preview)
    {
        stopTimer();
        juce::Desktop::getInstance().setGlobalScaleFactor (1.0f);   // screenshots are always at 100 %
        inMeter.setDemoLevels (-14.0f, -15.5f);
        outMeter.setDemoLevels (-9.0f, -10.0f);
        micHeader.meter().setDemoLevels (-14.0f, -15.5f);
        sbHeader.meter().setDemoLevels (-100.0f, -100.0f);
        outHeader.meter().setDemoLevels (-9.0f, -10.0f);
        const auto st = currentStatus();
        updateStatus (st);
        updateTrackContent();
        micContent->device.setItems ({ { st.inputDevice, st.inputDevice },
                                       { "Stereo Mix (Realtek(R) Audio)", "Stereo Mix (Realtek(R) Audio)", {}, true, "not a microphone" } });
        micContent->device.setSelectedId (st.inputDevice);
        updateMicHealth (st);
        updateBanner (st);
        voicePanel->refresh();
        graphView->refresh();
    }
    else
    {
        startTimerHz (30);
    }
}

AudioEngine::Status MainComponent::currentStatus() const
{
    if (! preview)
        return engine.getStatus();
    // Sample values for screenshots only (never shown in a running app).
    AudioEngine::Status s;
    s.deviceOpen = true;
    s.deviceType = "Windows Audio (Low Latency Mode)";
    s.preferredMode = DeviceSettings::autoMode;
    s.inputDevice = "Microphone (USB Audio Device)";
    s.outputDevice = "CABLE Input (VB-Audio Virtual Cable)";
    s.inputChannels = 1;
    s.inputHealth = previewHealth;
    s.sampleRate = 48000.0;
    s.bufferSize = 128;
    s.latency.sampleRate = 48000.0;
    s.latency.inputSamples = 144;
    s.latency.outputSamples = 288;
    s.latency.appSamples = engine.getGraph().getLatencySamples();
    s.cpuLoad = 0.031;
    return s;
}

//==============================================================================
void MainComponent::timerCallback()
{
    const double frameStart = juce::Time::getMillisecondCounterHiRes();
    struct FrameTimer
    {
        AudioEngine& e;
        double t0;
        // UI work only: engine.tick() (saves, device changes) is timed by the engine.
        ~FrameTimer() { e.noteUiFrame (juce::Time::getMillisecondCounterHiRes() - t0 - e.getLastTickMs()); }
    } frameTimer { engine, frameStart };

    engine.tick();
    const auto s = engine.getStatus();
    updateStatus (s);
    logEvents (s);

    for (auto* m : { &inMeter, &outMeter, &micHeader.meter(), &sbHeader.meter(), &outHeader.meter() })
        m->tick();

    if (tickCount % 2 == 0)
    {
        stopAllButton.setEnabled (engine.getSoundboard().isAnyPlaying());
        if (workspace == Workspace::soundboard)
            soundboardPanel->tick();
        if (workspace == Workspace::mixer)
            sbContent->update();
    }

    if (++tickCount % 6 == 0)
    {
        updateTrackContent();
        if (workspace == Workspace::voice)
            voicePanel->tick();
        if (workspace == Workspace::graph)
            graphView->refresh();

        const bool m = engine.isMuted();
        if (m != lastMuted)
        {
            lastMuted = m;
            muteChip.setToggleState (m, juce::dontSendNotification);
            micHeader.muteButton().setToggleState (m, juce::dontSendNotification);
        }
        refreshMicList();
        updateMicHealth (s);
        updateBanner (s);
    }
}

void MainComponent::updateStatus (const AudioEngine::Status& s)
{
    const auto& l = s.latency;
    updateMonitorChip();
    statusDeviceOpen = s.deviceOpen;
    if (s.deviceOpen)
    {
        statusLeft = (s.fallback ? juce::String ("FALLBACK (hover for why)  |  ") : juce::String()) + s.deviceType + "  |  Mic: "
                   + (s.inputDevice.isNotEmpty() ? s.inputDevice + " (" + juce::String (s.inputChannels) + " ch)" : juce::String ("none"))
                   + "  |  " + juce::String ((int) s.sampleRate) + " Hz  |  buffer " + juce::String (s.bufferSize)
                   + "  |  CPU " + juce::String (s.cpuLoad * 100.0, 1) + "%";
        statusLatency = "Latency " + fmtMs (l.totalMs()) + " (" + juce::String (l.totalSamples()) + " smp): in "
                      + fmtMs (l.inputMs()) + " + app " + fmtMs (l.appMs()) + " + out " + fmtMs (l.outputMs());
        latencyChip.setText (fmtMs (l.totalMs()));
        // Monitor share: the second output's own path (drift buffer + its
        // device), shown beside the main path, never added to it.
        const auto mon = engine.getMonitorStatus();
        if (engine.getMonitorSettings().enabled && mon.state == MonitorOutput::State::running)
            statusLatency << "  |  monitor ~" << fmtMs (mon.totalMs);
        latencyChip.setTip ("Total latency: input + app + output. Device values are reported by the driver."
                            + (engine.getMonitorSettings().enabled && mon.state == MonitorOutput::State::running
                                   ? "\nMonitor (your headphones): about " + fmtMs (mon.totalMs) + " from mic to ears (estimate)."
                                   : juce::String()));
    }
    else
    {
        statusLeft = "No audio device open" + (s.message.isNotEmpty() ? ": " + s.message : juce::String());
        statusLatency = {};
        latencyChip.setText ("-- ms");
    }
    {
        const auto pref = s.preferredMode == DeviceSettings::autoMode ? juce::String ("Auto (lowest latency)") : s.preferredMode;
        statusTooltip = statusLeft + "\n" + (statusLatency.isNotEmpty() ? statusLatency + " (in/out reported by the driver)\n\n" : juce::String ("\n"))
                        + "Preferred: " + pref + ", "
                        + (s.preferredRate <= 0.0 ? juce::String ("Auto rate") : juce::String ((int) s.preferredRate) + " Hz") + "\n"
                        + (s.deviceOpen ? "Actual: " + s.deviceType + ", " + juce::String ((int) s.sampleRate) + " Hz, buffer "
                                              + juce::String (s.bufferSize)
                                        : juce::String ("Actual: no device open"));
        if (s.fallback)
            statusTooltip << "\n\nFallback (this session only; your preference is retried on every launch and device change):\n"
                          << s.fallbackReason;
        statusTooltip << "\n\nDetails: Settings > Audio > Why this latency?";
        statusFallback = s.fallback;
    }
    statusTierZero = l.appSamples == 0;
    statusTier = statusTierZero ? "Zero app latency" : "+" + fmtMs (l.appMs()) + " from effect";
    statusDropouts = "Dropouts: " + juce::String (s.xruns) + (s.xrunsSupported ? "" : " (estimated)");
    statusDropoutsBad = s.xrunsRecently;
    const bool overloaded = s.overload == OverloadPolicy::State::overloaded;
    // Dropouts / overload: offer a larger buffer right here (one click + confirm).
    offerBufferSize = (s.xrunsRecently || overloaded) && s.deviceOpen ? engine.getLargerBufferSize() : 0;
    if (s.xrunsRecently || overloaded)
    {
        statusDropouts << (overloaded && ! s.xrunsRecently ? " - CPU overloaded" : "");
        statusDropouts << (offerBufferSize > 0 ? " - use a larger buffer..." : " - increase buffer size");
        statusDropoutsBad = true;
    }

    // Output row latency card
    juce::String monitorLine;
    if (const auto mon = engine.getMonitorStatus(); engine.getMonitorSettings().enabled && mon.state == MonitorOutput::State::running)
        monitorLine = "\nMonitor (headphones): about " + fmtMs (mon.totalMs) + " mic-to-ears (estimate)"
                      + (mon.warnLatency ? juce::String (", above 30 ms") : juce::String()) + ".";
    outContent->latencyValue.setText (s.deviceOpen ? fmtMs (l.totalMs()) : "--");
    outContent->latencyDetail.setText (
        s.deviceOpen ? "Input " + fmtMs (l.inputMs()) + " (" + juce::String (l.inputSamples) + ")   App " + fmtMs (l.appMs())
                           + " (" + juce::String (l.appSamples) + ")   Output " + fmtMs (l.outputMs()) + " ("
                           + juce::String (l.outputSamples) + ")\nTotal " + juce::String (l.totalSamples())
                           + " samples. Device values reported by the driver." + monitorLine
                     : "No audio device open. Open Settings > Audio to choose devices.");
    outContent->tier.setText (statusTier);
    outContent->tier.setColourRole (statusTierZero ? (int) Role::success : (int) Role::warning);

    repaint (0, getHeight() - metrics().statusBarHeight, getWidth(), metrics().statusBarHeight);
}

void MainComponent::updateTrackContent()
{
    micContent->voice.setBody (voiceSummary (engine));
    if (auto lim = engine.getGraph().getNode (chain::limiter))
        outContent->limiter.setBody (lim->getParameter ("enabled") >= 0.5f
                                         ? "Ceiling " + juce::String (lim->getParameter ("ceiling_db"), 1) + " dBFS. No lookahead: zero latency."
                                         : "Off.");
    bool anyEq = false, eqOn = false;
    for (const auto& f : engine.getAdjustableNodes())
        if (f.type == "eq")
        {
            anyEq = true;
            eqOn = eqOn || ! f.bypassed;
        }
    eqChip.setEnabled (anyEq);
    eqChip.setToggleState (anyEq && eqOn, juce::dontSendNotification);
}

//==============================================================================
void MainComponent::refreshMicList()
{
    if (preview)
        return;
    auto& dm = engine.getDeviceManager();
    auto* type = dm.getCurrentDeviceTypeObject();
    const auto current = engine.getChosenDevices().inputDevice;   // not JUCE's (cleared on failure)
    const auto names = type != nullptr ? type->getDeviceNames (true) : juce::StringArray();
    const auto key = dm.getCurrentAudioDeviceType() + "|" + current + "|" + names.joinIntoString ("|");
    if (key == micListKey)
        return;
    micListKey = key;

    std::vector<DropdownItem> items;
    for (const auto& name : names)
        items.push_back ({ name, name, {}, true,
                           DeviceModePolicy::looksLikeLoopbackInput (name.toStdString()) ? "not a microphone" : "" });
    micContent->device.setItems (items);
    micContent->device.setSelectedId (current);
}

void MainComponent::updateMicHealth (const AudioEngine::Status& s)
{
    const bool loopback = DeviceModePolicy::looksLikeLoopbackInput (s.inputDevice.toStdString());
    const auto advice = InputHealth::advise (s.inputHealth, loopback);
    juce::String text = advice.title;
    int role = advice.isProblem ? (int) Role::danger : (int) Role::textSecondary;
    if (s.inputHealth == InputHealth::State::ok)
    {
        text = "Receiving signal (" + juce::String (s.inputChannels) + (s.inputChannels == 1 ? " channel)" : " channels)");
        role = (int) Role::success;
    }
    if (engine.isMuted())
    {
        text = (engine.wasAutoMutedForFeedback() ? "Muted to prevent feedback. " : "Muted. ") + text;
        role = (int) Role::warning;
    }
    else if (engine.isPushToTalk() && ! engine.isMicGateOpen())
    {
        text = "Push to talk: hold the key to send your voice. " + text;
        role = (int) Role::textSecondary;
    }
    micContent->health.setText (text);
    micContent->health.setColourRole (role);
}

void MainComponent::updateBanner (const AudioEngine::Status& s)
{
    auto reason = BannerReason::none;
    const bool loopback = DeviceModePolicy::looksLikeLoopbackInput (s.inputDevice.toStdString());
    const auto advice = InputHealth::advise (s.inputHealth, loopback);
    const auto& graphProblem = engine.getGraphProblem();
    if (graphProblem.isNotEmpty() && graphProblem != dismissedGraphProblem)
        reason = BannerReason::graph;   // the mic is disconnected: the most important thing to know
    else if (advice.isProblem && s.inputHealth != dismissedHealth)
        reason = BannerReason::health;
    else if (engine.wasAutoMutedForFeedback() && engine.isMuted() && ! feedbackDismissed)
        reason = BannerReason::feedback;
    if (! advice.isProblem)
        dismissedHealth = InputHealth::State::unknown;   // a new problem later shows again

    const auto key = (int) reason * 16 + (int) s.inputHealth + (reason == BannerReason::graph ? graphProblem.hashCode() * 64 : 0);
    if (reason == bannerReason && (reason == BannerReason::none || banner.getProperties()["key"] == juce::var (key)))
        return;
    bannerReason = reason;
    banner.getProperties().set ("key", key);

    if (reason == BannerReason::graph)
        banner.show (Banner::Kind::error,
                     graphProblem,
                     "Choose a voice", [this] { setWorkspace (Workspace::voice); }, "Copy diagnostics", [this] { copyDiagnostics(); });
    else if (reason == BannerReason::health)
        banner.show (Banner::Kind::error, juce::String (advice.title) + ". " + advice.detail,
                     "Audio settings", [this] { showSettings (SettingsTab::audio); }, "Copy diagnostics", [this] { copyDiagnostics(); });
    else if (reason == BannerReason::feedback)
        banner.show (Banner::Kind::warning,
                     "No virtual cable found, so the output is probably your speakers: the mic was muted to avoid "
                     "feedback. Choose an output in Settings > Audio, or unmute if you're using headphones.",
                     "Unmute", [this] { engine.setMuted (false); }, "Audio settings", [this] { showSettings (SettingsTab::audio); });
    banner.setVisible (reason != BannerReason::none);
    resized();
}

void MainComponent::setPreviewInputHealth (InputHealth::State s)
{
    previewHealth = s;
    if (preview)
        setPreviewMode (true);
}

void MainComponent::setWindowState (const juce::String& state)
{
    if (preview || state == ui.windowState)
        return;
    ui.windowState = state;
    engine.setUiSettings (ui);
}

void MainComponent::logEvents (const AudioEngine::Status& s)
{
    const auto now = juce::Time::getCurrentTime().toString (false, true, true, true).toStdString();
    if (s.message.isNotEmpty() && s.message != loggedMessage)
    {
        const bool bad = ! s.deviceOpen || s.message.containsIgnoreCase ("fail") || s.message.containsIgnoreCase ("error")
                         || s.message.containsIgnoreCase ("dropout") || s.message.containsIgnoreCase ("no audio");
        events.add (bad ? (s.deviceOpen ? EventLog::Level::warning : EventLog::Level::error) : EventLog::Level::info,
                    s.message.toStdString(), now);
    }
    loggedMessage = s.message;
    if (s.fallback && s.fallbackReason != loggedFallback)
        events.add (EventLog::Level::warning, ("Fallback: " + s.fallbackReason).toStdString(), now);
    loggedFallback = s.fallback ? s.fallbackReason : juce::String();
    if (s.xruns > loggedXruns)
        events.add (EventLog::Level::warning, "Dropouts at buffer " + std::to_string (s.bufferSize) + " samples", now);
    loggedXruns = s.xruns;
    if (s.inputHealth != loggedHealth)
    {
        const auto advice = InputHealth::advise (s.inputHealth, DeviceModePolicy::looksLikeLoopbackInput (s.inputDevice.toStdString()));
        if (advice.isProblem)
            events.add (EventLog::Level::error, std::string ("Input: ") + advice.title, now);
        loggedHealth = s.inputHealth;
    }
}

juce::String MainComponent::buildFeedbackReport() const
{
    juce::String r;
    r << "=== VoiceChanger feedback report ===\n"
      << "App: VoiceChanger " << VC_VERSION_STRING << "\n"
      << "Windows: " << juce::SystemStats::getOperatingSystemName() << (juce::SystemStats::isOperatingSystem64Bit() ? " (64-bit)" : "")
      << "\nCPU: " << juce::SystemStats::getCpuModel() << ", " << juce::SystemStats::getNumCpus() << " threads\n"
      << "Display scale: " << juce::String (juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr
                                                 ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->scale * 100.0
                                                 : 100.0, 0)
      << "% (Windows), UI size " << juce::String (juce::roundToInt (ui.uiScale * 100.0)) << "%\n\n";

    r << "--- Settings summary ---\n";
    const auto& d = engine.getChosenDevices();
    r << "Audio preference: mode " << d.mode << ", rate "
      << (d.isAutoRate() ? "Auto (max " + juce::String ((int) d.maxAutoRate) + " Hz)" : juce::String ((int) d.sampleRate) + " Hz")
      << ", buffer " << (d.autoBufferSize ? juce::String ("auto") : juce::String (d.bufferSize)) << "\n"
      << "Bypass " << (engine.isBypassed() ? "on" : "off") << ", mic mute " << (engine.isMuted() ? "on" : "off") << "\n"
      << (engine.isCustomGraph() ? "Voice (custom graph, " + juce::String ((int) engine.getGraphSnapshot().nodes.size()) + " nodes): "
                                 : juce::String ("Voice effects: "));
    const auto fx = engine.getAdjustableNodes();
    if (fx.empty())
        r << "none";
    for (size_t i = 0; i < fx.size(); ++i)
    {
        r << (i > 0 ? " > " : "") << fx[i].type << (fx[i].bypassed ? " (off)" : "");
        if (fx[i].type == "pitch_shift")
            if (auto it = fx[i].params.find ("mode"); it != fx[i].params.end())
                r << " [mode " << juce::String (juce::roundToInt (it->second)) << "]";
    }
    r << "\nUI: theme " << ui.themeMode << ", accent " << ui.accent << ", workspace " << ui.workspace << ", toolbar "
      << ui.toolbar.joinIntoString (",") << "\n\n";

    r << "--- Recent warnings and errors (newest last) ---\n";
    const auto recent = events.recent();
    if (recent.empty())
        r << "none this session\n";
    for (const auto& e : recent)
        r << e.time << "  " << EventLog::levelName (e.level) << "  " << e.text
          << (e.repeats > 1 ? "  (x" + juce::String (e.repeats) + ")" : juce::String()) << "\n";

    r << "\n--- Diagnostics ---\n" << engine.getDiagnostics() << "\n=== end of report ===\n";

    PersonalInfo p;
    p.homePath = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName().toStdString();
    p.userName = juce::SystemStats::getLogonName().toStdString();
    p.fullName = juce::SystemStats::getFullUserName().toStdString();
    p.computerName = juce::SystemStats::getComputerName().toStdString();
    return juce::String (redactPersonal (r.toStdString(), p));
}

void MainComponent::copyFeedbackReport()
{
    juce::SystemClipboard::copyTextToClipboard (buildFeedbackReport());
    toasts.show ("Feedback report copied (no personal paths or names). Paste it into a GitHub issue or chat.",
                 ToastHost::Kind::success);
}

void MainComponent::copyDiagnostics()
{
    juce::SystemClipboard::copyTextToClipboard (engine.getDiagnostics());
    toasts.show ("Diagnostics copied. Paste them into a GitHub issue or chat.", ToastHost::Kind::success);
}

void MainComponent::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    const auto& m = t.m();
    const int topBarHeight = m.topBarHeight, statusBarHeight = m.statusBarHeight;
    const int divider = juce::roundToInt (m.divider);
    g.fillAll (col (Role::window));

    // Top bar
    auto top = getLocalBounds().removeFromTop (topBarHeight);
    g.setColour (col (Role::panel));
    g.fillRect (top);
    g.setColour (col (Role::divider));
    g.fillRect (top.removeFromBottom (divider));
    auto brand = top.reduced (m.space4, 0).removeFromLeft (m.brandWidth);
    auto mark = brand.removeFromLeft (m.iconButton).toFloat().withSizeKeepingCentre (m.iconLarge, m.iconLarge);
    g.setColour (col (Role::accent));
    g.fillRoundedRectangle (mark, m.radiusControl);
    drawIcon (g, Icon::waveform, mark.reduced (m.iconLarge * 0.2f), col (Role::accentText));
    brand.removeFromLeft (m.space3);
    g.setColour (col (Role::text));
    g.setFont (t.title());
    g.drawText ("VoiceChanger", brand, juce::Justification::centredLeft);

    // Master strip
    auto strip = getLocalBounds().withTrimmedTop (topBarHeight).withTrimmedBottom (statusBarHeight).removeFromRight (m.sideStripWidth);
    g.setColour (col (Role::panel));
    g.fillRect (strip);
    g.setColour (col (Role::divider));
    g.fillRect (strip.getX(), strip.getY(), divider, strip.getHeight());
    g.setColour (col (Role::textSecondary));
    g.setFont (t.small (true));
    g.drawText ("MASTER", strip.withHeight (m.rowHeight + m.space2), juce::Justification::centred);
    g.setFont (t.small());
    const int outBarCentre = outMeter.getX() + (outMeter.getWidth() - Meter::scaleWidth) / 2;
    const auto labelBox = juce::Rectangle<int> (m.space6 + m.space2, m.captionHeight);
    g.drawText ("IN", labelBox.withCentre ({ inMeter.getBounds().getCentreX(), inMeter.getBottom() + m.space3 }),
                juce::Justification::centred);
    g.drawText ("OUT", labelBox.withCentre ({ outBarCentre, outMeter.getBottom() + m.space3 }), juce::Justification::centred);

    // Status bar
    auto status = getLocalBounds().removeFromBottom (statusBarHeight);
    g.setColour (col (Role::panel));
    g.fillRect (status);
    g.setColour (col (Role::divider));
    g.fillRect (status.removeFromTop (divider));
    status.reduce (m.space4, 0);
    g.setFont (t.small());

    const float dot = (float) m.space2;
    g.setColour (! statusDeviceOpen ? col (Role::danger) : statusFallback ? col (Role::warning) : col (Role::success));
    g.fillEllipse (status.removeFromLeft (m.space2).toFloat().withSizeKeepingCentre (dot, dot));
    status.removeFromLeft (m.space2);

    juce::GlyphArrangement ga;
    auto textWidth = [&] (const juce::String& s)
    {
        ga.clear();
        ga.addLineOfText (t.small(), s, 0.0f, 0.0f);
        return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 4;
    };

    // Priority layout: dropouts, the tier pill and the latency text are always
    // shown in full; the device summary on the left gets what is left and is
    // elided (the full text is in the status bar's tooltip).
    auto dropRect = status.removeFromRight (textWidth (statusDropouts));
    statusDropRect = dropRect;
    g.setColour (statusDropoutsBad ? col (Role::danger) : col (Role::textSecondary));
    g.drawText (statusDropouts, dropRect, juce::Justification::centredRight);
    if (offerBufferSize > 0)   // underline: it's a link
        g.fillRect (dropRect.getRight() - textWidth (statusDropouts) + 2, dropRect.getCentreY() + (int) (t.small().getHeight() * 0.5f) + 1,
                    textWidth (statusDropouts) - 4, 1);
    status.removeFromRight (m.space4);

    const int tierW = textWidth (statusTier) + m.space4;
    const float pillH = (float) (m.statusBarHeight - m.space3);
    auto tierRect = status.removeFromRight (tierW).toFloat().withSizeKeepingCentre ((float) tierW, pillH);
    const auto tierCol = statusTierZero ? col (Role::success) : col (Role::warning);
    g.setColour (tierCol.withAlpha (0.16f));
    g.fillRoundedRectangle (tierRect, pillH * 0.5f);
    g.setColour (tierCol);
    g.drawText (statusTier, tierRect, juce::Justification::centred);
    status.removeFromRight (m.space4);

    const int latencyW = juce::jmin (textWidth (statusLatency), status.getWidth());
    g.setColour (col (Role::text));
    g.drawText (statusLatency, status.removeFromRight (latencyW), juce::Justification::centredRight, true);
    status.removeFromRight (m.space4);
    g.setColour (col (Role::textSecondary));
    if (status.getWidth() > m.space6)
        g.drawText (statusLeft, status, juce::Justification::centredLeft, true);
}

juce::String MainComponent::getTooltip()
{
    return getMouseXYRelative().y >= getHeight() - metrics().statusBarHeight ? statusTooltip : juce::String();
}

void MainComponent::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    toasts.setBounds (r.withTrimmedBottom (m.statusBarHeight));
    dialogs.setBounds (r);

    // Top bar
    auto top = r.removeFromTop (m.topBarHeight).reduced (m.space3, (m.topBarHeight - m.inputHeight - 2) / 2);
    top.removeFromLeft (m.brandWidth + m.space4);
    aboutButton.setBounds (top.removeFromRight (top.getHeight()));
    top.removeFromRight (m.space1);
    settingsButton.setBounds (top.removeFromRight (top.getHeight()));
    top.removeFromRight (m.space3);
    // Workspace switcher keeps at least its icons-only width; toolbar items that
    // still don't fit are hidden until the window is wider.
    const int wsMin = workspaces.getMinimumWidth();
    for (int i = toolbarItems.size(); --i >= 0;)
    {
        auto* c = toolbarItems[i];
        int w = m.chipWidth;
        if (auto* chip = dynamic_cast<ToggleChip*> (c)) w = chip->getIdealWidth();
        else if (auto* pb = dynamic_cast<PushButton*> (c)) w = pb->getIdealWidth();
        const bool fits = top.getWidth() - w - m.space2 >= wsMin;
        c->setVisible (fits);
        if (! fits)
            continue;
        c->setBounds (top.removeFromRight (w));
        top.removeFromRight (m.space2);
    }
    workspaces.setBounds (top.removeFromLeft (juce::jmin (top.getWidth(), workspaces.getIdealWidth())));

    r.removeFromBottom (m.statusBarHeight);

    // Master strip: IN and OUT meters (+ scale) centred in the strip.
    {
        auto strip = r.removeFromRight (m.sideStripWidth)
                         .withTrimmedTop (m.rowHeight + m.space2)
                         .withTrimmedBottom (m.space5 + m.space1);
        const int metersW = m.meterWidth * 2 + m.space3 + Meter::scaleWidth;
        strip = strip.withSizeKeepingCentre (metersW, strip.getHeight());
        inMeter.setBounds (strip.removeFromLeft (m.meterWidth).withTrimmedBottom (m.space2));   // match the OUT meter's label inset
        strip.removeFromLeft (m.space3);
        outMeter.setBounds (strip.removeFromLeft (m.meterWidth + Meter::scaleWidth));
    }

    auto content = r.reduced (m.space3);
    if (banner.isVisible())
    {
        banner.setBounds (content.removeFromTop (m.bannerHeight));
        content.removeFromTop (m.space2);
    }
    for (auto* page : { &mixerPage, &voicePage, &soundboardPage, &graphPage })
        page->setBounds (content);

    // Simple
    {
        // Rows share the height (between the min and max row tokens).
        auto p = mixerPage.getLocalBounds();
        const int rowH = juce::jlimit (m.trackRowMin, m.trackRowMax, p.getHeight() / 3);
        micRow->setBounds (p.removeFromTop (rowH));
        sbRow->setBounds (p.removeFromTop (rowH));
        outRow->setBounds (p.removeFromTop (rowH));
    }
    // Voice
    voicePanel->setBounds (voicePage.getLocalBounds());
    // Soundboard
    soundboardPanel->setBounds (soundboardPage.getLocalBounds());
    graphView->setBounds (graphPage.getLocalBounds());
}

//==============================================================================
void MainComponent::parentHierarchyChanged()
{
    // Keys bubble up from the focused child; with nothing focused, take focus
    // here so the in-app shortcuts work right after launch.
    setWantsKeyboardFocus (true);
    if (isShowing() && ! preview)
        juce::MessageManager::callAsync (
            [safe = juce::Component::SafePointer<MainComponent> (this)]
            {
                if (safe != nullptr && safe->isShowing() && juce::Component::getCurrentlyFocusedComponent() == nullptr)
                    safe->grabKeyboardFocus();
            });
}

bool MainComponent::keyPressed (const juce::KeyPress& k)
{
    if (dialogs.isOpen())
        return false;
    const auto mods = k.getModifiers();
    const int code = k.getKeyCode();

    if (mods.isCommandDown() && ! mods.isShiftDown() && ! mods.isAltDown())
    {
        if (code >= '1' && code <= '4')
        {
            setWorkspace ((Workspace) (code - '1'));
            return true;
        }
        if (code == 'B' || code == 'b')
        {
            setGlobalBypass (! engine.isBypassed());
            return true;
        }
        if (code == 'M' || code == 'm')
        {
            engine.setMuted (! engine.isMuted());
            return true;
        }
        if (code == 'S' || code == 's')
        {
            if (workspace != Workspace::graph)   // the graph editor saves in place
                setWorkspace (Workspace::voice);
            voicePanel->saveToLibrary();
            return true;
        }
        if (code == ',')
        {
            showSettings();
            return true;
        }
        if (code == 'H' || code == 'h')
        {
            toggleMonitor();
            return true;
        }
        return false;
    }
    if (code == juce::KeyPress::F1Key)
    {
        showShortcuts();
        return true;
    }
    if (code == juce::KeyPress::escapeKey)
    {
        engine.getSoundboard().stopAll();
        return true;
    }
    if (! mods.isAnyModifierKeyDown() && code >= '0' && code <= '9')
    {
        soundboardPanel->triggerPad (code == '0' ? 9 : code - '1');
        return true;
    }
    return false;
}

void MainComponent::showShortcuts()
{
    class List final : public juce::Component
    {
    public:
        List()
        {
            const auto& m = metrics();
            setSize (m.dialogMinWidth + m.space6 * 3, (int) inAppShortcuts().size() * (m.rowHeight + m.space1) + m.captionHeight * 4);
        }
        void paint (juce::Graphics& g) override
        {
            const auto& m = metrics();
            int y = 0;
            for (const auto& s : inAppShortcuts())
            {
                auto row = juce::Rectangle<int> (0, y, getWidth(), m.rowHeight);
                auto keys = row.removeFromLeft (m.labelColumn + m.space5);
                g.setColour (col (Role::raised));
                g.fillRoundedRectangle (keys.reduced (0, m.space0).toFloat(), m.radiusControl);
                g.setColour (col (Role::text));
                g.setFont (Theme::get().mono());
                g.drawText (s.keys, keys.reduced (m.space2, 0), juce::Justification::centredLeft);
                g.setFont (Theme::get().body());
                g.drawText (s.action, row.withTrimmedLeft (m.space3), juce::Justification::centredLeft);
                y += m.rowHeight + m.space1;
            }
            g.setColour (col (Role::textSecondary));
            g.setFont (Theme::get().small());
            g.drawFittedText ("These work while the VoiceChanger window has focus. For keys that also work in games and "
                              "other apps, set up global hotkeys in Settings > Hotkeys.",
                              juce::Rectangle<int> (0, y + m.space2, getWidth(), m.captionHeight * 3), juce::Justification::topLeft, 3, 1.0f);
        }
    };
    dialogs.show ("Keyboard shortcuts", std::make_unique<List>(), { { "Close", PushButton::Kind::primary, {} } });
}

} // namespace vc::ui
