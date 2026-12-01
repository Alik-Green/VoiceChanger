#include "MixerPanel.h"

#include "core/DeviceModePolicy.h"
#include "core/InputHealth.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
constexpr const char* dragPrefix = "vc-app:";

juce::String kindLabel (const AudioEngine::ChannelInfo& c)
{
    if (c.master)
        return "MASTER";
    const auto n = juce::String (c.id).fromFirstOccurrenceOf ("_", false, false).getIntValue();
    return (c.input ? "IN " : "OUT ") + juce::String (n).paddedLeft ('0', 2);
}

juce::String dbText (double db)
{
    if (db <= -59.95)
        return "-inf dB";
    return (db > 0.05 ? "+" : "") + juce::String (db, 1) + " dB";
}
} // namespace

//==============================================================================
/** An app on a channel: drag it to another row, click for its menu. */
class MixerPanel::AppChip final : public juce::Component,
                                  public juce::SettableTooltipClient
{
public:
    AppChip (MixerPanel& p, AudioEngine::AppInfo a, bool master) : panel (p), info (std::move (a)), onMaster (master)
    {
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        setTitle (info.name);
        juce::String tip = info.name + " (" + info.exe + ")";
        if (! info.playing)
            tip << ". Not playing sound right now: it goes to this channel when it starts";
        else if (info.status.isNotEmpty())
            tip << ". " << info.status;
        else if (! onMaster)
            tip << (info.alsoMaster ? ". Through this channel, and it also plays normally" : ". Heard through this channel only");
        else if (info.captured)
            tip << ". Through Master";
        else
            tip << ". Plays normally through Windows";
        tip << ". Drag it onto another channel; click for options.";
        setTooltip (tip);
    }

    int getIdealWidth() const
    {
        return juce::GlyphArrangement::getStringWidthInt (Theme::get().small(), info.name) + 34 + (info.alsoMaster && ! onMaster ? 14 : 0);
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const bool hot = isMouseOver();
        g.setColour (hot ? col (Role::hover) : col (Role::raised));
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, 5.0f, 1.0f);
        // Status LED: green = playing through VoiceChanger, amber = a capture
        // problem, grey = not playing (or plays normally on Master).
        auto led = r.removeFromLeft (20.0f).withSizeKeepingCentre (7.0f, 7.0f);
        const auto ledCol = ! info.playing ? col (Role::textDisabled)
                          : info.status.isNotEmpty() ? col (Role::warning)
                          : info.captured ? col (Role::success)
                                          : col (Role::textSecondary);
        g.setColour (ledCol);
        g.fillEllipse (led);
        if (info.alsoMaster && ! onMaster)
        {
            auto m = r.removeFromRight (16.0f);
            g.setColour (col (Role::textSecondary));
            g.setFont (Theme::get().mono (10.0f, true));
            g.drawText ("+M", m, juce::Justification::centredLeft);
        }
        g.setColour (info.playing ? col (Role::text) : col (Role::textSecondary));
        g.setFont (Theme::get().small());
        g.drawText (info.name, r.withTrimmedRight (6.0f), juce::Justification::centredLeft, true);
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() > 4 && ! panel.isDragAndDropActive())
            panel.startDragging (juce::String (dragPrefix) + info.exe, this);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked())
            panel.showAppMenu (info, this);
    }

    MixerPanel& panel;
    AudioEngine::AppInfo info;
    bool onMaster;
};

//==============================================================================
/** One channel: strip | device | graph | apps. */
class MixerPanel::Row final : public juce::Component,
                              public juce::DragAndDropTarget
{
public:
    Row (MixerPanel& p, const AudioEngine::ChannelInfo& c) : panel (p), info (c)
    {
        kind.setText (kindLabel (c));
        name.setText (c.name);
        name.setTip (c.master ? "Apps that aren't on a channel" : c.name);
        for (auto* l : { &deviceCaption, &graphCaption, &appsCaption })
            l->setColourRole ((int) Role::textSecondary);
        for (auto* l : { &deviceStatus, &graphInfo, &appsHint })
        {
            l->setColourRole ((int) Role::textSecondary);
            l->setJustification (juce::Justification::topLeft);
        }
        deviceCaption.setText (c.master ? "PLAYS ON" : c.input ? "RECORDS FROM" : "PLAYS ON");
        gainText.setJustification (juce::Justification::centred);
        gainText.setColourRole ((int) Role::textSecondary);
        fader.setTitle (c.name + " volume");
        fader.setTooltip ("Channel volume, after its graph. Double-click: 0 dB.");
        fader.setValue (c.gainDb, juce::dontSendNotification);
        meter.setShowScale (false);
        mute.setCompact (true);
        mute.setOnColourRole ((int) Role::danger);
        mute.setTooltip (c.id == "in_1" ? "Mute the microphone (the soundboard still plays)" : "Mute this channel");
        mute.setToggleState (c.muted, juce::dontSendNotification);
        menu.setTitle ("Channel options");
        menu.setTooltip ("Rename, remove, edit the graph");
        device.setTitle (c.name + " device");
        graph.setTitle (c.name + " graph");
        graph.setTooltip ("The My Library graph this channel runs: everything on the channel (" + juce::String (c.input ? "the device and its apps" : "the voice and its apps") + ") goes through it");
        graph.setPlaceholder ("Unsaved graph");
        edit.setTooltip ("Edit this graph in the Graph view");
        for (auto* comp : std::initializer_list<juce::Component*> { &kind, &name, &gainText, &fader, &meter, &mute, &menu,
                                                                   &deviceCaption, &device, &deviceStatus, &graphCaption,
                                                                   &graph, &edit, &graphInfo, &appsCaption, &appsHint })
            addAndMakeVisible (comp);
        if (c.master)
        {
            takeOver.setTooltip ("Like SteelSeries Sonar: every app plays through VoiceChanger. Apps on Master are recorded, muted in Windows "
                                 "and played on Master's device, through Master's graph and volume. Turn it off (or quit) and every app "
                                 "plays normally again.");
            addAndMakeVisible (takeOver);
        }
    }

    bool selected() const { return panel.engine.getEditChannel() == info.id; }

    void paint (juce::Graphics& g) override
    {
        const auto& m = metrics();
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float rad = (float) m.radiusCard;
        g.setColour (col (Role::panel));
        g.fillRoundedRectangle (r, rad);
        if (selected())
        {
            g.setColour (col (Role::accent).withAlpha (0.07f));
            g.fillRoundedRectangle (r, rad);
            g.setColour (col (Role::accent));
            g.drawRoundedRectangle (r.reduced (0.5f), rad, 1.5f);
        }
        else
        {
            g.setColour (col (Role::divider));
            g.drawRoundedRectangle (r, rad, 1.0f);
        }
        // Recessed boxes, like the panels of a desk.
        for (auto box : { deviceBox, graphBox, appsBox })
        {
            g.setColour (col (Role::window));
            g.fillRoundedRectangle (box.toFloat(), (float) m.radiusControl);
            g.setColour (col (Role::divider).withAlpha (0.6f));
            g.drawRoundedRectangle (box.toFloat().reduced (0.5f), (float) m.radiusControl, 1.0f);
        }
        if (dropHover)
        {
            g.setColour (col (Role::accent).withAlpha (0.15f));
            g.fillRoundedRectangle (appsBox.toFloat(), (float) m.radiusControl);
            g.setColour (col (Role::accent));
            g.drawRoundedRectangle (appsBox.toFloat().reduced (1.0f), (float) m.radiusControl, 2.0f);
        }
        const auto hue = info.master ? col (Role::accent) : info.input ? col (Role::trackMic) : col (Role::trackOutput);
        drawIcon (g, info.master ? Icon::layers : info.input ? Icon::mic : Icon::speaker, iconArea.toFloat(), hue);
    }

    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds().reduced (m.space3, m.space2);

        // Strip
        auto strip = r.removeFromLeft (196);
        auto top = strip.removeFromTop (m.captionHeight);
        iconArea = top.removeFromLeft (16).withSizeKeepingCentre (14, 14);
        top.removeFromLeft (m.space1);
        menu.setBounds (top.removeFromRight (top.getHeight() + 4));
        kind.setBounds (top);
        name.setBounds (strip.removeFromTop (m.inputHeight - 6));
        strip.removeFromTop (m.space1);
        fader.setBounds (strip.removeFromLeft (38));
        strip.removeFromLeft (m.space1);
        meter.setBounds (strip.removeFromLeft (16).reduced (0, 4));
        strip.removeFromLeft (m.space2);
        auto col_ = strip;
        gainText.setBounds (col_.removeFromTop (m.captionHeight));
        col_.removeFromTop (m.space1);
        mute.setBounds (col_.removeFromTop (28).withSizeKeepingCentre (juce::jmin (col_.getWidth(), 56), 28));
        r.removeFromLeft (m.space3);

        // Boxes
        const int rest = r.getWidth();
        deviceBox = r.removeFromLeft (juce::jlimit (180, 320, rest * 30 / 100));
        r.removeFromLeft (m.space2);
        graphBox = r.removeFromLeft (juce::jlimit (170, 280, rest * 24 / 100));
        r.removeFromLeft (m.space2);
        appsBox = r;

        auto d = deviceBox.reduced (m.space2);
        deviceCaption.setBounds (d.removeFromTop (m.captionHeight));
        device.setBounds (d.removeFromTop (m.inputHeight));
        d.removeFromTop (m.space1);
        if (renameMic.isVisible())
            renameMic.setBounds (d.removeFromBottom (m.inputHeight - 4).withWidth (juce::jmin (d.getWidth(), renameMic.getIdealWidth())));
        deviceStatus.setBounds (d);

        auto gb = graphBox.reduced (m.space2);
        graphCaption.setBounds (gb.removeFromTop (m.captionHeight));
        graph.setBounds (gb.removeFromTop (m.inputHeight));
        gb.removeFromTop (m.space1);
        edit.setBounds (gb.removeFromTop (m.inputHeight - 4).withWidth (juce::jmin (gb.getWidth(), edit.getIdealWidth())));
        gb.removeFromTop (m.space1);
        graphInfo.setBounds (gb);

        auto a = appsBox.reduced (m.space2);
        auto head = a.removeFromTop (takeOver.isVisible() ? m.inputHeight - 4 : m.captionHeight);
        if (takeOver.isVisible())
            takeOver.setBounds (head.removeFromRight (juce::jmin (head.getWidth() * 2 / 3, takeOver.getIdealWidth())));
        appsCaption.setBounds (head);
        a.removeFromTop (m.space1);
        // Chips flow left to right, wrapping.
        int x = a.getX(), y = a.getY();
        const int h = 26;
        for (auto* chip : chips)
        {
            const int w = juce::jmin (chip->getIdealWidth(), a.getWidth());
            if (x + w > a.getRight() && x > a.getX())
            {
                x = a.getX();
                y += h + m.space1;
            }
            chip->setBounds (x, y, w, h);
            chip->setVisible (y + h <= a.getBottom() + 2);
            x += w + m.space1;
        }
        appsHint.setBounds (chips.isEmpty() ? a : juce::Rectangle<int>());
    }

    static int idealHeight() { return 148; }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked())
            panel.selectChannel (info.id);
    }

    // Drag and drop of apps
    bool isInterestedInDragSource (const SourceDetails& s) override
    {
        return s.description.toString().startsWith (dragPrefix);
    }
    void itemDragEnter (const SourceDetails&) override { dropHover = true; repaint(); }
    void itemDragExit (const SourceDetails&) override { dropHover = false; repaint(); }
    void itemDropped (const SourceDetails& s) override
    {
        dropHover = false;
        repaint();
        panel.dropApp (s.description.toString().fromFirstOccurrenceOf (dragPrefix, false, false), info.id);
    }

    MixerPanel& panel;
    AudioEngine::ChannelInfo info;
    TextLabel kind { {}, TextLabel::Style::caps }, name { {}, TextLabel::Style::body }, gainText { {}, TextLabel::Style::small },
        deviceCaption { {}, TextLabel::Style::caps }, deviceStatus { {}, TextLabel::Style::small },
        graphCaption { "GRAPH", TextLabel::Style::caps }, graphInfo { {}, TextLabel::Style::small },
        appsCaption { "APPS", TextLabel::Style::caps }, appsHint { {}, TextLabel::Style::small };
    Fader fader { false, -60.0, 12.0, 0.0, 0.1 };
    Meter meter { Meter::Orientation::vertical, true };
    ToggleChip mute { "M" };
    PushButton menu { {}, PushButton::Kind::ghost, Icon::more };
    Dropdown device, graph;
    PushButton edit { "Edit graph", PushButton::Kind::ghost, Icon::graph };
    PushButton renameMic { "Name the mic...", PushButton::Kind::ghost, Icon::edit };
    ToggleChip takeOver { "Take over all audio", Icon::layers };
    juce::OwnedArray<AppChip> chips;
    juce::Rectangle<int> iconArea, deviceBox, graphBox, appsBox;
    bool dropHover = false;
};

//==============================================================================
MixerPanel::MixerPanel (AudioEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    title.setColourRole ((int) Role::textSecondary);
    subtitle.setColourRole ((int) Role::textSecondary);
    addButton.setTooltip ("Add an input channel (another mic, a line in, a virtual cable) or an output channel (headphones, a second cable)");
    addButton.onClick = [this] { showAddMenu(); };
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    for (auto* c : std::initializer_list<juce::Component*> { &title, &subtitle, &addButton, &viewport })
        addAndMakeVisible (c);
}

MixerPanel::~MixerPanel() = default;

void MixerPanel::setPreview (std::optional<vmic::Cable> c)
{
    preview = true;
    vmic::setPreview (std::move (c));
    outputFor = "\x01";
    builtKey = {};
}

std::vector<AudioEngine::ChannelInfo> MixerPanel::ordered (std::vector<AudioEngine::ChannelInfo> l)
{
    std::stable_sort (l.begin(), l.end(), [] (const auto& a, const auto& b)
    {
        const auto rank = [] (const AudioEngine::ChannelInfo& c) { return c.master ? 0 : c.input ? 1 : 2; };
        return rank (a) < rank (b);
    });
    return l;
}

juce::String MixerPanel::micHealthText (const AudioEngine::Status& s, int& role) const
{
    const bool loopback = DeviceModePolicy::looksLikeLoopbackInput (s.inputDevice.toStdString());
    const auto advice = InputHealth::advise (s.inputHealth, loopback);
    juce::String text = advice.title;
    role = advice.isProblem ? (int) Role::danger : (int) Role::textSecondary;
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
        text = "Push to talk: hold the key to send your voice. " + text;
    return text;
}

juce::String MixerPanel::routingText (const AudioEngine::ChannelInfo& c, const AudioEngine::Status& s) const
{
    if (c.id != "out_1")
        return c.status;
    if (cable.found)
    {
        auto mic = cable.recordingName.isNotEmpty() ? cable.recordingName : juce::String ("CABLE Output");
        return "Virtual mic: connected to \"" + cable.playbackName + "\". In Discord, OBS or games choose \"" + mic + "\" as the microphone.";
    }
    const auto out = s.outputDevice;
    if (DeviceModePolicy::looksLikeVirtualCable (out.toStdString()))
        return "Plays into \"" + out + "\": other apps choose that cable's recording side as their microphone.";
    return out.isEmpty() ? juce::String ("No output device.")
                         : "Not a virtual cable: other apps can't use it as a mic. Install VB-CABLE and choose CABLE Input here.";
}

juce::String MixerPanel::deviceStatus (const AudioEngine::ChannelInfo& c, const AudioEngine::Status& s, int& role) const
{
    role = (int) Role::textSecondary;
    if (c.id == "in_1")
        return micHealthText (s, role);
    if (c.id == "out_1")
    {
        if (cable.found)
            role = (int) Role::success;
        return routingText (c, s);
    }
    if (c.master)
    {
        if (! apps::isCaptureSupported() && ! preview)
            return "Apps play normally. Putting apps on channels needs Windows 10 version 2004 or later.";
        if (! engine.isTakeOver())
            return "Apps here play normally through Windows. Turn on \"Take over all audio\" to run them through Master.";
        if (c.device.isEmpty())
        {
            role = (int) Role::warning;
            return "Choose where Master plays.";
        }
        role = c.running ? (int) Role::success : (int) Role::warning;
        return c.running ? "Every app plays through VoiceChanger." : c.status;
    }
    if (! c.running && c.device.isNotEmpty())
        role = (int) Role::warning;
    return c.status;
}

void MixerPanel::rebuild (const AudioEngine::Status& s)
{
    const auto scroll = viewport.getViewPositionY();
    const auto infos = ordered (engine.getChannels());
    auto appList = engine.getApps();
    if (preview)   // screenshots: nothing is really recorded, show it as it looks on Windows
        for (auto& a : appList)
        {
            a.status = {};
            a.captured = a.playing && (! a.channel.empty() || engine.isTakeOver());
        }
    auto& lib = engine.getLibrary();

    std::vector<DropdownItem> graphItems;
    for (const auto* v : lib.all())
        graphItems.push_back ({ v->id, v->name, v->builtin ? "Starters" : "My graphs", true, {} });

    auto* type = engine.getDeviceManager().getCurrentDeviceTypeObject();
    const auto micNames = preview || type == nullptr ? juce::StringArray (s.inputDevice) : type->getDeviceNames (true);
    const auto outNames = preview || type == nullptr ? juce::StringArray (s.outputDevice) : type->getDeviceNames (false);
    juce::StringArray extraIn, extraOut;
    bool listedIn = false, listedOut = false;

    rows.clear();
    int index = 0;
    for (const auto& c : infos)
    {
        auto* row = rows.add (new Row (*this, c));
        const std::string id = c.id;
        juce::Component::SafePointer<MixerPanel> safe (this);

        // Strip
        row->meter.setSource (engine.getChannelMeter (id));
        if (preview)
        {
            static constexpr float demo[] = { -14.0f, -9.0f, -18.0f, -11.0f, -24.0f };
            row->meter.setSource (nullptr);
            row->meter.setDemoLevels (demo[index % 5], demo[index % 5] - 1.5f);
        }
        row->gainText.setText (dbText (c.gainDb));
        auto* rowRaw = row;
        row->fader.onValueChange = [this, id, rowRaw]
        {
            engine.setChannelGain (id, (float) rowRaw->fader.getValue());
            rowRaw->gainText.setText (dbText (rowRaw->fader.getValue()));
        };
        row->mute.onClick = [this, id, rowRaw] { engine.setChannelMute (id, rowRaw->mute.getToggleState()); };
        row->menu.onClick = [this, id, rowRaw] { showRowMenu (id, &rowRaw->menu); };

        // Device
        std::vector<DropdownItem> devs;
        juce::String selectedDevice = c.device;
        if (c.id == "in_1" || c.id == "out_1")
        {
            const bool in = c.input;
            selectedDevice = in ? engine.getChosenDevices().inputDevice : engine.getChosenDevices().outputDevice;
            if (selectedDevice.isEmpty())
                selectedDevice = in ? s.inputDevice : s.outputDevice;
            for (const auto& n : in ? micNames : outNames)
                devs.push_back ({ n, n, {}, true,
                                  in ? (DeviceModePolicy::looksLikeLoopbackInput (n.toStdString()) ? "not a microphone" : "")
                                     : (DeviceModePolicy::looksLikeVirtualCable (n.toStdString()) ? "virtual mic" : "") });
            row->device.setTooltip (in ? "Your microphone (also in Settings > Audio)"
                                       : "Where your voice plays: choose a virtual cable (CABLE Input) to use it as a mic in Discord or games");
            row->device.onChange = [safe, in] (const juce::String& dev)
            {
                juce::Timer::callAfterDelay (40, [safe, in, dev]   // after the popup has closed: opening a device blocks briefly
                {
                    if (safe == nullptr)
                        return;
                    if (in)
                        safe->engine.setInputDevice (dev);
                    else
                        safe->engine.setOutputDevice (dev);
                    safe->builtKey = {};
                });
            };
        }
        else
        {
            auto& names = c.input ? extraIn : extraOut;
            auto& listed = c.input ? listedIn : listedOut;
            if (! listed)
            {
                names = preview ? juce::StringArray { "Line In (USB Audio)", "Headphones (USB Audio)", "Speakers (Realtek(R) Audio)" }
                                : engine.getChannelDevices (c.input);
                listed = true;
            }
            for (const auto& n : names)
                devs.push_back ({ n, n, {}, true, {} });
            row->device.setTooltip (c.master ? "Where Master plays the apps while \"Take over all audio\" is on: your speakers or headphones"
                                    : c.input ? "The device this channel records" : "The device this channel plays on");
            row->device.onChange = [safe, id] (const juce::String& dev)
            {
                juce::Timer::callAfterDelay (40, [safe, id, dev]
                {
                    if (safe == nullptr)
                        return;
                    safe->engine.setChannelDevice (id, dev);
                    safe->builtKey = {};
                });
            };
        }
        if (selectedDevice.isNotEmpty() && std::none_of (devs.begin(), devs.end(), [&] (const DropdownItem& i) { return i.id == selectedDevice; }))
            devs.insert (devs.begin(), { selectedDevice, selectedDevice, {}, true, "not connected" });
        row->device.setItems (devs);
        row->device.setPlaceholder ("Choose a device...");
        row->device.setSelectedId (selectedDevice);
        int role = 0;
        const auto status = deviceStatus (c, s, role);
        row->deviceStatus.setText (status);
        row->deviceStatus.setTip (status);
        row->deviceStatus.setColourRole (role);
        if (c.id == "out_1" && cable.found)
        {
            row->addAndMakeVisible (row->renameMic);
            row->renameMic.setTooltip ("Give the virtual microphone your own name (\"VoiceChanger Mic\"), as Discord and games list it. "
                                       "Windows asks for administrator rights once.");
            row->renameMic.onClick = [this] { renameVirtualMic(); };
        }

        // Graph
        auto items = graphItems;
        if (c.graphId.empty())
            items.insert (items.begin(), { "", "Unsaved graph", "This channel", false, {} });
        row->graph.setItems (items);
        row->graph.setSelectedId (juce::String (c.graphId));
        row->graph.onChange = [safe, id] (const juce::String& g)
        {
            juce::MessageManager::callAsync ([safe, id, g]
            {
                if (safe == nullptr || g.isEmpty())
                    return;
                const auto error = safe->engine.assignGraph (id, g.toStdString());
                if (error.isNotEmpty())
                    safe->dialogs.message ("Couldn't use that graph", error);
                if (safe->onGraphChanged)
                    safe->onGraphChanged();
                safe->builtKey = {};
            });
        };
        row->edit.onClick = [this, id]
        {
            engine.setEditChannel (id);
            if (onOpenGraph)
                onOpenGraph();
        };
        juce::String gInfo;
        if (s.sampleRate > 0.0)
            gInfo << "Latency " << juce::String (c.latencySamples * 1000.0 / s.sampleRate, 1) << " ms";
        if (c.bridgeMs > 0.05)
            gInfo << (gInfo.isEmpty() ? "" : ", ") << "+" << juce::String (c.bridgeMs, 1) << " ms clock bridge";
        if (c.master)
            gInfo << (gInfo.isEmpty() ? "" : ". ") << "Runs the apps on Master while \"Take over all audio\" is on.";
        row->graphInfo.setText (gInfo);

        // Apps
        int count = 0;
        for (const auto& a : appList)
        {
            const bool here = c.master ? a.channel.empty() : a.channel == id;
            if (! here || (c.master && ! a.playing))
                continue;
            auto* chip = row->chips.add (new AppChip (*this, a, c.master));
            row->addAndMakeVisible (chip);
            ++count;
        }
        if (c.master)
        {
            row->takeOver.setToggleState (engine.isTakeOver(), juce::dontSendNotification);
            row->takeOver.setEnabled (apps::isCaptureSupported() || preview);
            row->takeOver.onClick = [this, rowRaw] { engine.setTakeOver (rowRaw->takeOver.getToggleState()); builtKey = {}; };
            row->appsCaption.setText ("APPS ON MASTER");
            row->appsHint.setText (count == 0 ? "Apps playing sound appear here. Drag one onto a channel to run it through that channel's graph."
                                              : juce::String());
        }
        else
            row->appsHint.setText (c.input ? "Drag an app here to record it into this channel, like a second microphone."
                                           : "Drag an app here (a game, Spotify, Discord) to play it through this channel and its graph.");
        list.addAndMakeVisible (row);
        ++index;
    }
    resized();
    viewport.setViewPosition (0, scroll);
}

void MixerPanel::tick (const AudioEngine::Status& s)
{
    ++ticks;
    if (s.outputDevice != outputFor)
    {
        outputFor = s.outputDevice;
        cable = vmic::find (s.outputDevice);
        builtKey = {};
    }
    bool busy = isDragAndDropActive();
    for (auto* r : rows)
        busy = busy || r->device.isPopupOpen() || r->graph.isPopupOpen() || r->fader.isMouseButtonDown();
    const auto key = juce::String ((juce::int64) engine.getChannelsChangeCounter()) + "|" + juce::String ((juce::int64) engine.getAppsChangeCounter())
                     + "|" + juce::String ((juce::int64) engine.getLibrary().getChangeCounter()) + "|" + juce::String (engine.getEditChannel())
                     + "|" + (engine.isTakeOver() ? "T" : "") + "|" + s.inputDevice + "|" + s.outputDevice;
    if (! busy && key != builtKey)
    {
        builtKey = key;
        rebuild (s);
        return;
    }
    // Live: meters, volumes, mutes, status lines.
    const auto infos = engine.getChannels();
    for (auto* r : rows)
    {
        r->meter.tick();
        for (const auto& c : infos)
            if (c.id == r->info.id)
            {
                if (! r->fader.isMouseButtonDown() && std::abs (r->fader.getValue() - c.gainDb) > 0.05)
                {
                    r->fader.setValue (c.gainDb, juce::dontSendNotification);
                    r->gainText.setText (dbText (c.gainDb));
                }
                r->mute.setToggleState (c.muted, juce::dontSendNotification);
                if (ticks % 6 == 0)
                {
                    int role = 0;
                    const auto text = deviceStatus (c, s, role);
                    if (text != r->deviceStatus.getText())
                    {
                        r->deviceStatus.setText (text);
                        r->deviceStatus.setTip (text);
                    }
                    r->deviceStatus.setColourRole (role);
                }
            }
    }
}

void MixerPanel::selectChannel (const std::string& id)
{
    if (engine.getEditChannel() == id)
        return;
    engine.setEditChannel (id);
    if (onGraphChanged)
        onGraphChanged();
    for (auto* r : rows)
        r->repaint();
}

void MixerPanel::dropApp (const juce::String& exe, const std::string& channelId)
{
    if (exe.isEmpty())
        return;
    if (channelId != AudioEngine::masterId && ! apps::isCaptureSupported() && ! preview)
    {
        dialogs.message ("Needs a newer Windows", "Playing an app through a channel records it with process loopback, which needs Windows 10 "
                                                  "version 2004 or later.");
        return;
    }
    if (! engine.assignApp (exe, channelId == AudioEngine::masterId ? std::string() : channelId))
        dialogs.message ("Couldn't move " + apps::displayName (exe), "Up to 16 apps can be on channels at once.");
    builtKey = {};
}

void MixerPanel::showAppMenu (const AudioEngine::AppInfo& app, juce::Component* anchor)
{
    const auto infos = ordered (engine.getChannels());
    juce::PopupMenu menu;
    menu.addSectionHeader (app.name);
    juce::PopupMenu move;
    for (size_t i = 0; i < infos.size(); ++i)
    {
        const auto& c = infos[i];
        const bool current = c.master ? app.channel.empty() : app.channel == c.id;
        move.addItem (100 + (int) i, c.master ? juce::String ("Master (plays normally)") : c.name + (c.input ? " (input)" : ""), ! current, current);
    }
    menu.addSubMenu ("Move to", move);
    if (! app.channel.empty())
        menu.addItem (2, engine.isTakeOver() ? "Also send it to Master" : "Also keep playing it normally (don't mute it in Windows)",
                      true, app.alsoMaster);
    juce::PopupMenu dev;
    dev.addItem (200, "Windows default");
    const auto outs = engine.getChannelDevices (false);
    for (int i = 0; i < outs.size(); ++i)
        dev.addItem (300 + i, outs[i]);
    menu.addSubMenu ("Play the app itself on", dev, app.playing);
    if (app.status.isNotEmpty())
    {
        menu.addSeparator();
        menu.addItem (-1, app.status, false, false);
    }
    std::vector<std::string> ids;
    for (const auto& c : infos)
        ids.push_back (c.id);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
                        [safe = juce::Component::SafePointer<MixerPanel> (this), app, ids, outs] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r >= 100 && r - 100 < (int) ids.size())
                                safe->dropApp (app.exe, ids[(size_t) r - 100]);
                            else if (r == 2)
                                safe->engine.setAppAlsoMaster (app.exe, ! app.alsoMaster);
                            else if (r == 200 || (r >= 300 && r - 300 < outs.size()))
                            {
                                const auto error = apps::setAppOutputDevice (app.exe, r == 200 ? juce::String() : outs[r - 300]);
                                if (error.isNotEmpty())
                                    safe->dialogs.message ("Couldn't move " + app.name, error);
                            }
                            safe->builtKey = {};
                        });
}

void MixerPanel::showAddMenu()
{
    int ins = 0, outs = 0;
    for (const auto& c : engine.getChannels())
        if (! c.master)
            (c.input ? ins : outs) += 1;
    juce::PopupMenu menu;
    menu.addSectionHeader ("Each channel runs its own graph");
    menu.addItem (1, "Input channel: another microphone, line in or virtual cable", ins < AudioEngine::kMaxChannels);
    menu.addItem (2, "Output channel: headphones, speakers, a second virtual cable", outs < AudioEngine::kMaxChannels - 1);
    menu.addSeparator();
    menu.addItem (-1, "Apps: drag them from Master onto a channel", false, false);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addButton),
                        [safe = juce::Component::SafePointer<MixerPanel> (this)] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            const bool input = r == 1;
                            safe->dialogs.prompt (input ? "New input channel" : "New output channel", "Name",
                                                  input ? "Second mic" : "Headphones", "Add",
                                                  [safe, input] (const juce::String& name)
                                                  {
                                                      if (safe == nullptr)
                                                          return;
                                                      if (safe->engine.addChannel (input, name).empty())
                                                          safe->dialogs.message ("Can't add a channel", "All channel slots are in use.");
                                                      safe->builtKey = {};
                                                  });
                        });
}

void MixerPanel::showRowMenu (const std::string& id, juce::Component* anchor)
{
    std::optional<AudioEngine::ChannelInfo> info;
    for (const auto& c : engine.getChannels())
        if (c.id == id)
            info = c;
    if (! info)
        return;
    const bool fixed = info->main || info->master;
    juce::PopupMenu menu;
    menu.addSectionHeader (info->name);
    menu.addItem (3, "Edit its graph");
    menu.addItem (1, "Rename...", ! fixed);
    menu.addSeparator();
    menu.addItem (2, "Remove this channel...", ! fixed);
    if (fixed)
        menu.addItem (-1, info->master ? "Master can't be removed" : "The main channels can't be removed", false, false);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
                        [safe = juce::Component::SafePointer<MixerPanel> (this), id, name = info->name] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r == 3)
                            {
                                safe->engine.setEditChannel (id);
                                if (safe->onOpenGraph)
                                    safe->onOpenGraph();
                            }
                            else if (r == 1)
                                safe->dialogs.prompt ("Rename channel", "Name", name, "Rename", [safe, id] (const juce::String& n)
                                {
                                    if (safe != nullptr)
                                        safe->engine.renameChannel (id, n);
                                });
                            else if (r == 2)
                                safe->dialogs.confirm ("Remove \"" + name + "\"?",
                                                       "The channel and its device setting are removed; its apps go back to Master. "
                                                       "Its graph stays in My Library.",
                                                       "Remove", [safe, id]
                                                       {
                                                           if (safe != nullptr)
                                                               safe->engine.removeChannel (id);
                                                       }, true);
                        });
}

void MixerPanel::renameVirtualMic()
{
    if (! cable.found)
        return;
    const auto current = cable.recordingDesc.isNotEmpty() ? cable.recordingDesc : juce::String ("CABLE Output");
    dialogs.prompt ("Name the virtual microphone", "Name shown in Discord, OBS and games",
                    current.startsWith ("CABLE") ? juce::String ("VoiceChanger Mic") : current, "Rename",
                    [safe = juce::Component::SafePointer<MixerPanel> (this), c = cable] (const juce::String& n)
                    {
                        if (safe == nullptr)
                            return;
                        vmic::rename (c, n.trim(), [safe] (juce::String error)
                        {
                            if (safe == nullptr)
                                return;
                            if (error.isNotEmpty())
                                safe->dialogs.message ("The name wasn't changed", error);
                            safe->outputFor = "\x01";   // look it up again
                            safe->builtKey = {};
                        });
                    });
}

void MixerPanel::paint (juce::Graphics& g)
{
    const auto& m = metrics();
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (headArea.toFloat(), (float) m.radiusCard);
}

void MixerPanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    headArea = r.removeFromTop (m.rowHeight + m.space2);
    auto head = headArea.reduced (m.space3, m.space1);
    addButton.setBounds (head.removeFromRight (addButton.getIdealWidth()).withSizeKeepingCentre (addButton.getIdealWidth(), m.inputHeight));
    head.removeFromRight (m.space2);
    title.setBounds (head.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (Theme::get().mono (m.fontSmall, true), title.getText()) + m.space6));
    subtitle.setBounds (head);
    r.removeFromTop (m.space2);
    viewport.setBounds (r);
    const int rowH = Row::idealHeight();
    const int w = r.getWidth() - (rows.size() * (rowH + m.space2) > r.getHeight() ? viewport.getScrollBarThickness() + 2 : 0);
    int y = 0;
    for (auto* row : rows)
    {
        row->setBounds (0, y, w, rowH);
        y += rowH + m.space2;
    }
    list.setSize (w, juce::jmax (y, 1));
}

} // namespace vc::ui
