#include "MixerPanel.h"

#include "core/DeviceModePolicy.h"
#include "core/InputHealth.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
constexpr const char* dragPrefix = "vc-app:";
using Kind = AudioEngine::ChannelKind;

juce::String kindLabel (const AudioEngine::ChannelInfo& c)
{
    if (c.master)
        return "MASTER";
    const auto n = juce::String (c.id).fromFirstOccurrenceOf ("_", false, false).getIntValue();
    return (c.kind == Kind::input ? "IN " : c.kind == Kind::apps ? "APPS " : "OUT ") + juce::String (n).paddedLeft ('0', 2);
}

juce::String dbText (double db)
{
    if (db <= -59.95)
        return "-inf dB";
    return (db > 0.05 ? "+" : "") + juce::String (db, 1) + " dB";
}
} // namespace

//==============================================================================
/** An app on an app channel: drag it to another row, click for its menu. */
class MixerPanel::AppChip final : public juce::Component,
                                  public juce::SettableTooltipClient
{
public:
    AppChip (MixerPanel& p, AudioEngine::AppInfo a, const juce::String& channelName) : panel (p), info (std::move (a))
    {
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        setTitle (info.name);
        juce::String tip = info.name + " (" + info.exe + ")";
        if (! info.playing)
            tip << ". Not playing sound right now: it goes to " << channelName << " when it starts";
        else if (info.status.isNotEmpty())
            tip << ". " << info.status;
        else if (info.captured)
            tip << (info.sounding ? ". Its sound is coming through " : ". Recorded, but silent right now, on ") << channelName;
        else
            tip << ". Plays normally through Windows (" << channelName << " isn't sent to any output)";
        tip << ". Drag it onto another channel; click for options.";
        setTooltip (tip);
    }

    int getIdealWidth() const
    {
        return juce::GlyphArrangement::getStringWidthInt (Theme::get().small(), info.name) + 34;
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const bool hot = isMouseOver();
        g.setColour (hot ? col (Role::hover) : col (Role::raised));
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, 5.0f, 1.0f);
        // Status LED: green = its sound is coming through VoiceChanger, green
        // ring = recorded but silent right now, amber = a capture problem,
        // grey = not playing or playing normally through Windows.
        auto led = r.removeFromLeft (20.0f).withSizeKeepingCentre (8.0f, 8.0f);
        if (info.captured && info.status.isEmpty() && ! info.sounding)
        {
            g.setColour (col (Role::success));
            g.drawEllipse (led.reduced (0.75f), 1.5f);
        }
        else
        {
            const auto ledCol = ! info.playing ? col (Role::textDisabled)
                              : info.status.isNotEmpty() ? col (Role::warning)
                              : info.sounding ? col (Role::success)
                                              : col (Role::textSecondary);
            g.setColour (ledCol);
            g.fillEllipse (led);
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
};

//==============================================================================
/** One channel: strip | device or apps | where it is heard (outputs: what feeds it). */
class MixerPanel::Row final : public juce::Component,
                              public juce::DragAndDropTarget
{
public:
    Row (MixerPanel& p, const AudioEngine::ChannelInfo& c) : panel (p), info (c)
    {
        kind.setText (kindLabel (c));
        name.setText (c.name);
        name.setTip (c.master ? "Every app that isn't on another app channel" : c.name);
        for (auto* l : { &firstCaption, &secondCaption })
            l->setColourRole ((int) Role::textSecondary);
        for (auto* l : { &firstText, &secondText })
        {
            l->setColourRole ((int) Role::textSecondary);
            l->setJustification (juce::Justification::topLeft);
        }
        firstCaption.setText (c.kind == Kind::input ? "RECORDS FROM" : c.kind == Kind::output ? "PLAYS ON"
                              : c.master ? "APPS (EVERY APP NOT ON ANOTHER CHANNEL)" : "APPS");
        secondCaption.setText (c.kind == Kind::output ? "COMES FROM" : "SEND TO (TICK WHERE YOU WANT TO HEAR IT)");
        gainText.setJustification (juce::Justification::centred);
        gainText.setColourRole ((int) Role::textSecondary);
        fader.setTitle (c.name + " volume");
        fader.setTooltip (c.kind == Kind::output ? juce::String ("Output volume, after the main graph. Double-click: 0 dB.")
                                                 : juce::String ("Channel volume, before the main graph. Double-click: 0 dB."));
        fader.setValue (c.gainDb, juce::dontSendNotification);
        meter.setShowScale (false);
        mute.setCompact (true);
        mute.setOnColourRole ((int) Role::danger);
        mute.setTooltip (c.id == "in_1" ? "Mute the microphone (the soundboard still plays)" : "Mute this channel");
        mute.setToggleState (c.muted, juce::dontSendNotification);
        menu.setTitle ("Channel options");
        menu.setTooltip ("Rename, remove, show in the Graph view");
        device.setTitle (c.name + " device");
        openGraph.setTooltip ("Show the main graph: effects between channels and outputs are added there");
        for (auto* comp : std::initializer_list<juce::Component*> { &kind, &name, &gainText, &fader, &meter, &mute, &menu,
                                                                   &firstCaption, &firstText, &secondCaption, &secondText, &openGraph })
            addAndMakeVisible (comp);
        if (c.kind != Kind::apps)
            addAndMakeVisible (device);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& m = metrics();
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float rad = (float) m.radiusCard;
        g.setColour (col (Role::panel));
        g.fillRoundedRectangle (r, rad);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, rad, 1.0f);
        // Recessed boxes, like the panels of a desk.
        for (auto box : { firstBox, secondBox })
        {
            g.setColour (col (Role::window));
            g.fillRoundedRectangle (box.toFloat(), (float) m.radiusControl);
            g.setColour (col (Role::divider).withAlpha (0.6f));
            g.drawRoundedRectangle (box.toFloat().reduced (0.5f), (float) m.radiusControl, 1.0f);
        }
        if (dropHover)
        {
            g.setColour (col (Role::accent).withAlpha (0.15f));
            g.fillRoundedRectangle (firstBox.toFloat(), (float) m.radiusControl);
            g.setColour (col (Role::accent));
            g.drawRoundedRectangle (firstBox.toFloat().reduced (1.0f), (float) m.radiusControl, 2.0f);
        }
        const auto hue = info.master ? col (Role::accent) : info.kind == Kind::input ? col (Role::trackMic)
                       : info.kind == Kind::apps ? col (Role::trackSoundboard) : col (Role::trackOutput);
        drawIcon (g, info.kind == Kind::apps ? Icon::layers : info.kind == Kind::input ? Icon::mic : Icon::speaker, iconArea.toFloat(), hue);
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

        // Boxes: app channels give the apps the room, devices take a third.
        const int rest = r.getWidth();
        firstBox = r.removeFromLeft (info.kind == Kind::apps ? rest * 55 / 100 : juce::jlimit (200, 360, rest * 38 / 100));
        r.removeFromLeft (m.space2);
        secondBox = r;

        auto a = firstBox.reduced (m.space2);
        firstCaption.setBounds (a.removeFromTop (m.captionHeight));
        a.removeFromTop (m.space1);
        if (info.kind == Kind::apps)
        {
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
            firstText.setBounds (chips.isEmpty() ? a : juce::Rectangle<int>());
        }
        else
        {
            device.setBounds (a.removeFromTop (m.inputHeight));
            a.removeFromTop (m.space1);
            if (renameMic.isVisible())
                renameMic.setBounds (a.removeFromBottom (m.inputHeight - 4).withWidth (juce::jmin (a.getWidth(), renameMic.getIdealWidth())));
            firstText.setBounds (a);
        }

        auto b = secondBox.reduced (m.space2);
        auto head = b.removeFromTop (m.captionHeight);
        openGraph.setBounds (head.removeFromRight (juce::jmin (head.getWidth() / 2, openGraph.getIdealWidth())).withSizeKeepingCentre (juce::jmin (head.getWidth() / 2, openGraph.getIdealWidth()), m.captionHeight + 4));
        secondCaption.setBounds (head);
        b.removeFromTop (m.space1);
        int x = b.getX(), y = b.getY();
        const int h = 28;
        for (auto* chip : routes)
        {
            const int w = juce::jmin (chip->getIdealWidth(), b.getWidth());
            if (x + w > b.getRight() && x > b.getX())
            {
                x = b.getX();
                y += h + m.space1;
            }
            chip->setBounds (x, y, w, h);
            x += w + m.space1;
        }
        if (! routes.isEmpty())
            b.removeFromTop (y + h + m.space1 - b.getY());
        secondText.setBounds (b);
    }

    static int idealHeight() { return 132; }

    // Drag and drop of apps (app channels only)
    bool isInterestedInDragSource (const SourceDetails& s) override
    {
        return info.kind == Kind::apps && s.description.toString().startsWith (dragPrefix);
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
        firstCaption { {}, TextLabel::Style::caps }, firstText { {}, TextLabel::Style::small },
        secondCaption { {}, TextLabel::Style::caps }, secondText { {}, TextLabel::Style::small };
    Fader fader { false, -60.0, 12.0, 0.0, 0.1 };
    Meter meter { Meter::Orientation::vertical, true };
    ToggleChip mute { "M" };
    PushButton menu { {}, PushButton::Kind::ghost, Icon::more };
    Dropdown device;
    PushButton openGraph { "Graph", PushButton::Kind::ghost, Icon::graph };
    PushButton renameMic { "Name the mic...", PushButton::Kind::ghost, Icon::edit };
    juce::OwnedArray<AppChip> chips;
    juce::OwnedArray<ToggleChip> routes;
    juce::Rectangle<int> iconArea, firstBox, secondBox;
    bool dropHover = false;
};

//==============================================================================
MixerPanel::MixerPanel (AudioEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    title.setColourRole ((int) Role::textSecondary);
    subtitle.setColourRole ((int) Role::textSecondary);
    for (auto* l : { &sourcesHeader, &outputsHeader })
        l->setColourRole ((int) Role::textSecondary);
    addButton.setTooltip ("Add an app channel (e.g. Media: drag Chrome into it), an output (headphones, speakers) or another input device");
    addButton.onClick = [this] { showAddMenu(); };
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    for (auto* c : std::initializer_list<juce::Component*> { &title, &subtitle, &addButton, &viewport })
        addAndMakeVisible (c);
    list.addAndMakeVisible (sourcesHeader);
    list.addAndMakeVisible (outputsHeader);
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
    // The microphone, other inputs, Master, app channels; then the outputs.
    std::stable_sort (l.begin(), l.end(), [] (const auto& a, const auto& b)
    {
        const auto rank = [] (const AudioEngine::ChannelInfo& c)
        {
            return c.kind == Kind::input ? (c.main ? 0 : 1) : c.kind == Kind::apps ? (c.master ? 2 : 3) : 4;
        };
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
    if (c.kind == Kind::apps)
    {
        if (! engine.canRecordApps() && ! preview)
            return "Apps play normally: recording single apps needs Windows 10 version 2004 or later.";
        if (! engine.isRunApps())
            return "Apps play normally: \"Run apps through VoiceChanger\" is off (channel menu).";
        if (c.routes.empty())
        {
            role = (int) Role::warning;
            return "Not heard anywhere: turn on an output below (its apps play normally until then).";
        }
        return {};
    }
    if (! c.running && c.device.isNotEmpty() && ! preview)
        role = (int) Role::warning;
    return preview && c.device.isNotEmpty() ? juce::String ("Running, +3.2 ms clock bridge") : c.status;
}

void MixerPanel::rebuild (const AudioEngine::Status& s)
{
    const auto scroll = viewport.getViewPositionY();
    const auto infos = ordered (engine.getChannels());
    auto appList = engine.getApps();
    std::map<std::string, bool> heard;
    for (const auto& c : infos)
        heard[c.id] = ! c.routes.empty();
    if (preview)   // screenshots: nothing is really recorded, show it as it looks on Windows
        for (auto& a : appList)
        {
            a.status = {};
            a.captured = a.playing && heard[a.channel.empty() ? std::string (AudioEngine::masterId) : a.channel];
        }
    std::vector<AudioEngine::ChannelInfo> outputsList;
    for (const auto& c : infos)
        if (c.kind == Kind::output)
            outputsList.push_back (c);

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
        row->openGraph.onClick = [this]
        {
            if (onOpenGraph)
                onOpenGraph();
        };

        // Device (inputs and outputs)
        if (c.kind != Kind::apps)
        {
            const bool in = c.kind == Kind::input;
            std::vector<DropdownItem> devs;
            juce::String selectedDevice = c.device;
            if (c.main)
            {
                selectedDevice = in ? engine.getChosenDevices().inputDevice : engine.getChosenDevices().outputDevice;
                if (selectedDevice.isEmpty())
                    selectedDevice = in ? s.inputDevice : s.outputDevice;
                for (const auto& n : in ? micNames : outNames)
                    devs.push_back ({ n, n, {}, true,
                                      in ? (DeviceModePolicy::looksLikeLoopbackInput (n.toStdString()) ? "not a microphone" : "")
                                         : (DeviceModePolicy::looksLikeVirtualCable (n.toStdString()) ? "virtual mic" : "") });
                row->device.setTooltip (in ? "Your microphone (also in Settings > Audio)"
                                           : "The main output: choose a virtual cable (CABLE Input) to use your voice as a mic in Discord or games");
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
                auto& names = in ? extraIn : extraOut;
                auto& listed = in ? listedIn : listedOut;
                if (! listed)
                {
                    names = preview ? (in ? juce::StringArray { "Line In (USB Audio)", "Microphone (Webcam)" }
                                          : juce::StringArray { "Headphones (USB Audio)", "Speakers (Realtek(R) Audio)" })
                                    : engine.getChannelDevices (in);
                    listed = true;
                }
                for (const auto& n : names)
                    devs.push_back ({ n, n, {}, true, {} });
                row->device.setTooltip (in ? "The device this channel records" : "The device this output plays on (headphones, speakers)");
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
            if (c.id == "out_1" && cable.found)
            {
                row->addAndMakeVisible (row->renameMic);
                row->renameMic.setTooltip ("Give the virtual microphone your own name (\"VoiceChanger Mic\"), as Discord and games list it. "
                                           "Windows asks for administrator rights once.");
                row->renameMic.onClick = [this] { renameVirtualMic(); };
            }
        }
        int role = 0;
        const auto status = deviceStatus (c, s, role);

        // Apps (app channels)
        if (c.kind == Kind::apps)
        {
            int count = 0;
            for (const auto& a : appList)
            {
                const bool here = c.master ? a.channel.empty() : a.channel == id;
                if (! here || (c.master && ! a.playing))
                    continue;
                auto* chip = row->chips.add (new AppChip (*this, a, c.name));
                row->addAndMakeVisible (chip);
                ++count;
            }
            row->firstText.setText (count > 0 ? juce::String()
                                    : c.master ? juce::String ("Apps playing sound appear here. Drag one onto another app channel to treat it separately.")
                                               : juce::String ("Drag apps here (Chrome, Spotify, a game): all their sound then goes through this channel."));
        }
        else
        {
            row->firstText.setText (status);
            row->firstText.setTip (status);
            row->firstText.setColourRole (role);
        }

        // Where it is heard (sources) / what feeds it (outputs)
        if (c.kind != Kind::output)
        {
            for (const auto& o : outputsList)
            {
                const auto it = std::find_if (c.routes.begin(), c.routes.end(), [&o] (const maingraph::Route& r) { return r.output == o.id; });
                const bool on = it != c.routes.end();
                const bool throughEffects = on && ! it->direct;
                auto* chip = row->routes.add (new ToggleChip (o.name + (throughEffects ? " (via effects)" : ""), Icon::speaker));
                chip->setCheckStyle (true);
                chip->setToggleState (on, juce::dontSendNotification);
                chip->setTitle ("Send " + c.name + " to " + o.name);
                if (throughEffects)
                {
                    chip->setTooltip (c.name + " reaches " + o.name + " through effects in the main graph. Change that in the Graph view.");
                    chip->setClickingTogglesState (false);
                    chip->onClick = [this]
                    {
                        if (onOpenGraph)
                            onOpenGraph();
                    };
                }
                else
                {
                    chip->setTooltip (on ? "Ticked: " + c.name + " plays on " + o.name + ". Click to stop sending it there."
                                         : "Not ticked: " + c.name + " doesn't play on " + o.name + ". Click to send it there.");
                    const std::string out = o.id;
                    chip->onClick = [safe, id, out, chip]
                    {
                        const bool want = chip->getToggleState();
                        juce::MessageManager::callAsync ([safe, id, out, want]
                        {
                            if (safe == nullptr)
                                return;
                            safe->engine.setRoute (id, out, want);
                            if (safe->onGraphChanged)
                                safe->onGraphChanged();
                            safe->builtKey = {};
                        });
                    };
                }
                row->addAndMakeVisible (chip);
            }
            juce::String note = c.kind == Kind::apps ? status : juce::String();
            if (c.id == "in_1" && engine.getVoiceName().isNotEmpty())
                note << (note.isEmpty() ? "" : " ") << "Your voice runs through \"" << engine.getVoiceName() << "\" on its way to the virtual mic.";
            if (note.isEmpty())
            {
                if (c.routes.empty())
                    note = c.kind == Kind::apps ? "Not sent anywhere, so VoiceChanger leaves its apps alone: they play normally through Windows."
                                                : "Not sent anywhere: nobody hears this input.";
                else if (c.kind == Kind::apps)
                    note = "Its apps play through VoiceChanger (turned down in the Windows volume mixer so you don't hear them twice).";
            }
            row->secondText.setText (note);
            row->secondText.setTip (note);
            row->secondText.setColourRole (c.kind == Kind::apps ? role : (int) Role::textSecondary);
        }
        else
        {
            juce::StringArray feeds;
            for (const auto& src : infos)
                for (const auto& r : src.routes)
                    if (r.output == id)
                        feeds.add (src.name + (r.direct ? "" : " (through effects)"));
            juce::String text = feeds.isEmpty() ? juce::String ("Nothing plays here yet: tick it under a source's SEND TO, or wire it in the Graph view.")
                                                : feeds.joinIntoString (", ") + ".";
            if (c.bridgeMs > 0.05)
                text << " +" << juce::String (c.bridgeMs, 1) << " ms clock bridge.";
            row->secondText.setText (text);
            row->secondText.setTip (text);
        }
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
        busy = busy || r->device.isPopupOpen() || r->fader.isMouseButtonDown();
    const auto key = juce::String ((juce::int64) engine.getChannelsChangeCounter()) + "|" + juce::String ((juce::int64) engine.getAppsChangeCounter())
                     + "|" + engine.getVoiceName() + "|" + (engine.isRunApps() ? "R" : "") + "|" + s.inputDevice + "|" + s.outputDevice;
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
                if (ticks % 6 == 0 && c.kind != Kind::apps)
                {
                    int role = 0;
                    const auto text = deviceStatus (c, s, role);
                    if (text != r->firstText.getText())
                    {
                        r->firstText.setText (text);
                        r->firstText.setTip (text);
                    }
                    r->firstText.setColourRole (role);
                }
            }
    }
}

void MixerPanel::dropApp (const juce::String& exe, const std::string& channelId)
{
    if (exe.isEmpty())
        return;
    if (! engine.canRecordApps() && ! preview)
    {
        dialogs.message ("Needs a newer Windows", "Playing an app through a channel records it with process loopback, which needs Windows 10 "
                                                  "version 2004 or later.");
        return;
    }
    if (! engine.assignApp (exe, channelId == AudioEngine::masterId ? std::string() : channelId))
        dialogs.message ("Couldn't move " + apps::displayName (exe), "Apps can only go on app channels (Master or one you added).");
    builtKey = {};
}

void MixerPanel::showAppMenu (const AudioEngine::AppInfo& app, juce::Component* anchor)
{
    const auto infos = ordered (engine.getChannels());
    juce::PopupMenu menu;
    menu.addSectionHeader (app.name);
    juce::PopupMenu move;
    std::vector<std::string> ids;
    for (const auto& c : infos)
        if (c.kind == Kind::apps)
        {
            ids.push_back (c.id);
            const bool current = c.master ? app.channel.empty() : app.channel == c.id;
            move.addItem (100 + (int) ids.size() - 1, c.name, ! current, current);
        }
    menu.addSubMenu ("Move to", move);
    menu.addSeparator();
    menu.addItem (-1, "New app channels: Add channel > App channel", false, false);
    if (app.status.isNotEmpty())
    {
        menu.addSeparator();
        menu.addItem (-1, app.status, false, false);
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
                        [safe = juce::Component::SafePointer<MixerPanel> (this), app, ids] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r >= 100 && r - 100 < (int) ids.size())
                                safe->dropApp (app.exe, ids[(size_t) r - 100]);
                            safe->builtKey = {};
                        });
}

void MixerPanel::showAddMenu()
{
    int ins = 0, appChannels = 0, outs = 0;
    for (const auto& c : engine.getChannels())
        (c.kind == Kind::input ? ins : c.kind == Kind::apps ? appChannels : outs) += 1;
    juce::PopupMenu menu;
    menu.addItem (1, "App channel: e.g. Media or Game (drag apps into it)", appChannels < AudioEngine::kMaxAppChannels);
    menu.addItem (2, "Output: headphones, speakers, a second virtual cable", outs < AudioEngine::kMaxOutputs);
    menu.addSeparator();
    juce::PopupMenu more;
    more.addItem (3, "Input device: another microphone, line in, a virtual cable", ins < AudioEngine::kMaxInputs);
    menu.addSubMenu ("More inputs", more);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addButton),
                        [safe = juce::Component::SafePointer<MixerPanel> (this)] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            const auto kind = r == 1 ? Kind::apps : r == 2 ? Kind::output : Kind::input;
                            safe->dialogs.prompt (r == 1 ? "New app channel" : r == 2 ? "New output" : "New input", "Name",
                                                  r == 1 ? "Media" : r == 2 ? "Headphones" : "Second mic", "Add",
                                                  [safe, kind] (const juce::String& name)
                                                  {
                                                      if (safe == nullptr)
                                                          return;
                                                      if (safe->engine.addChannel (kind, name).empty())
                                                          safe->dialogs.message ("Can't add a channel", "All slots of that kind are in use.");
                                                      if (safe->onGraphChanged)
                                                          safe->onGraphChanged();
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
    menu.addItem (3, "Show in the Graph view");
    menu.addItem (1, "Rename...");
    if (info->kind == Kind::apps)
        menu.addItem (4, "Run apps through VoiceChanger", engine.canRecordApps() || preview, engine.isRunApps());
    menu.addSeparator();
    menu.addItem (2, "Remove...", ! fixed);
    if (fixed)
        menu.addItem (-1, info->master ? "Master can't be removed" : "The main input and output can't be removed", false, false);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
                        [safe = juce::Component::SafePointer<MixerPanel> (this), id, name = info->name, kind = info->kind] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r == 3)
                            {
                                if (safe->onOpenGraph)
                                    safe->onOpenGraph();
                            }
                            else if (r == 1)
                                safe->dialogs.prompt ("Rename", "Name", name, "Rename", [safe, id] (const juce::String& n)
                                {
                                    if (safe != nullptr)
                                        safe->engine.renameChannel (id, n);
                                });
                            else if (r == 4)
                                safe->engine.setRunApps (! safe->engine.isRunApps());
                            else if (r == 2)
                                safe->dialogs.confirm ("Remove \"" + name + "\"?",
                                                       kind == Kind::apps ? juce::String ("Its apps go back to Master. Its nodes leave the main graph.")
                                                                          : juce::String ("Its device setting and its nodes in the main graph are removed."),
                                                       "Remove", [safe, id]
                                                       {
                                                           if (safe == nullptr)
                                                               return;
                                                           safe->engine.removeChannel (id);
                                                           if (safe->onGraphChanged)
                                                               safe->onGraphChanged();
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
    const int headerH = m.captionHeight + m.space2;
    const int total = rows.size() * (rowH + m.space2) + headerH * 2;
    const int w = r.getWidth() - (total > r.getHeight() ? viewport.getScrollBarThickness() + 2 : 0);
    int y = 0;
    bool outputsStarted = false;
    sourcesHeader.setBounds (m.space1, y, w, m.captionHeight);
    y += headerH;
    outputsHeader.setBounds ({});
    for (auto* row : rows)
    {
        if (row->info.kind == AudioEngine::ChannelKind::output && ! outputsStarted)
        {
            outputsStarted = true;
            y += m.space2;
            outputsHeader.setBounds (m.space1, y, w, m.captionHeight);
            y += headerH;
        }
        row->setBounds (0, y, w, rowH);
        y += rowH + m.space2;
    }
    list.setSize (w, juce::jmax (y, 1));
}

} // namespace vc::ui
