#include "MainComponent.h"

#include "core/DeviceModePolicy.h"
#include "nodes/ParametricEqNode.h"
#include "ui/panels/DevicePanel.h"
#include "ui/panels/EqPanel.h"
#include "ui/panels/GraphView.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/theme/Theme.h"
#include "version.h"

namespace vc::ui {

namespace {

constexpr int topBarHeight = 52;
constexpr int statusBarHeight = 30;
constexpr int masterStripWidth = 120;

juce::String fmtMs (double ms) { return juce::String (ms, 2) + " ms"; }

// Track colours are content colours (like clip colours), not UI chrome: fixed hues.
const juce::Colour micHue (0xFF8B7CF6), sbHue (0xFFF59E5B), outHue (0xFF4FC3C9);

int countEnabledBands (const std::shared_ptr<ParametricEqNode>& eq)
{
    if (eq == nullptr)
        return 0;
    int n = 0;
    for (int b = 0; b < ParametricEqNode::numBands; ++b)
        if (eq->getParameter (std::string (ParametricEqNode::bandPrefix (b)) + "_on") >= 0.5f)
            ++n;
    return n;
}

juce::String eqSummary (const std::shared_ptr<ParametricEqNode>& eq)
{
    if (eq == nullptr)
        return "Unavailable";
    const int n = countEnabledBands (eq);
    if (eq->isBypassed())
        return "Bypassed. Click to edit.";
    if (n == 0)
        return "Flat (all bands off). Skipped: bit-exact. Click to edit.";
    return juce::String (n) + (n == 1 ? " band" : " bands") + " on. Zero latency. Click to edit.";
}

} // namespace

//==============================================================================
class MainComponent::MicContent final : public juce::Component
{
public:
    MicContent()
    {
        addAndMakeVisible (voice);
        addAndMakeVisible (eq);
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
        auto r = getLocalBounds();
        deviceArea = r.removeFromLeft (juce::jlimit (220, 320, r.getWidth() * 36 / 100));
        auto d = deviceArea.reduced (10, 6);
        deviceTitle.setBounds (d.removeFromTop (18));
        d.removeFromTop (2);
        device.setBounds (d.removeFromTop (30));
        d.removeFromTop (4);
        health.setBounds (d);
        r.removeFromLeft (metrics().space2);
        voice.setBounds (r.removeFromLeft (r.getWidth() * 55 / 100));
        r.removeFromLeft (metrics().space2);
        eq.setBounds (r);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (onOpen && e.mouseWasClicked() && ! deviceArea.contains (e.getPosition()))
            onOpen();
    }
    ClipBlock voice { "Voice effect", micHue }, eq { "Input EQ", micHue.withRotatedHue (0.08f) };
    TextLabel deviceTitle { "INPUT DEVICE", TextLabel::Style::caps }, health { {}, TextLabel::Style::small };
    Dropdown device;
    juce::Rectangle<int> deviceArea;
    std::function<void()> onOpen;
};

class MainComponent::SoundboardContent final : public juce::Component
{
public:
    SoundboardContent()
    {
        placeholder.setBody ("Pads, hotkeys and drag-and-drop arrive in Phase 5. The soundboard mixes in with zero added mic latency.");
        placeholder.setDashed (true);
        addAndMakeVisible (placeholder);
        for (int i = 0; i < 3; ++i)
        {
            auto* c = clips.add (new ClipBlock ({}, sbHue.withRotatedHue ((float) i * 0.07f)));
            c->setWaveformSeed (11 + i * 7);
            c->setAlpha (0.35f);
            addAndMakeVisible (c);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds();
        placeholder.setBounds (r.removeFromLeft (r.getWidth() * 55 / 100));
        for (auto* c : clips)
        {
            r.removeFromLeft (metrics().space2);
            c->setBounds (r.removeFromLeft ((r.getWidth() - metrics().space2 * (clips.size() - 1 - clips.indexOf (c)))
                                            / (clips.size() - clips.indexOf (c))));
        }
    }
    ClipBlock placeholder { "Soundboard", sbHue };
    juce::OwnedArray<ClipBlock> clips;
};

class MainComponent::OutputContent final : public juce::Component
{
public:
    OutputContent()
    {
        addAndMakeVisible (eq);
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
        auto r = getLocalBounds();
        latencyArea = r.removeFromRight (juce::jmin (380, r.getWidth() / 2));
        auto la = latencyArea.reduced (12, 6);
        auto top = la.removeFromTop (22);
        latencyTitle.setBounds (top.removeFromLeft (top.getWidth() / 2));
        tier.setBounds (top);
        latencyValue.setBounds (la.removeFromTop (30));
        latencyDetail.setBounds (la);
        r.removeFromRight (metrics().space2);
        eq.setBounds (r.removeFromLeft (r.getWidth() / 2));
        r.removeFromLeft (metrics().space2);
        limiter.setBounds (r);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (onOpenEq && e.mouseWasClicked() && eq.getBounds().contains (e.getPosition()))
            onOpenEq();
    }
    ClipBlock eq { "Output EQ", outHue }, limiter { "Limiter", outHue.withRotatedHue (0.06f) };
    TextLabel latencyTitle { "LATENCY", TextLabel::Style::caps }, latencyValue { {}, TextLabel::Style::display },
        latencyDetail { {}, TextLabel::Style::small }, tier { {}, TextLabel::Style::small };
    juce::Rectangle<int> latencyArea;
    std::function<void()> onOpenEq;
};

//==============================================================================
MainComponent::MainComponent (AudioEngine& e)
    : engine (e),
      micHeader ("Microphone", Icon::mic, micHue),
      sbHeader ("Soundboard", Icon::grid, sbHue),
      outHeader ("Output", Icon::speaker, outHue)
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

    audioSetupButton.onClick = [this] { showAudioSetup(); };
    bypassChip.setTooltip ("Skip the voice effect: clean, zero-latency path. (The effect arrives in Phase 4.)");
    bypassChip.setOnColourRole ((int) Role::warning);
    bypassChip.onClick = [this]
    {
        engine.setBypassed (bypassChip.getToggleState());
        effectBypass.setToggleState (bypassChip.getToggleState(), juce::dontSendNotification);
    };
    muteChip.setTooltip ("Mute the microphone (the soundboard still plays).");
    muteChip.setOnColourRole ((int) Role::danger);
    muteChip.onClick = [this] { engine.setMuted (muteChip.getToggleState()); };
    eqChip.setTooltip ("Turn both EQs on or off. Off = skipped entirely (bit-exact, zero latency).");
    eqChip.onClick = [this]
    {
        for (const char* id : { chain::inEq, chain::outEq })
            if (auto n = engine.getGraph().getNode (id))
                n->setBypassed (! eqChip.getToggleState());
    };
    stopAllButton.setTooltip ("Stops all soundboard clips (soundboard arrives in Phase 5)");
    stopAllButton.setEnabled (false);
    latencyChip.setJustification (juce::Justification::centred);
    latencyChip.setTip ("Total latency: input + app + output. Device values are reported by the driver.");
    for (auto* c : std::initializer_list<juce::Component*> { &audioSetupButton, &bypassChip, &muteChip, &eqChip,
                                                             &stopAllButton, &latencyChip })
        addChildComponent (c);

    // --- Banner ------------------------------------------------------------
    banner.onDismiss = [this]
    {
        if (bannerReason == BannerReason::health)
            dismissedHealth = engine.getStatus().inputHealth;
        else if (bannerReason == BannerReason::feedback)
            feedbackDismissed = true;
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
    sbContent = std::make_unique<SoundboardContent>();
    outContent = std::make_unique<OutputContent>();
    outContent->onOpenEq = [this]
    {
        setWorkspace (Workspace::voice);
        // Show the output EQ on arrival.
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr && safe->eqPanel != nullptr)
                safe->eqPanel->showEq (1);
        });
    };

    micHeader.meter().setSource (&engine.getInputMeter());
    sbHeader.meter().setSource (&engine.getSoundboardMeter());
    outHeader.meter().setSource (&engine.getOutputMeter());
    micHeader.setSubtitle ("Input level");
    micHeader.muteButton().setTooltip ("Mute the microphone (the soundboard still plays)");
    sbHeader.setSubtitle ("Phase 5");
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
    effectText.setText ("No effect yet: the mic goes straight through with zero app latency.\n\n"
                        "Pitch Shift and the effect library (Catalogue, My Library, presets Deep Voice, Chipmunk, "
                        "Subtle Shift, Off-pitch) arrive in Phase 4. Each latency mode will show its measured delay.");
    effectText.setJustification (juce::Justification::topLeft);
    effectBypass.setOnColourRole ((int) Role::warning);
    effectBypass.onClick = [this]
    {
        engine.setBypassed (effectBypass.getToggleState());
        bypassChip.setToggleState (effectBypass.getToggleState(), juce::dontSendNotification);
    };
    effectCard.addAndMakeVisible (effectText);
    effectCard.addAndMakeVisible (effectBypass);
    voicePage.addAndMakeVisible (effectCard);

    eqPanel = std::make_unique<EqPanel> (dialogs);
    eqPanel->setNodes (engine.getGraph().getNodeAs<ParametricEqNode> (chain::inEq),
                       engine.getGraph().getNodeAs<ParametricEqNode> (chain::outEq));
    eqCard.setSubtitle ("Minimum-phase IIR: never adds latency");
    eqCard.addAndMakeVisible (*eqPanel);
    voicePage.addAndMakeVisible (eqCard);

    // --- Soundboard workspace ---------------------------------------------
    padsCard.setSubtitle ("Arrives in Phase 5");
    for (int i = 0; i < 8; ++i)
    {
        auto* p = padPlaceholders.add (new ClipBlock ("Pad " + juce::String (i + 1), sbHue));
        p->setDashed (true);
        if (i == 0)
            p->setBody ("Drop MP3, WAV, FLAC, OGG or AIFF files here (Phase 5).");
        padsCard.addAndMakeVisible (p);
    }
    soundboardPage.addAndMakeVisible (padsCard);

    // --- Graph workspace ---------------------------------------------------
    graphView = std::make_unique<GraphView> (engine.getGraph());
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
    effectBypass.setToggleState (engine.isBypassed(), juce::dontSendNotification);

    setSize (1180, 760);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    Theme::get().removeChangeListener (this);
    stopTimer();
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
    theme::Argb custom = 0xFF5B8CFF;
    theme::parseHex (ui.customAccent.toStdString(), custom);
    Theme::get().set (theme::modeFromId (ui.themeMode.toStdString()), ui.accent, custom);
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
        juce::Component* c = id == "audio_setup" ? (juce::Component*) &audioSetupButton
                           : id == "bypass"      ? (juce::Component*) &bypassChip
                           : id == "mute"        ? (juce::Component*) &muteChip
                           : id == "stop_all"    ? (juce::Component*) &stopAllButton
                           : id == "latency"     ? (juce::Component*) &latencyChip
                           : id == "eq"          ? (juce::Component*) &eqChip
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
void MainComponent::showSettings()
{
    auto panel = std::make_unique<SettingsPanel> (ui);
    panel->onChange = [this] (const UiSettings& s) { applyUiSettings (s, true); };
    dialogs.show ("Settings", std::move (panel), { { "Done", PushButton::Kind::primary, {} } });
}

void MainComponent::showAudioSetup()
{
    auto panel = std::make_unique<DevicePanel> (engine);
    panel->onDiagnosticsCopied = [this] { toasts.show ("Diagnostics copied to the clipboard.", ToastHost::Kind::success); };
    dialogs.show ("Audio setup", std::move (panel), { { "Done", PushButton::Kind::primary, {} } });
}

void MainComponent::showAbout()
{
    juce::String msg;
    msg << "VoiceChanger " << VC_VERSION_STRING << "\n"
        << "Low-latency voice changer and soundboard (Stage 1)\n\n"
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
        eqPanel->tick();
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
    s.inputDevice = "Microphone (USB Audio Device)";
    s.outputDevice = "CABLE Input (VB-Audio Virtual Cable)";
    s.inputChannels = 1;
    s.inputHealth = previewHealth;
    s.sampleRate = 48000.0;
    s.bufferSize = 128;
    s.latency.sampleRate = 48000.0;
    s.latency.inputSamples = 144;
    s.latency.outputSamples = 288;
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
        ~FrameTimer() { e.noteUiFrame (juce::Time::getMillisecondCounterHiRes() - t0); }
    } frameTimer { engine, frameStart };

    engine.tick();
    const auto s = engine.getStatus();
    updateStatus (s);

    for (auto* m : { &inMeter, &outMeter, &micHeader.meter(), &sbHeader.meter(), &outHeader.meter() })
        m->tick();

    if (++tickCount % 6 == 0)
    {
        updateTrackContent();
        eqPanel->tick();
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
    statusDeviceOpen = s.deviceOpen;
    if (s.deviceOpen)
    {
        statusLeft = s.deviceType + "  |  Mic: "
                   + (s.inputDevice.isNotEmpty() ? s.inputDevice + " (" + juce::String (s.inputChannels) + " ch)" : juce::String ("none"))
                   + "  |  " + juce::String ((int) s.sampleRate) + " Hz  |  buffer " + juce::String (s.bufferSize)
                   + "  |  CPU " + juce::String (s.cpuLoad * 100.0, 1) + "%";
        statusLatency = "Latency " + fmtMs (l.totalMs()) + " (" + juce::String (l.totalSamples()) + " smp): in "
                      + fmtMs (l.inputMs()) + " + app " + fmtMs (l.appMs()) + " + out " + fmtMs (l.outputMs())
                      + ", device values reported by the driver";
        latencyChip.setText (fmtMs (l.totalMs()));
    }
    else
    {
        statusLeft = "No audio device open" + (s.message.isNotEmpty() ? ": " + s.message : juce::String());
        statusLatency = {};
        latencyChip.setText ("-- ms");
    }
    statusTierZero = l.appSamples == 0;
    statusTier = statusTierZero ? "Zero app latency" : "+" + fmtMs (l.appMs()) + " from effect";
    statusDropouts = "Dropouts: " + juce::String (s.xruns) + (s.xrunsSupported ? "" : " (estimated)");
    statusDropoutsBad = s.xrunsRecently;
    if (s.xrunsRecently)
        statusDropouts << " - increase buffer size";

    // Output row latency card
    outContent->latencyValue.setText (s.deviceOpen ? fmtMs (l.totalMs()) : "--");
    outContent->latencyDetail.setText (
        s.deviceOpen ? "Input " + fmtMs (l.inputMs()) + " (" + juce::String (l.inputSamples) + ")   App " + fmtMs (l.appMs())
                           + " (" + juce::String (l.appSamples) + ")   Output " + fmtMs (l.outputMs()) + " ("
                           + juce::String (l.outputSamples) + ")\nTotal " + juce::String (l.totalSamples())
                           + " samples. Device values reported by the driver."
                     : "No audio device open. Open Audio setup to choose devices.");
    outContent->tier.setText (statusTier);
    outContent->tier.setColourRole (statusTierZero ? (int) Role::success : (int) Role::warning);

    repaint (0, getHeight() - statusBarHeight, getWidth(), statusBarHeight);
}

void MainComponent::updateTrackContent()
{
    auto inEq = engine.getGraph().getNodeAs<ParametricEqNode> (chain::inEq);
    auto outEq = engine.getGraph().getNodeAs<ParametricEqNode> (chain::outEq);
    micContent->voice.setBody (engine.isBypassed() ? "Bypassed: clean passthrough, zero app latency. Effects arrive in Phase 4."
                                                   : "No effect loaded (Phase 4). Clean passthrough, zero app latency.");
    micContent->eq.setBody (eqSummary (inEq));
    outContent->eq.setBody (eqSummary (outEq));
    if (auto lim = engine.getGraph().getNode (chain::limiter))
        outContent->limiter.setBody (lim->getParameter ("enabled") >= 0.5f
                                         ? "Ceiling " + juce::String (lim->getParameter ("ceiling_db"), 1) + " dBFS. No lookahead: zero latency."
                                         : "Off.");
    const bool eqOn = (inEq && ! inEq->isBypassed()) || (outEq && ! outEq->isBypassed());
    eqChip.setToggleState (eqOn, juce::dontSendNotification);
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
    micContent->health.setText (text);
    micContent->health.setColourRole (role);
}

void MainComponent::updateBanner (const AudioEngine::Status& s)
{
    auto reason = BannerReason::none;
    const bool loopback = DeviceModePolicy::looksLikeLoopbackInput (s.inputDevice.toStdString());
    const auto advice = InputHealth::advise (s.inputHealth, loopback);
    if (advice.isProblem && s.inputHealth != dismissedHealth)
        reason = BannerReason::health;
    else if (engine.wasAutoMutedForFeedback() && engine.isMuted() && ! feedbackDismissed)
        reason = BannerReason::feedback;
    if (! advice.isProblem)
        dismissedHealth = InputHealth::State::unknown;   // a new problem later shows again

    const auto key = (int) reason * 16 + (int) s.inputHealth;
    if (reason == bannerReason && (reason == BannerReason::none || banner.getProperties()["key"] == juce::var (key)))
        return;
    bannerReason = reason;
    banner.getProperties().set ("key", key);

    if (reason == BannerReason::health)
        banner.show (Banner::Kind::error, juce::String (advice.title) + ". " + advice.detail,
                     "Audio setup", [this] { showAudioSetup(); }, "Copy diagnostics", [this] { copyDiagnostics(); });
    else if (reason == BannerReason::feedback)
        banner.show (Banner::Kind::warning,
                     "No virtual cable found, so the output is probably your speakers: the mic was muted to avoid "
                     "feedback. Choose an output in Audio setup, or unmute if you're using headphones.",
                     "Unmute", [this] { engine.setMuted (false); }, "Audio setup", [this] { showAudioSetup(); });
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

void MainComponent::copyDiagnostics()
{
    juce::SystemClipboard::copyTextToClipboard (engine.getDiagnostics());
    toasts.show ("Diagnostics copied. Paste them into a GitHub issue or chat.", ToastHost::Kind::success);
}

void MainComponent::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    g.fillAll (col (Role::window));

    // Top bar
    auto top = getLocalBounds().removeFromTop (topBarHeight);
    g.setColour (col (Role::panel));
    g.fillRect (top);
    g.setColour (col (Role::divider));
    g.fillRect (top.removeFromBottom (1));
    auto brand = top.reduced (16, 0).removeFromLeft (170);
    auto mark = brand.removeFromLeft (28).toFloat().withSizeKeepingCentre (26.0f, 26.0f);
    g.setColour (col (Role::accent));
    g.fillRoundedRectangle (mark, 7.0f);
    drawIcon (g, Icon::waveform, mark.reduced (5.0f), col (Role::accentText));
    brand.removeFromLeft (10);
    g.setColour (col (Role::text));
    g.setFont (t.title());
    g.drawText ("VoiceChanger", brand, juce::Justification::centredLeft);

    // Master strip
    auto strip = getLocalBounds().withTrimmedTop (topBarHeight).withTrimmedBottom (statusBarHeight).removeFromRight (masterStripWidth);
    g.setColour (col (Role::panel));
    g.fillRect (strip);
    g.setColour (col (Role::divider));
    g.fillRect (strip.getX(), strip.getY(), 1, strip.getHeight());
    g.setColour (col (Role::textSecondary));
    g.setFont (t.small (true));
    g.drawText ("MASTER", strip.withHeight (34), juce::Justification::centred);
    g.setFont (t.small());
    const int outBarCentre = outMeter.getX() + (outMeter.getWidth() - Meter::scaleWidth) / 2;
    g.drawText ("IN", juce::Rectangle<int> (40, 16).withCentre ({ inMeter.getBounds().getCentreX(), inMeter.getBottom() + 12 }),
                juce::Justification::centred);
    g.drawText ("OUT", juce::Rectangle<int> (40, 16).withCentre ({ outBarCentre, outMeter.getBottom() + 12 }),
                juce::Justification::centred);

    // Status bar
    auto status = getLocalBounds().removeFromBottom (statusBarHeight);
    g.setColour (col (Role::panel));
    g.fillRect (status);
    g.setColour (col (Role::divider));
    g.fillRect (status.removeFromTop (1));
    status.reduce (14, 0);
    g.setFont (t.small());

    g.setColour (statusDeviceOpen ? col (Role::success) : col (Role::danger));
    g.fillEllipse (status.removeFromLeft (8).toFloat().withSizeKeepingCentre (8.0f, 8.0f));
    status.removeFromLeft (8);

    juce::GlyphArrangement ga;
    auto textWidth = [&] (const juce::String& s)
    {
        ga.clear();
        ga.addLineOfText (t.small(), s, 0.0f, 0.0f);
        return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 4;
    };

    auto dropRect = status.removeFromRight (textWidth (statusDropouts));
    g.setColour (statusDropoutsBad ? col (Role::danger) : col (Role::textSecondary));
    g.drawText (statusDropouts, dropRect, juce::Justification::centredRight);
    status.removeFromRight (16);

    const int tierW = textWidth (statusTier) + 18;
    auto tierRect = status.removeFromRight (tierW).toFloat().withSizeKeepingCentre ((float) tierW, 20.0f);
    const auto tierCol = statusTierZero ? col (Role::success) : col (Role::warning);
    g.setColour (tierCol.withAlpha (0.16f));
    g.fillRoundedRectangle (tierRect, 10.0f);
    g.setColour (tierCol);
    g.drawText (statusTier, tierRect, juce::Justification::centred);
    status.removeFromRight (16);

    g.setColour (col (Role::textSecondary));
    const int leftW = juce::jmin (textWidth (statusLeft), status.getWidth() / 2);
    g.drawFittedText (statusLeft, status.removeFromLeft (leftW), juce::Justification::centredLeft, 1, 1.0f);
    status.removeFromLeft (16);
    g.setColour (col (Role::text));
    g.drawFittedText (statusLatency, status, juce::Justification::centredLeft, 1, 1.0f);
}

void MainComponent::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    toasts.setBounds (r.withTrimmedBottom (statusBarHeight));
    dialogs.setBounds (r);

    // Top bar
    auto top = r.removeFromTop (topBarHeight).reduced (m.space3, 10);
    top.removeFromLeft (186);
    aboutButton.setBounds (top.removeFromRight (32));
    top.removeFromRight (4);
    settingsButton.setBounds (top.removeFromRight (32));
    top.removeFromRight (m.space3);
    // Workspace switcher keeps at least its icons-only width; toolbar items that
    // still don't fit are hidden until the window is wider.
    const int wsMin = workspaces.getMinimumWidth();
    for (int i = toolbarItems.size(); --i >= 0;)
    {
        auto* c = toolbarItems[i];
        int w = 90;
        if (auto* chip = dynamic_cast<ToggleChip*> (c)) w = chip->getIdealWidth();
        else if (auto* pb = dynamic_cast<PushButton*> (c)) w = pb->getIdealWidth();
        else if (c == &latencyChip) w = 84;
        const bool fits = top.getWidth() - w - m.space2 >= wsMin;
        c->setVisible (fits);
        if (! fits)
            continue;
        c->setBounds (top.removeFromRight (w));
        top.removeFromRight (m.space2);
    }
    workspaces.setBounds (top.removeFromLeft (juce::jmin (top.getWidth(), workspaces.getIdealWidth())));

    r.removeFromBottom (statusBarHeight);

    // Master strip
    auto strip = r.removeFromRight (masterStripWidth).reduced (16, 0).withTrimmedTop (36).withTrimmedBottom (28);
    inMeter.setBounds (strip.removeFromLeft (26).withTrimmedBottom (6));   // match the OUT meter's label inset
    strip.removeFromLeft (12);
    outMeter.setBounds (strip.removeFromLeft (26 + Meter::scaleWidth));

    auto content = r.reduced (m.space3);
    if (banner.isVisible())
    {
        banner.setBounds (content.removeFromTop (56));
        content.removeFromTop (m.space2);
    }
    for (auto* page : { &mixerPage, &voicePage, &soundboardPage, &graphPage })
        page->setBounds (content);

    // Simple
    {
        auto p = mixerPage.getLocalBounds();
        const int rowH = juce::jlimit (104, 150, p.getHeight() / 4);
        micRow->setBounds (p.removeFromTop (rowH));
        sbRow->setBounds (p.removeFromTop (rowH));
        outRow->setBounds (p.removeFromTop (rowH));
    }
    // Voice
    {
        auto p = voicePage.getLocalBounds();
        effectCard.setBounds (p.removeFromLeft (juce::jlimit (240, 320, p.getWidth() / 4)));
        p.removeFromLeft (m.space3);
        eqCard.setBounds (p);
        auto ec = effectCard.getContentBounds();
        effectBypass.setBounds (ec.removeFromTop (30).withWidth (effectBypass.getIdealWidth()));
        ec.removeFromTop (m.space3);
        effectText.setBounds (ec);
        eqPanel->setBounds (eqCard.getContentBounds());
    }
    // Soundboard
    {
        padsCard.setBounds (soundboardPage.getLocalBounds());
        auto pc = padsCard.getContentBounds();
        const int cols = 4, rows = 2;
        const int w = (pc.getWidth() - (cols - 1) * m.space3) / cols;
        const int h = juce::jmin (140, (pc.getHeight() - (rows - 1) * m.space3) / rows);
        for (int i = 0; i < padPlaceholders.size(); ++i)
            padPlaceholders[i]->setBounds (pc.getX() + (i % cols) * (w + m.space3), pc.getY() + (i / cols) * (h + m.space3), w, h);
    }
    graphView->setBounds (graphPage.getLocalBounds());
}

} // namespace vc::ui
