#include "DevicePanel.h"

#include "core/BufferSizeTuner.h"
#include "core/DeviceModePolicy.h"
#include "core/LatencyReport.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
juce::String fmtMs (double ms) { return juce::String (ms, ms < 10.0 ? 2 : 1) + " ms"; }
juce::String fmtRate (double hz) { return juce::String (formatRate (hz)); }
} // namespace

DevicePanel::DevicePanel (AudioEngine& e) : engine (e)
{
    for (auto* c : std::initializer_list<juce::Component*> { &modeLabel, &inputLabel, &outputLabel, &rateLabel, &bufferLabel,
                                                             &maxRateLabel, &modeBox, &inputBox, &outputBox, &rateBox,
                                                             &maxRateBox, &bufferBox, &autoBuffer, &statusText, &healthText,
                                                             &notesText, &copyDiagnostics, &latencySummary, &whyButton,
                                                             &copyReport, &retryButton })
        addAndMakeVisible (c);
    addChildComponent (reportView);

    reportView.setMultiLine (true, false);
    reportView.setReadOnly (true);
    reportView.setScrollbarsShown (true);
    reportView.setCaretVisible (false);
    reportView.setFont (Theme::get().mono());
    reportView.setColour (juce::TextEditor::backgroundColourId, col (Role::window));
    reportView.setColour (juce::TextEditor::textColourId, col (Role::text));
    reportView.setColour (juce::TextEditor::outlineColourId, col (Role::divider));
    latencySummary.setJustification (juce::Justification::topLeft);
    whyButton.setTooltip ("Preferred vs actual device mode, rate and buffer, what Windows reports for each device, and "
                          "why a fallback was used");
    whyButton.onClick = [this]
    {
        showingReport = ! showingReport;
        whyButton.setButtonText (showingReport ? "Hide details" : "Why this latency?");
        layoutReport();
    };
    copyReport.setTooltip ("Copies the latency report (text) to the clipboard");
    copyReport.onClick = [this]
    {
        juce::SystemClipboard::copyTextToClipboard (latencyReportText (engine.getLatencyReport()));
        copyReport.setButtonText ("Copied");
        if (onDiagnosticsCopied)
            onDiagnosticsCopied();
    };
    retryButton.setTooltip ("Re-read the Windows device formats and open your preferred setup again "
                            "(e.g. after changing a device's format in Windows)");
    retryButton.onClick = [this] { deferDeviceChange ([this] { engine.retryPreference(); }); };

    maxRateBox.setSearchable (false);
    maxRateBox.setTooltip ("Auto never picks a rate above this. A device whose Windows rate is higher is treated "
                           "like a mismatch (Windows converts it; Low Latency Mode is skipped).");
    maxRateBox.setItems ({ { "48000", "48 kHz" }, { "96000", "96 kHz" }, { "192000", "192 kHz" } });
    maxRateBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setMaxAutoRate (id.getDoubleValue()); }); };
    rateBox.setTooltip ("Auto (device rate) reads each device's Windows format before opening: equal rates -> "
                        "Low Latency Mode at that rate; different rates -> no Low Latency, and the reason is shown below");
    modeBox.setTooltip ("Auto tries Low Latency Mode, then plain Windows Audio. A fallback is used for this session "
                        "only; your choice is retried on every launch and device change.");

    rateBox.setSearchable (false);
    bufferBox.setSearchable (false);
    modeBox.setSearchable (false);
    notesText.setJustification (juce::Justification::topLeft);
    healthText.setJustification (juce::Justification::topLeft);
    copyDiagnostics.setTooltip ("Copies device, input-health and latency details to the clipboard, for bug reports");
    copyDiagnostics.onClick = [this]
    {
        juce::SystemClipboard::copyTextToClipboard (engine.getDiagnostics());
        copyDiagnostics.setButtonText ("Copied");
        if (onDiagnosticsCopied)
            onDiagnosticsCopied();
    };
    notesText.setText (
        (engine.getPowerThrottlingStatus().isNotEmpty() ? engine.getPowerThrottlingStatus() + ". " : juce::String())
        + "Audio thread: high priority + MMCSS \"Pro Audio\" (set by JUCE's WASAPI backend).\n"
        "Auto tries Low Latency Mode first (devices stay shared, small buffers via IAudioClient3; needs both devices at the "
        "same Windows rate), then plain Windows Audio (~10 ms engine period). Exclusive locks the device away from other apps.\n"
        "Virtual devices (Sonar, VB-Cable) add buffering the driver doesn't report.\n"
        "If the meter stays empty: Windows Settings > Privacy & security > Microphone must allow desktop apps.\n"
        "Mic and output on different devices run on different clocks; the driver may add buffering this app cannot see.\n"
        "Discord/OBS: install VB-Cable, choose \"CABLE Input\" as the output here and \"CABLE Output\" as the mic there "
        "(not yet tested with VB-Cable).");

    modeBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setDeviceType (id); }); };
    inputBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setInputDevice (id); }); };
    outputBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setOutputDevice (id); }); };
    rateBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setSampleRate (id.getDoubleValue()); }); };
    bufferBox.onChange = [this] (const juce::String& id)
    {
        if (! refreshing)
        {
            engine.setBufferSize (id.getIntValue());
            refresh();
        }
    };
    autoBuffer.onClick = [this] { if (! refreshing) engine.setAutoBufferSize (autoBuffer.getToggleState()); };

    engine.getDeviceManager().addChangeListener (this);
    refresh();
    setSize (metrics().settingsWidth - metrics().space4, metrics().settingsBodyHeight);
    timerCallback();   // fill the status/health lines immediately
    startTimerHz (4);
}

void DevicePanel::deferDeviceChange (std::function<void()> change)
{
    statusText.setText ("Opening the audio device...");
    statusText.setColourRole ((int) Role::textSecondary);
    juce::Component::SafePointer<DevicePanel> safe (this);
    juce::Timer::callAfterDelay (40, [safe, change = std::move (change)]
    {
        if (safe == nullptr)
            return;
        change();
        safe->refreshKey = {};
        safe->refresh();
    });
}

DevicePanel::~DevicePanel()
{
    engine.getDeviceManager().removeChangeListener (this);
}

void DevicePanel::timerCallback()
{
    const auto s = engine.getStatus();
    juce::String t;
    if (! s.deviceOpen)
        t << "No device open. ";
    t << s.message;
    statusText.setText (t);
    statusText.setColourRole (s.deviceOpen ? (int) Role::textSecondary : (int) Role::danger);

    const auto advice = InputHealth::advise (s.inputHealth, DeviceModePolicy::looksLikeLoopbackInput (s.inputDevice.toStdString()));
    juce::String h = "Microphone: ";
    if (s.inputHealth == InputHealth::State::ok)
        h << "receiving signal (" << s.inputChannels << (s.inputChannels == 1 ? " channel)" : " channels)");
    else
        h << advice.title << (advice.isProblem ? ". " + juce::String (advice.detail) : juce::String());
    healthText.setText (h);
    healthText.setColourRole (advice.isProblem ? (int) Role::danger
                              : s.inputHealth == InputHealth::State::ok ? (int) Role::success : (int) Role::textSecondary);
    updateLatencySummary();
}

void DevicePanel::updateLatencySummary()
{
    const auto s = engine.getStatus();
    juce::String t;
    const auto& pref = engine.getChosenDevices();
    t << "Preferred: " << (pref.isAutoMode() ? juce::String ("Auto (lowest latency)") : pref.mode) << ", "
      << (pref.isAutoRate() ? "Auto rate (max " + fmtRate (pref.maxAutoRate) + ")" : fmtRate (pref.sampleRate)) << "\n";
    if (s.deviceOpen)
    {
        t << "Actual: " << s.deviceType << ", " << fmtRate (s.sampleRate) << ", " << s.bufferSize << " samples ("
          << fmtMs (1000.0 * s.bufferSize / s.sampleRate) << "). Driver-reported in/out: "
          << fmtMs (s.latency.inputMs()) << " / " << fmtMs (s.latency.outputMs());
        if (s.fallback)
            t << "\nFallback: " << s.fallbackReason;
    }
    else
    {
        t << "Actual: no device open";
    }
    latencySummary.setText (t);
    latencySummary.setColourRole (s.fallback || ! s.deviceOpen ? (int) Role::warning : (int) Role::textSecondary);
    latencySummary.setTip (s.fallback ? s.fallbackReason : juce::String());

    // Refresh the report text only when something changed (keeps the scroll position).
    const juce::String key = t + "|" + juce::String (s.latency.appSamples) + "|" + juce::String ((int) showingReport);
    if (showingReport && key != summaryKey)
        reportView.setText (latencyReportText (engine.getLatencyReport()), false);
    summaryKey = key;
}

void DevicePanel::layoutReport()
{
    reportView.setVisible (showingReport);
    notesText.setVisible (! showingReport);
    summaryKey = {};
    updateLatencySummary();
    repaint();
}

void DevicePanel::refresh()
{
    // Called on every device-manager change message: skip the rebuild when
    // nothing visible changed (rebuilding while a popup is open felt laggy).
    {
        auto& dmk = engine.getDeviceManager();
        const auto& chosen = engine.getChosenDevices();
        juce::String key = dmk.getCurrentAudioDeviceType() + "|" + chosen.inputDevice + "|" + chosen.outputDevice + "|"
                         + juce::String ((int) engine.isAutoBufferSize()) + "|" + chosen.mode + "|"
                         + juce::String (chosen.sampleRate) + "|" + juce::String (chosen.maxAutoRate);
        if (auto* d = dmk.getCurrentAudioDevice())
            key << "|" << d->getCurrentSampleRate() << "|" << d->getCurrentBufferSizeSamples() << "|" << (int) d->isOpen();
        if (auto* t = dmk.getCurrentDeviceTypeObject())
            key << "|" << t->getDeviceNames (true).joinIntoString (",") << "|" << t->getDeviceNames (false).joinIntoString (",");
        if (key == refreshKey)
            return;
        refreshKey = key;
    }

    const juce::ScopedValueSetter<bool> svs (refreshing, true);
    auto& dm = engine.getDeviceManager();

    const auto& pref = engine.getChosenDevices();
    const auto status = engine.getStatus();
    std::vector<DropdownItem> modes { { DeviceSettings::autoMode, "Auto (lowest latency)", {}, true,
                                        status.deviceOpen && pref.isAutoMode() ? "now: " + status.deviceType : juce::String() } };
    for (auto* type : dm.getAvailableDeviceTypes())
        modes.push_back ({ type->getTypeName(), type->getTypeName() });
    modeBox.setItems (modes);
    modeBox.setSelectedId (pref.isAutoMode() ? juce::String (DeviceSettings::autoMode) : pref.mode);
    maxRateBox.setSelectedId (juce::String ((int) pref.maxAutoRate));
    maxRateBox.setEnabled (pref.isAutoRate());

    const auto setup = dm.getAudioDeviceSetup();
    std::vector<DropdownItem> ins, outs;
    if (auto* type = dm.getCurrentDeviceTypeObject())
    {
        for (const auto& name : type->getDeviceNames (true))
            ins.push_back ({ name, name, {}, true,
                             DeviceModePolicy::looksLikeLoopbackInput (name.toStdString()) ? "not a microphone" : "" });
        for (const auto& name : type->getDeviceNames (false))
            outs.push_back ({ name, name, {}, true, DeviceModePolicy::looksLikeVirtualCable (name.toStdString()) ? "virtual cable" : "" });
    }
    inputBox.setItems (ins);
    // Show the user's choice, not JUCE's state (cleared after a failed open).
    inputBox.setSelectedId (engine.getChosenDevices().inputDevice);
    outputBox.setItems (outs);
    outputBox.setSelectedId (engine.getChosenDevices().outputDevice);

    std::vector<DropdownItem> rates, buffers;
    if (auto* device = dm.getCurrentAudioDevice())
    {
        const double sr = device->getCurrentSampleRate();
        rates.push_back ({ "0", "Auto (device rate)", {}, true, "now " + fmtRate (sr) });
        for (auto rate : device->getAvailableSampleRates())
            rates.push_back ({ juce::String ((int) rate), juce::String ((int) rate) + " Hz" });
        for (auto size : device->getAvailableBufferSizes())
            if (size >= BufferSizeTuner::minimumBufferSize)
                buffers.push_back ({ juce::String (size), juce::String (size) + " samples", {}, true, fmtMs (1000.0 * size / sr) });
        rateBox.setItems (rates);
        rateBox.setSelectedId (pref.isAutoRate() ? juce::String ("0") : juce::String ((int) pref.sampleRate));
        bufferBox.setItems (buffers);
        bufferBox.setSelectedId (juce::String (device->getCurrentBufferSizeSamples()));
    }
    else
    {
        // No device open: the preference can still be changed (retries the open).
        rates.push_back ({ "0", "Auto (device rate)" });
        for (int rate : { 44100, 48000, 88200, 96000, 192000 })
            rates.push_back ({ juce::String (rate), juce::String (rate) + " Hz" });
        rateBox.setItems (rates);
        rateBox.setSelectedId (pref.isAutoRate() ? juce::String ("0") : juce::String ((int) pref.sampleRate));
        bufferBox.setItems ({});
    }
    rateBox.setEnabled (! rates.empty());
    bufferBox.setEnabled (! buffers.empty());
    autoBuffer.setToggleState (engine.isAutoBufferSize(), juce::dontSendNotification);
}

void DevicePanel::paint (juce::Graphics& g)
{
    g.setColour (col (Role::divider));
    g.fillRect (0, notesText.getY() - metrics().space3, getWidth(), 1);
}

void DevicePanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    auto row = [&] (TextLabel& l, juce::Component& c)
    {
        auto x = r.removeFromTop (m.rowHeight + metrics().space1);
        l.setBounds (x.removeFromLeft (metrics().labelColumn));
        c.setBounds (x);
        r.removeFromTop (m.space2);
    };
    row (modeLabel, modeBox);
    row (inputLabel, inputBox);
    row (outputLabel, outputBox);
    {
        // Sample rate + max auto rate share a row.
        auto x = r.removeFromTop (m.rowHeight + metrics().space1);
        rateLabel.setBounds (x.removeFromLeft (metrics().labelColumn));
        auto right = x.removeFromRight (juce::jmin ((metrics().labelColumn * 2 - metrics().space1), x.getWidth() / 2));
        rateBox.setBounds (x.withTrimmedRight (m.space2));
        maxRateLabel.setBounds (right.removeFromLeft (metrics().labelColumn));
        maxRateBox.setBounds (right);
        r.removeFromTop (m.space2);
    }
    row (bufferLabel, bufferBox);
    autoBuffer.setBounds (r.removeFromTop (m.rowHeight).withTrimmedLeft (metrics().labelColumn));
    r.removeFromTop (m.space2);
    auto st = r.removeFromTop ((metrics().captionHeight + metrics().space1));
    copyDiagnostics.setBounds (st.removeFromRight (copyDiagnostics.getIdealWidth()).withSizeKeepingCentre (copyDiagnostics.getIdealWidth(), metrics().rowHeight));
    statusText.setBounds (st);
    r.removeFromTop (m.space1);
    healthText.setBounds (r.removeFromTop ((metrics().space6 + metrics().space2)));
    r.removeFromTop (m.space2);
    {
        auto buttons = r.removeFromTop (metrics().rowHeight);
        whyButton.setBounds (buttons.removeFromLeft (whyButton.getIdealWidth()));
        buttons.removeFromLeft (m.space2);
        copyReport.setBounds (buttons.removeFromLeft (copyReport.getIdealWidth()));
        buttons.removeFromLeft (m.space2);
        retryButton.setBounds (buttons.removeFromLeft (retryButton.getIdealWidth()));
    }
    r.removeFromTop (m.space2);
    latencySummary.setBounds (r.removeFromTop ((metrics().space6 * 2 + metrics().space3)));
    r.removeFromTop (m.space3);
    notesText.setBounds (r);
    reportView.setBounds (r);
}

} // namespace vc::ui
