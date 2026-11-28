#include "MainComponent.h"

#include "core/DeviceModePolicy.h"
#include "version.h"

namespace vc::ui {

namespace {

const juce::Colour bg       { 0xff15171c };
const juce::Colour panel    { 0xff1e2128 };
const juce::Colour accent   { 0xff4fc3f7 };
const juce::Colour okGreen  { 0xff66bb6a };
const juce::Colour warnRed  { 0xffef5350 };
const juce::Colour textDim  { 0xff9aa0a6 };

juce::String fmtMs (double ms) { return juce::String (ms, 2) + " ms"; }

/** Placeholder tab for features from later phases. */
class PlaceholderTab final : public juce::Component
{
public:
    explicit PlaceholderTab (juce::String t) : text (std::move (t)) {}
    void paint (juce::Graphics& g) override
    {
        g.fillAll (bg);
        g.setColour (textDim);
        g.setFont (16.0f);
        g.drawFittedText (text, getLocalBounds().reduced (24), juce::Justification::centred, 4);
    }

private:
    juce::String text;
};

} // namespace

//==============================================================================
DarkLookAndFeel::DarkLookAndFeel()
{
    auto scheme = getDarkColourScheme();
    scheme.setUIColour (ColourScheme::windowBackground, bg);
    scheme.setUIColour (ColourScheme::widgetBackground, panel);
    scheme.setUIColour (ColourScheme::menuBackground, panel);
    scheme.setUIColour (ColourScheme::outline, juce::Colour (0xff2c3038));
    scheme.setUIColour (ColourScheme::defaultFill, accent);
    scheme.setUIColour (ColourScheme::highlightedFill, accent.withAlpha (0.6f));
    setColourScheme (scheme);

    setColour (juce::TextButton::buttonOnColourId, accent.darker (0.3f));
    setColour (juce::TabbedButtonBar::tabTextColourId, textDim);
    setColour (juce::TabbedButtonBar::frontTextColourId, juce::Colours::white);
}

//==============================================================================
void MeterBar::setPeak (float linearPeak)
{
    const float db = LevelMeter::toDecibels (linearPeak, -60.0f);
    // Fast attack, ~20 dB/s release at 30 fps.
    displayDb = db > displayDb ? db : juce::jmax (db, displayDb - 0.7f);

    if (db >= holdDb) { holdDb = db; holdFrames = 45; }
    else if (--holdFrames <= 0) holdDb = juce::jmax (-60.0f, holdDb - 1.0f);

    repaint();
}

void MeterBar::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    auto labelArea = r.removeFromBottom (14.0f);

    g.setColour (panel);
    g.fillRoundedRectangle (r, 3.0f);

    auto proportion = [] (float db) { return juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); };
    const float h = r.getHeight() * proportion (displayDb);
    auto bar = r.withTop (r.getBottom() - h).reduced (2.0f, 0.0f);

    const juce::Colour c = displayDb > -1.0f ? warnRed : (displayDb > -12.0f ? juce::Colours::orange : okGreen);
    g.setColour (c);
    g.fillRect (bar);

    const float holdY = r.getBottom() - r.getHeight() * proportion (holdDb);
    g.setColour (juce::Colours::white.withAlpha (0.8f));
    g.fillRect (r.getX() + 2.0f, holdY, r.getWidth() - 4.0f, 1.5f);

    g.setColour (textDim);
    g.setFont (11.0f);
    g.drawText (name, labelArea, juce::Justification::centred);
}

//==============================================================================
DevicePanel::DevicePanel (AudioEngine& e) : engine (e)
{
    for (auto* l : { &modeLabel, &inputLabel, &outputLabel, &rateLabel, &bufferLabel })
    {
        l->setColour (juce::Label::textColourId, textDim);
        addAndMakeVisible (*l);
    }

    for (auto* b : { &modeBox, &inputBox, &outputBox, &rateBox, &bufferBox })
        addAndMakeVisible (*b);

    addAndMakeVisible (autoBuffer);
    addAndMakeVisible (statusText);
    addAndMakeVisible (notesText);

    statusText.setColour (juce::Label::textColourId, juce::Colours::white);
    notesText.setColour (juce::Label::textColourId, textDim);
    notesText.setJustificationType (juce::Justification::topLeft);
    notesText.setFont (juce::FontOptions (13.0f));
    notesText.setText (
        engine.getPowerThrottlingStatus() + ". Audio thread: high priority + MMCSS \"Pro Audio\" (set by JUCE's WASAPI backend).\n\n"
        "Device modes: Exclusive usually gives the lowest latency but locks the device away from other apps. "
        "Low Latency Mode (shared, IAudioClient3) allows small buffers while sharing the device. "
        "Plain Windows Audio (shared) uses the Windows engine period (~10 ms) and ignores the buffer size.\n\n"
        "Input and output on different devices run on different clocks; the driver may add buffering or "
        "drift correction that this app cannot see.\n\n"
        "Dropout counter: JUCE's WASAPI backend flags input discontinuities; the app also counts callbacks that "
        "overran their time budget. Some output underruns may not be reported by the driver.\n\n"
        "To use the app as a microphone in Discord/OBS, install VB-Cable and select \"CABLE Input\" as the output "
        "here, then pick \"CABLE Output\" as the mic in Discord/OBS. Which device modes work with VB-Cable "
        "has not been tested yet.",
        juce::dontSendNotification);

    modeBox.onChange = [this]
    {
        if (! refreshing && modeBox.getText().isNotEmpty())
            engine.setDeviceType (modeBox.getText());
    };
    inputBox.onChange = [this]
    {
        if (! refreshing)
            engine.setInputDevice (inputBox.getSelectedId() == 1 ? juce::String() : inputBox.getText());
    };
    outputBox.onChange = [this]
    {
        if (! refreshing)
            engine.setOutputDevice (outputBox.getText());
    };
    rateBox.onChange = [this]
    {
        if (! refreshing && rateBox.getSelectedId() > 0)
            engine.setSampleRate ((double) rateBox.getSelectedId());
    };
    bufferBox.onChange = [this]
    {
        if (! refreshing && bufferBox.getSelectedId() > 0)
        {
            engine.setBufferSize (bufferBox.getSelectedId());
            refresh();
        }
    };
    autoBuffer.onClick = [this]
    {
        if (! refreshing)
            engine.setAutoBufferSize (autoBuffer.getToggleState());
    };

    engine.getDeviceManager().addChangeListener (this);
    refresh();
}

DevicePanel::~DevicePanel()
{
    engine.getDeviceManager().removeChangeListener (this);
}

void DevicePanel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    refresh();
}

void DevicePanel::refresh()
{
    const juce::ScopedValueSetter<bool> svs (refreshing, true);
    auto& dm = engine.getDeviceManager();

    modeBox.clear (juce::dontSendNotification);
    int id = 1;
    for (auto* type : dm.getAvailableDeviceTypes())
    {
        modeBox.addItem (type->getTypeName(), id);
        if (type->getTypeName() == dm.getCurrentAudioDeviceType())
            modeBox.setSelectedId (id, juce::dontSendNotification);
        ++id;
    }

    const auto setup = dm.getAudioDeviceSetup();
    inputBox.clear (juce::dontSendNotification);
    outputBox.clear (juce::dontSendNotification);

    if (auto* type = dm.getCurrentDeviceTypeObject())
    {
        inputBox.addItem ("<none>", 1);
        int i = 2;
        for (const auto& name : type->getDeviceNames (true))
        {
            inputBox.addItem (name, i);
            if (name == setup.inputDeviceName)
                inputBox.setSelectedId (i, juce::dontSendNotification);
            ++i;
        }
        if (setup.inputDeviceName.isEmpty())
            inputBox.setSelectedId (1, juce::dontSendNotification);

        i = 1;
        for (const auto& name : type->getDeviceNames (false))
        {
            outputBox.addItem (name, i);
            if (name == setup.outputDeviceName)
                outputBox.setSelectedId (i, juce::dontSendNotification);
            ++i;
        }
    }

    rateBox.clear (juce::dontSendNotification);
    bufferBox.clear (juce::dontSendNotification);

    if (auto* device = dm.getCurrentAudioDevice())
    {
        const double sr = device->getCurrentSampleRate();
        for (auto rate : device->getAvailableSampleRates())
            rateBox.addItem (juce::String ((int) rate) + " Hz", (int) rate);
        rateBox.setSelectedId ((int) sr, juce::dontSendNotification);

        for (auto size : device->getAvailableBufferSizes())
            if (size >= BufferSizeTuner::minimumBufferSize)
                bufferBox.addItem (juce::String (size) + " samples (" + fmtMs (1000.0 * size / sr) + ")", size);
        bufferBox.setSelectedId (device->getCurrentBufferSizeSamples(), juce::dontSendNotification);
    }

    autoBuffer.setToggleState (engine.isAutoBufferSize(), juce::dontSendNotification);
}

void DevicePanel::updateStatus (const AudioEngine::Status& s)
{
    juce::String t;
    if (! s.deviceOpen)
        t << "No device open. ";
    if (s.message.isNotEmpty())
        t << s.message;
    statusText.setText (t, juce::dontSendNotification);
    statusText.setColour (juce::Label::textColourId, s.deviceOpen ? juce::Colours::white : warnRed);
}

void DevicePanel::paint (juce::Graphics& g)
{
    g.fillAll (bg);
}

void DevicePanel::resized()
{
    auto r = getLocalBounds().reduced (16);
    auto row = [&r] { auto x = r.removeFromTop (28); r.removeFromTop (8); return x; };

    auto place = [] (juce::Rectangle<int> rr, juce::Label& l, juce::Component& c)
    {
        l.setBounds (rr.removeFromLeft (120));
        c.setBounds (rr.removeFromLeft (juce::jmin (rr.getWidth(), 520)));
    };

    place (row(), modeLabel, modeBox);
    place (row(), inputLabel, inputBox);
    place (row(), outputLabel, outputBox);
    place (row(), rateLabel, rateBox);
    place (row(), bufferLabel, bufferBox);
    autoBuffer.setBounds (row().withTrimmedLeft (120).withWidth (400));
    statusText.setBounds (row().withHeight (28));
    notesText.setBounds (r.withTrimmedTop (4));
}

//==============================================================================
BottomBar::BottomBar (AudioEngine& e) : engine (e)
{
    addAndMakeVisible (inMeter);
    addAndMakeVisible (outMeter);

    for (auto* l : { &latencyText, &tierText, &xrunText })
    {
        l->setFont (juce::FontOptions (13.0f));
        addAndMakeVisible (*l);
    }
    latencyText.setJustificationType (juce::Justification::topLeft);
    latencyText.setTooltip ("Input/output latency are reported by the driver and may be inexact. "
                            "Virtual cables (e.g. VB-Cable) and the receiving app (Discord, OBS) add "
                            "latency this app cannot see.");

    bypassButton.setClickingTogglesState (true);
    bypassButton.setToggleState (engine.isBypassed(), juce::dontSendNotification);
    bypassButton.setTooltip ("Clean, zero-latency mic passthrough. (Phase 1 has no effect yet, so the path is always clean.)");
    bypassButton.onClick = [this] { engine.setBypassed (bypassButton.getToggleState()); };

    muteButton.setClickingTogglesState (true);
    muteButton.setColour (juce::TextButton::buttonOnColourId, warnRed.darker (0.2f));
    muteButton.setToggleState (engine.isMuted(), juce::dontSendNotification);
    muteButton.onClick = [this] { engine.setMuted (muteButton.getToggleState()); };

    stopAllButton.setEnabled (false);
    stopAllButton.setTooltip ("Stops all soundboard clips (soundboard arrives in Phase 5)");

    aboutButton.onClick = [] { showAboutBox(); };

    for (auto* b : { &bypassButton, &muteButton, &stopAllButton, &aboutButton })
        addAndMakeVisible (*b);
}

void BottomBar::update (const AudioEngine::Status& s)
{
    inMeter.setPeak (engine.getInputMeter().readAndReset());
    outMeter.setPeak (engine.getOutputMeter().readAndReset());

    muteButton.setToggleState (engine.isMuted(), juce::dontSendNotification);

    const auto& l = s.latency;
    juce::String lat;
    if (s.deviceOpen)
    {
        lat << "Input " << fmtMs (l.inputMs()) << " (" << l.inputSamples << ")   "
            << "App " << fmtMs (l.appMs()) << " (" << l.appSamples << ")   "
            << "Output " << fmtMs (l.outputMs()) << " (" << l.outputSamples << ")\n"
            << "Total " << fmtMs (l.totalMs()) << " (" << l.totalSamples() << " samples)  "
            << "- device values reported by the driver\n"
            << s.deviceType << "  |  " << juce::String ((int) s.sampleRate) << " Hz  |  buffer "
            << s.bufferSize << "  |  CPU " << juce::String (s.cpuLoad * 100.0, 1) << "%";
    }
    else
    {
        lat << "No audio device open";
    }
    latencyText.setText (lat, juce::dontSendNotification);

    if (l.isZeroAppLatency())
    {
        tierText.setText ("Zero app latency", juce::dontSendNotification);
        tierText.setColour (juce::Label::textColourId, okGreen);
    }
    else
    {
        tierText.setText ("+" + fmtMs (l.appMs()) + " from effect", juce::dontSendNotification);
        tierText.setColour (juce::Label::textColourId, juce::Colours::orange);
    }

    juce::String x;
    x << "Dropouts: " << s.xruns;
    if (! s.xrunsSupported)
        x << " (estimated)";
    if (s.xrunsRecently)
        x << "  - buffer is underrunning, increase buffer size";
    xrunText.setText (x, juce::dontSendNotification);
    xrunText.setColour (juce::Label::textColourId, s.xrunsRecently ? warnRed : textDim);
}

void BottomBar::paint (juce::Graphics& g)
{
    g.setColour (panel);
    g.fillRect (getLocalBounds());
    g.setColour (juce::Colour (0xff2c3038));
    g.drawHorizontalLine (0, 0.0f, (float) getWidth());
}

void BottomBar::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    inMeter.setBounds (r.removeFromLeft (22));
    r.removeFromLeft (4);
    outMeter.setBounds (r.removeFromLeft (22));
    r.removeFromLeft (12);

    auto buttons = r.removeFromRight (360);
    const int bw = buttons.getWidth() / 4;
    for (auto* b : { &bypassButton, &muteButton, &stopAllButton, &aboutButton })
        b->setBounds (buttons.removeFromLeft (bw).reduced (3, 18));

    auto right = r.removeFromRight (260);
    tierText.setBounds (right.removeFromTop (right.getHeight() / 2));
    xrunText.setBounds (right);
    latencyText.setBounds (r);
}

//==============================================================================
MainComponent::MainComponent (AudioEngine& e)
    : engine (e), bottomBar (e)
{
    auto* devices = new DevicePanel (engine);
    devicePanel = devices;

    const auto tabColour = bg;
    tabs.addTab ("Voice", tabColour,
                 new PlaceholderTab ("Effect catalogue + My Library (Pitch Shift) arrive in Phase 4.\n"
                                     "Right now the mic is passed straight through with zero app latency."), true);
    tabs.addTab ("Soundboard", tabColour, new PlaceholderTab ("Soundboard arrives in Phase 5."), true);
    tabs.addTab ("Input EQ", tabColour, new PlaceholderTab ("Input EQ arrives in Phase 3."), true);
    tabs.addTab ("Output EQ", tabColour, new PlaceholderTab ("Output EQ arrives in Phase 3."), true);
    tabs.addTab ("Devices", tabColour, devices, true);
    tabs.setCurrentTabIndex (4);
    tabs.setTabBarDepth (34);
    addAndMakeVisible (tabs);
    addAndMakeVisible (bottomBar);

    banner.setColour (juce::Label::backgroundColourId, juce::Colour (0xff5d4037));
    banner.setColour (juce::Label::textColourId, juce::Colours::white);
    banner.setJustificationType (juce::Justification::centred);
    banner.setText ("No virtual cable found, so the output is probably your speakers. The mic has been muted to "
                    "avoid feedback. Choose an output on the Devices tab, then click \"Mute mic\" to unmute.",
                    juce::dontSendNotification);
    addChildComponent (banner);

    setSize (1100, 720);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
}

void MainComponent::timerCallback()
{
    engine.tick();
    const auto status = engine.getStatus();
    bottomBar.update (status);
    if (devicePanel != nullptr)
        devicePanel->updateStatus (status);

    const bool showBanner = engine.wasAutoMutedForFeedback();
    if (banner.isVisible() != showBanner)
    {
        banner.setVisible (showBanner);
        resized();
    }
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (bg);
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    bottomBar.setBounds (r.removeFromBottom (96));
    if (banner.isVisible())
        banner.setBounds (r.removeFromTop (34));
    tabs.setBounds (r);
}

//==============================================================================
void showAboutBox()
{
    juce::String msg;
    msg << "VoiceChanger " << VC_VERSION_STRING << "\n"
        << "Low-latency voice changer and soundboard (Stage 1)\n\n"
        << "Built with " << juce::SystemStats::getJUCEVersion() << ", used under the GNU AGPLv3\n"
        << "Source code: https://github.com/Alik-Green/VoiceChanger\n\n"
        << "Third-party licences are listed in THIRD_PARTY_LICENSES.txt.";

    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "About VoiceChanger", msg);
}

} // namespace vc::ui
