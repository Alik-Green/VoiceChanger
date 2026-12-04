#include "MainComponent.h"

#include "core/DeviceModePolicy.h"
#include "core/Redact.h"
#include "nodes/ParametricEqNode.h"
#include "ui/panels/DevicePanel.h"
#include "graph/VoiceChain.h"
#include "ui/panels/GraphEditor.h"
#include "ui/panels/MixerPanel.h"
#include "ui/panels/MonitorPanel.h"
#include "ui/panels/SoundboardPanel.h"
#include "ui/Shortcuts.h"
#include "ui/panels/SettingsDialog.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/theme/Theme.h"
#include "version.h"

namespace vc::ui {

namespace {

juce::String fmtMs (double ms) { return juce::String (ms, 2) + " ms"; }

} // namespace

//==============================================================================
MainComponent::MainComponent (AudioEngine& e)
    : engine (e)
{
    setOpaque (true);
    ui = engine.getUiSettings();
    ui.toolbar = sanitiseToolbar (ui.toolbar);

    // --- Top bar ---------------------------------------------------------
    workspaces.setIcons ({ Icon::layers, Icon::grid, Icon::graph });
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
        graphView->refresh();
        updateTrackContent();
    };
    monitorChip.onClick = [this] { toggleMonitor(); };
    powerChip.setOnColourRole ((int) Role::success);
    powerChip.setTitle ("VoiceChanger on / off");
    powerChip.onClick = [this]
    {
        engine.setRunApps (powerChip.getToggleState());
        syncPowerChip();
    };
    addAndMakeVisible (powerChip);
    syncPowerChip();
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

    // --- Mixer workspace: a row per channel (D35) ---------------------------
    mixerPanel = std::make_unique<MixerPanel> (engine, dialogs);
    mixerPage.addAndMakeVisible (*mixerPanel);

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
    graphView->onGraphChanged = [this] { updateTrackContent(); };
    mixerPanel->onOpenGraph = [this] { setWorkspace (Workspace::graph); };
    mixerPanel->onGraphChanged = [this]
    {
        graphView->refresh();
        updateTrackContent();
    };
    graphPage.addAndMakeVisible (*graphView);

    for (auto* page : { &mixerPage, &soundboardPage, &graphPage })
        addChildComponent (page);

    // --- Overlays (topmost) -----------------------------------------------
    addAndMakeVisible (toasts);
    addChildComponent (dialogs);

    Theme::get().addChangeListener (this);
    applyUiSettings (ui, false);
    setWorkspace (workspaceFromId (ui.workspace), false);

    lastMuted = engine.isMuted();
    muteChip.setToggleState (lastMuted, juce::dontSendNotification);
    bypassChip.setToggleState (engine.isBypassed(), juce::dontSendNotification);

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
        }
        else if (a == "monitor")
            updateMonitorChip();
        else if (a == "voice" || a == "next_voice" || a == "prev_voice")
        {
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
            graphView->refresh();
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
        case Workspace::soundboard: return "soundboard";
        case Workspace::graph: return "graph";
        case Workspace::mixer: break;
    }
    return "mixer";
}

MainComponent::Workspace MainComponent::workspaceFromId (const juce::String& id)
{
    if (id == "soundboard") return Workspace::soundboard;
    if (id == "graph") return Workspace::graph;
    return Workspace::mixer;
}

void MainComponent::setWorkspace (Workspace w, bool persist)
{
    workspace = w;
    workspaces.setSelectedIndex ((int) w, juce::dontSendNotification);
    mixerPage.setVisible (w == Workspace::mixer);
    soundboardPage.setVisible (w == Workspace::soundboard);
    graphPage.setVisible (w == Workspace::graph);
    if (w == Workspace::graph)
        graphView->refresh();
    if (w == Workspace::soundboard)
        soundboardPanel->tick();
    if (w == Workspace::mixer)
        mixerPanel->tick (currentStatus());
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

void MainComponent::syncPowerChip()
{
    const bool on = engine.isRunApps();
    powerChip.setToggleState (on, juce::dontSendNotification);
    powerChip.setButtonText (on ? "VoiceChanger ON" : "VoiceChanger OFF");
    powerChip.setTooltip (on ? "ON: every app plays through VoiceChanger's main graph. Click to turn off (apps play normally through Windows)."
                             : "OFF: apps play normally through Windows; nothing is sent to your headphones (the virtual mic keeps working). Click to turn on.");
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
    graphView->refresh();
    updateTrackContent();
}

void MainComponent::selectVoiceEffect (const juce::String& effectId)
{
    // The Voice view is gone (v0.6): effects are nodes of the main graph's
    // Voice subgraph (D38).
    setWorkspace (Workspace::graph, false);
    graphView->refresh();
    if (graphView->getDocument().view().findNode (effectId.toStdString()) == nullptr)
        graphView->openVoice();
    graphView->selectNode (effectId.toStdString());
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
        const auto st = currentStatus();
        updateStatus (st);
        updateTrackContent();
        updateBanner (st);
        mixerPanel->setPreview (vmic::find ({}));
        mixerPanel->tick (st);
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

    for (auto* m : { &inMeter, &outMeter })
        m->tick();
    if (workspace == Workspace::mixer)
        mixerPanel->tick (s);   // meters at 30 fps; rebuilds only on changes

    if (tickCount % 2 == 0)
    {
        if (powerChip.getToggleState() != engine.isRunApps())
            syncPowerChip();   // changed in the Mixer or the tray
        stopAllButton.setEnabled (engine.getSoundboard().isAnyPlaying());
        if (workspace == Workspace::soundboard)
            soundboardPanel->tick();
    }

    if (++tickCount % 6 == 0)
    {
        updateTrackContent();
        if (workspace == Workspace::graph)
            graphView->refresh();

        const bool m = engine.isMuted();
        if (m != lastMuted)
        {
            lastMuted = m;
            muteChip.setToggleState (m, juce::dontSendNotification);
        }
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

    repaint (0, getHeight() - metrics().statusBarHeight, getWidth(), metrics().statusBarHeight);
}

void MainComponent::updateTrackContent()
{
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
                     "Edit the graph", [this] { setWorkspace (Workspace::graph); }, "Copy diagnostics", [this] { copyDiagnostics(); });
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
      << "Main graph: " << (int) engine.getGraphSnapshot().nodes.size() << " nodes, voice \"" << engine.getVoiceName() << "\", effects: ";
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
    // still don't fit are hidden until the window is wider. The VoiceChanger
    // switch always stays.
    const int wsMin = workspaces.getMinimumWidth();
    powerChip.setBounds (top.removeFromRight (powerChip.getIdealWidth()));
    top.removeFromRight (m.space2);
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
    for (auto* page : { &mixerPage, &soundboardPage, &graphPage })
        page->setBounds (content);

    mixerPanel->setBounds (mixerPage.getLocalBounds());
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
        if (code >= '1' && code <= '3')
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
            // The main graph is saved automatically (D38); Ctrl+S saves at once and says so.
            graphView->saveNow();
            toasts.show ("Saved (changes are saved automatically)", ToastHost::Kind::info);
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
