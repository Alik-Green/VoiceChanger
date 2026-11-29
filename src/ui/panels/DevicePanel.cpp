#include "DevicePanel.h"

#include "core/BufferSizeTuner.h"
#include "core/DeviceModePolicy.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
juce::String fmtMs (double ms) { return juce::String (ms, ms < 10.0 ? 2 : 1) + " ms"; }
} // namespace

DevicePanel::DevicePanel (AudioEngine& e) : engine (e)
{
    for (auto* c : std::initializer_list<juce::Component*> { &modeLabel, &inputLabel, &outputLabel, &rateLabel, &bufferLabel,
                                                             &modeBox, &inputBox, &outputBox, &rateBox, &bufferBox,
                                                             &autoBuffer, &statusText, &healthText, &notesText,
                                                             &copyDiagnostics })
        addAndMakeVisible (c);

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
        "Exclusive mode usually gives the lowest latency but locks the device away from other apps. Low Latency Mode "
        "(shared, IAudioClient3) allows small buffers while sharing. Plain Windows Audio uses the ~10 ms engine period.\n"
        "If the meter stays empty: Windows Settings > Privacy & security > Microphone must allow desktop apps.\n"
        "Mic and output on different devices run on different clocks; the driver may add buffering this app cannot see.\n"
        "Discord/OBS: install VB-Cable, choose \"CABLE Input\" as the output here and \"CABLE Output\" as the mic there "
        "(not yet tested with VB-Cable).");

    modeBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setDeviceType (id); }); };
    inputBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setInputDevice (id); }); };
    outputBox.onChange = [this] (const juce::String& id) { if (! refreshing) deferDeviceChange ([this, id] { engine.setOutputDevice (id); }); };
    rateBox.onChange = [this] (const juce::String& id) { if (! refreshing) engine.setSampleRate (id.getDoubleValue()); };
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
    setSize (620, 470);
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
}

void DevicePanel::refresh()
{
    // Called on every device-manager change message: skip the rebuild when
    // nothing visible changed (rebuilding while a popup is open felt laggy).
    {
        auto& dmk = engine.getDeviceManager();
        const auto& chosen = engine.getChosenDevices();
        juce::String key = dmk.getCurrentAudioDeviceType() + "|" + chosen.inputDevice + "|" + chosen.outputDevice + "|"
                         + juce::String ((int) engine.isAutoBufferSize());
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

    std::vector<DropdownItem> modes;
    for (auto* type : dm.getAvailableDeviceTypes())
        modes.push_back ({ type->getTypeName(), type->getTypeName() });
    modeBox.setItems (modes);
    modeBox.setSelectedId (dm.getCurrentAudioDeviceType());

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
        for (auto rate : device->getAvailableSampleRates())
            rates.push_back ({ juce::String ((int) rate), juce::String ((int) rate) + " Hz" });
        for (auto size : device->getAvailableBufferSizes())
            if (size >= BufferSizeTuner::minimumBufferSize)
                buffers.push_back ({ juce::String (size), juce::String (size) + " samples", {}, true, fmtMs (1000.0 * size / sr) });
        rateBox.setItems (rates);
        rateBox.setSelectedId (juce::String ((int) sr));
        bufferBox.setItems (buffers);
        bufferBox.setSelectedId (juce::String (device->getCurrentBufferSizeSamples()));
    }
    else
    {
        rateBox.setItems ({});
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
        auto x = r.removeFromTop (m.rowHeight + 4);
        l.setBounds (x.removeFromLeft (120));
        c.setBounds (x);
        r.removeFromTop (m.space2);
    };
    row (modeLabel, modeBox);
    row (inputLabel, inputBox);
    row (outputLabel, outputBox);
    row (rateLabel, rateBox);
    row (bufferLabel, bufferBox);
    autoBuffer.setBounds (r.removeFromTop (m.rowHeight).withTrimmedLeft (120));
    r.removeFromTop (m.space2);
    auto st = r.removeFromTop (22);
    copyDiagnostics.setBounds (st.removeFromRight (copyDiagnostics.getIdealWidth()).withSizeKeepingCentre (copyDiagnostics.getIdealWidth(), 28));
    statusText.setBounds (st);
    r.removeFromTop (m.space1);
    healthText.setBounds (r.removeFromTop (44));
    r.removeFromTop (m.space4);
    notesText.setBounds (r);
}

} // namespace vc::ui
