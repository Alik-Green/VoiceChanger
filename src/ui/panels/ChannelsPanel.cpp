#include "ChannelsPanel.h"

#include "app/AppAudio.h"
#include "core/DeviceModePolicy.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
juce::String sourceLabel (const juce::String& device)
{
    if (device.startsWith ("app:"))
        return "App: " + apps::displayName (device.fromFirstOccurrenceOf ("app:", false, false));
    return device;
}
} // namespace

//==============================================================================
class ChannelsPanel::Row final : public juce::Component
{
public:
    Row (ChannelsPanel& p, const AudioEngine::ChannelInfo& c) : panel (p), info (c)
    {
        name.setText (c.name);
        kind.setText (c.input ? (c.app.isNotEmpty() ? "APP INPUT" : "INPUT") : "OUTPUT");
        kind.setColourRole ((int) Role::textSecondary);
        status.setColourRole ((int) Role::textSecondary);
        status.setJustification (juce::Justification::topLeft);
        addAndMakeVisible (name);
        addAndMakeVisible (kind);
        addAndMakeVisible (status);

        source.setTitle ("Source");
        source.setTooltip (c.input ? "What this input channel records: a device, or an app's sound (Windows 10 2004+)"
                                   : "The device this output channel plays on");
        graph.setTitle ("Graph");
        graph.setTooltip ("The My Library graph this channel runs (edit it in the Graph view)");
        graph.setPlaceholder ("Unsaved graph");
        addAndMakeVisible (graph);
        if (! c.main)
            addAndMakeVisible (source);
        else
        {
            mainSource.setText (c.input ? "Microphone in Settings > Audio" : "Output in Settings > Audio");
            mainSource.setColourRole ((int) Role::textSecondary);
            addAndMakeVisible (mainSource);
        }
        edit.setTooltip ("Edit this channel's graph");
        addAndMakeVisible (edit);
        menu.setTooltip ("Rename, remove" + juce::String (c.app.isNotEmpty() ? ", play the app on another device" : ""));
        menu.setTitle ("Channel options");
        addAndMakeVisible (menu);
        if (c.app.isNotEmpty())
        {
            muteApp.setTooltip ("Mute " + apps::displayName (c.app) + "'s own sound in Windows, so it is only heard where this "
                                "channel sends it (its capture keeps working)");
            muteApp.setToggleState (c.muteApp, juce::dontSendNotification);
            addAndMakeVisible (muteApp);
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto& m = metrics();
        g.setColour (col (Role::raised));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), m.radiusControl);
        const auto hue = info.input ? col (Role::trackMic) : col (Role::trackOutput);
        g.setColour (hue);
        g.fillRoundedRectangle (getLocalBounds().removeFromLeft (4).toFloat(), 2.0f);
        drawIcon (g, info.app.isNotEmpty() ? Icon::waveform : info.input ? Icon::mic : Icon::speaker,
                  iconArea.toFloat(), hue);
    }

    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds().reduced (m.space3, m.space2);
        r.removeFromLeft (m.space1);
        iconArea = r.removeFromLeft (m.iconSmall + 4).withSizeKeepingCentre (m.iconSmall + 4, m.iconSmall + 4).withY (r.getY() + 2);
        r.removeFromLeft (m.space2);
        auto top = r.removeFromTop (m.inputHeight);
        r.removeFromTop (m.space1);
        auto left = top.removeFromLeft (juce::jmin (170, top.getWidth() / 5));
        kind.setBounds (left.removeFromTop (m.captionHeight - 4));
        name.setBounds (left);
        top.removeFromLeft (m.space2);
        menu.setBounds (top.removeFromRight (m.inputHeight));
        top.removeFromRight (m.space1);
        edit.setBounds (top.removeFromRight (edit.getIdealWidth()));
        top.removeFromRight (m.space2);
        const int srcW = juce::jmin (260, top.getWidth() * 2 / 5);
        (info.main ? static_cast<juce::Component&> (mainSource) : static_cast<juce::Component&> (source)).setBounds (top.removeFromLeft (srcW));
        top.removeFromLeft (m.space2);
        graph.setBounds (top.removeFromLeft (juce::jmin (240, top.getWidth())));

        // Second line: sends / app mute / rename mic, then the status.
        auto bottom = r.removeFromTop (m.rowHeight - m.space2);
        bottom.removeFromLeft (juce::jmin (170, getWidth() / 5) + m.space2);
        if (muteApp.isVisible())
        {
            muteApp.setBounds (bottom.removeFromLeft (muteApp.getIdealWidth()));
            bottom.removeFromLeft (m.space2);
        }
        if (! sends.isEmpty())
        {
            sendsCaption.setBounds (bottom.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (Theme::get().small(), sendsCaption.getText()) + m.space2));
            for (auto* s : sends)
            {
                s->setBounds (bottom.removeFromLeft (juce::jmin (s->getIdealWidth(), bottom.getWidth())));
                bottom.removeFromLeft (m.space1);
            }
            bottom.removeFromLeft (m.space2);
        }
        if (renameMic.isVisible())
        {
            renameMic.setBounds (bottom.removeFromLeft (renameMic.getIdealWidth()));
            bottom.removeFromLeft (m.space2);
        }
        status.setBounds (bottom);
    }

    static int idealHeight()
    {
        const auto& m = metrics();
        return m.space2 * 2 + m.inputHeight + m.space1 + m.rowHeight - m.space2;
    }

    ChannelsPanel& panel;
    AudioEngine::ChannelInfo info;
    TextLabel name { {}, TextLabel::Style::body }, kind { {}, TextLabel::Style::caps }, status { {}, TextLabel::Style::small },
        mainSource { {}, TextLabel::Style::small }, sendsCaption { "Send to:", TextLabel::Style::small };
    Dropdown source, graph;
    PushButton edit { "Edit", PushButton::Kind::ghost, Icon::graph };
    PushButton menu { {}, PushButton::Kind::ghost, Icon::more };
    PushButton renameMic { "Name the mic...", PushButton::Kind::ghost, Icon::edit };
    ToggleChip muteApp { "Mute app in Windows", Icon::micOff };
    juce::OwnedArray<ToggleChip> sends;
    std::vector<std::string> sendIds;
    juce::Rectangle<int> iconArea;
};

//==============================================================================
ChannelsPanel::ChannelsPanel (AudioEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    title.setColourRole ((int) Role::textSecondary);
    subtitle.setColourRole ((int) Role::textSecondary);
    addButton.setTooltip ("Add an input (another mic, a line in, or an app like Spotify or a game) or an output (headphones, a second cable)");
    addButton.onClick = [this] { showAddMenu(); };
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    for (auto* c : std::initializer_list<juce::Component*> { &title, &subtitle, &addButton, &viewport })
        addAndMakeVisible (c);
    if (! previewApps)
        for (const auto& a : apps::list())
            appNames.push_back (a.exe);
}

ChannelsPanel::~ChannelsPanel() = default;

void ChannelsPanel::setPreview (std::vector<juce::String> appList, std::optional<vmic::Cable> c)
{
    previewApps = true;
    appNames = std::move (appList);
    vmic::setPreview (std::move (c));
    cableFor = "\x01";   // look it up again
    builtFor = ~std::uint64_t {};
    rebuild();
}

juce::String ChannelsPanel::routingText (const AudioEngine::ChannelInfo& c) const
{
    if (c.id != "out_1")
        return c.status;
    if (cable.found)
    {
        auto mic = cable.recordingName.isNotEmpty() ? cable.recordingName : juce::String ("CABLE Output");
        return "Virtual mic: plays into \"" + cable.playbackName + "\". In Discord, OBS or games choose \"" + mic + "\" as the microphone.";
    }
    const auto out = engine.getStatus().outputDevice;
    if (DeviceModePolicy::looksLikeVirtualCable (out.toStdString()))
        return "Plays into \"" + out + "\": other apps choose that cable's recording side as their microphone.";
    return out.isEmpty() ? juce::String ("No output device.")
                         : "Plays on \"" + out + "\" (not a virtual cable: other apps can't use it as a mic; install VB-CABLE and pick CABLE Input in Settings).";
}

void ChannelsPanel::rebuild()
{
    const auto list_ = engine.getChannels();
    auto& lib = engine.getLibrary();
    const auto out = engine.getStatus().outputDevice;
    if (out != cableFor)
    {
        cableFor = out;
        cable = vmic::find (out);
    }

    std::vector<DropdownItem> graphItems;
    for (const auto* v : lib.all())
        graphItems.push_back ({ v->id, v->name, v->builtin ? "Starters" : "My graphs", true, {} });

    rows.clear();
    for (const auto& c : list_)
    {
        auto* row = rows.add (new Row (*this, c));
        const std::string id = c.id;
        auto items = graphItems;
        if (c.graphId.empty())
            items.insert (items.begin(), { "", "Unsaved graph", "This channel", false, {} });
        row->graph.setItems (items);
        row->graph.setSelectedId (juce::String (c.graphId));
        row->graph.onChange = [this, id] (const juce::String& g)
        {
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ChannelsPanel> (this), id, g]
            {
                if (safe == nullptr || g.isEmpty())
                    return;
                const auto error = safe->engine.assignGraph (id, g.toStdString());
                if (error.isNotEmpty())
                    safe->dialogs.message ("Couldn't use that graph", error);
                if (safe->onGraphChanged)
                    safe->onGraphChanged();
                safe->builtFor = ~std::uint64_t {};
            });
        };
        if (! c.main)
        {
            std::vector<DropdownItem> src;
            for (const auto& dev : engine.getChannelDevices (c.input))
                src.push_back ({ dev, dev, "Devices", true, {} });
            if (c.input)
            {
                bool listed = false;
                const bool supported = apps::isCaptureSupported() || previewApps;
                for (const auto& exe : appNames)
                {
                    listed = listed || ("app:" + exe) == c.device;
                    src.push_back ({ "app:" + exe, apps::displayName (exe), "Apps playing sound", supported, supported ? exe : juce::String ("needs Windows 10 2004+") });
                }
                if (c.device.startsWith ("app:") && ! listed)
                    src.push_back ({ c.device, sourceLabel (c.device), "Apps playing sound", true, "not playing now" });
                if (appNames.empty())
                    src.push_back ({ "-", "Start the app first, then pick it here", "Apps playing sound", false, {} });
            }
            if (c.device.isNotEmpty() && std::none_of (src.begin(), src.end(), [&] (const DropdownItem& i) { return i.id == c.device; }))
                src.insert (src.begin(), { c.device, c.device, "Devices", true, "not connected" });
            row->source.setItems (src);
            row->source.setPlaceholder (c.input ? "Choose a device or app..." : "Choose a device...");
            row->source.setSelectedId (c.device);
            row->source.onChange = [this, id] (const juce::String& dev)
            {
                juce::Component::SafePointer<ChannelsPanel> safe (this);
                juce::Timer::callAfterDelay (40, [safe, id, dev]   // after the popup has closed: opening a device blocks briefly
                {
                    if (safe == nullptr)
                        return;
                    safe->engine.setChannelDevice (id, dev);
                    if (dev.startsWith ("app:"))
                        safe->engine.setChannelMuteApp (id, true);   // like Sonar: the app is heard through its channel only
                    safe->builtFor = ~std::uint64_t {};
                });
            };
        }
        row->edit.onClick = [this, id]
        {
            engine.setEditChannel (id);
            if (onOpenGraph)
                onOpenGraph();
        };
        auto* rowRaw = row;
        row->menu.onClick = [this, id, rowRaw] { showRowMenu (id, &rowRaw->menu); };
        row->muteApp.onClick = [this, id, rowRaw] { engine.setChannelMuteApp (id, rowRaw->muteApp.getToggleState()); };
        row->renameMic.setVisible (c.id == "out_1" && cable.found);
        if (c.id == "out_1" && cable.found)
        {
            row->addAndMakeVisible (row->renameMic);
            row->renameMic.setTooltip ("Give the virtual microphone your own name (\"VoiceChanger Mic\"), as Discord and games list it. "
                                       "Windows asks for administrator rights once.");
            row->renameMic.onClick = [this] { renameVirtualMic(); };
        }
        if (c.input && ! c.main)
        {
            row->addAndMakeVisible (row->sendsCaption);
            row->sendsCaption.setColourRole ((int) Role::textSecondary);
            for (const auto& o : list_)
                if (! o.input)
                {
                    auto* chip = row->sends.add (new ToggleChip (o.name, Icon::speaker));
                    row->sendIds.push_back (o.id);
                    const bool on = std::find (c.sends.begin(), c.sends.end(), o.id) != c.sends.end();
                    chip->setToggleState (on, juce::dontSendNotification);
                    chip->setTooltip ("Mix this channel (after its graph) into \"" + o.name + "\", after that output's own graph");
                    const std::string oid = o.id;
                    chip->onClick = [this, id, oid, chip] { engine.setChannelSend (id, oid, chip->getToggleState()); };
                    row->addAndMakeVisible (chip);
                }
        }
        row->status.setText (routingText (c));
        row->status.setTip (routingText (c));
        list.addAndMakeVisible (row);
    }
    resized();
}

void ChannelsPanel::tick()
{
    const auto key = engine.getChannelsChangeCounter() * 1000003u + engine.getLibrary().getChangeCounter();
    bool popupOpen = false;
    for (auto* r : rows)
        popupOpen = popupOpen || r->source.isPopupOpen() || r->graph.isPopupOpen();
    if (popupOpen)
        return;
    if (++ticks % 25 == 0 && ! previewApps)   // apps come and go: every ~5 s
    {
        std::vector<juce::String> now;
        for (const auto& a : apps::list())
            now.push_back (a.exe);
        if (now != appNames)
        {
            appNames = std::move (now);
            builtFor = ~std::uint64_t {};
        }
    }
    if (engine.getStatus().outputDevice != cableFor)
        builtFor = ~std::uint64_t {};
    if (key != builtFor)
    {
        builtFor = key;
        rebuild();
        return;
    }
    // Live status only.
    const auto infos = engine.getChannels();
    for (auto* r : rows)
        for (const auto& c : infos)
            if (c.id == r->info.id)
            {
                const auto text = routingText (c);
                if (r->status.getText() != text)
                {
                    r->status.setText (text);
                    r->status.setTip (text);
                }
            }
}

void ChannelsPanel::showAddMenu()
{
    int ins = 0, outs = 0;
    for (const auto& c : engine.getChannels())
        (c.input ? ins : outs) += 1;
    juce::PopupMenu menu;
    menu.addSectionHeader ("Each channel runs its own graph");
    menu.addItem (1, "Input: another microphone, line in or virtual cable", ins < AudioEngine::kMaxChannels);
    juce::PopupMenu appMenu;
    for (size_t i = 0; i < appNames.size(); ++i)
        appMenu.addItem (100 + (int) i, apps::displayName (appNames[i]), apps::isCaptureSupported() || previewApps);
    if (appNames.empty())
        appMenu.addItem (-1, "No app is playing sound right now: start it first", false, false);
    menu.addSubMenu ("Input from an app (like SteelSeries Sonar)", appMenu, ins < AudioEngine::kMaxChannels);
    menu.addItem (2, "Output: another device (headphones, a second virtual cable...)", outs < AudioEngine::kMaxChannels);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addButton),
                        [safe = juce::Component::SafePointer<ChannelsPanel> (this), names = appNames] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r >= 100 && r - 100 < (int) names.size())
                            {
                                const auto exe = names[(size_t) r - 100];
                                const auto id = safe->engine.addChannel (true, apps::displayName (exe));
                                if (id.empty())
                                    return;
                                safe->engine.setChannelDevice (id, AudioEngine::appSource (exe));
                                safe->engine.setChannelMuteApp (id, true);
                                safe->engine.setChannelSend (id, "out_1", true);   // heard in the main output by default
                                safe->builtFor = ~std::uint64_t {};
                                return;
                            }
                            const bool input = r == 1;
                            safe->dialogs.prompt (input ? "New input channel" : "New output channel", "Name",
                                                  input ? "Second mic" : "Headphones", "Add",
                                                  [safe, input] (const juce::String& name)
                                                  {
                                                      if (safe == nullptr)
                                                          return;
                                                      if (safe->engine.addChannel (input, name).empty())
                                                          safe->dialogs.message ("Can't add a channel", "All channel slots are in use.");
                                                      safe->builtFor = ~std::uint64_t {};
                                                  });
                        });
}

void ChannelsPanel::showRowMenu (const std::string& id, juce::Component* anchor)
{
    std::optional<AudioEngine::ChannelInfo> info;
    for (const auto& c : engine.getChannels())
        if (c.id == id)
            info = c;
    if (! info)
        return;
    juce::PopupMenu menu;
    menu.addSectionHeader (info->name);
    menu.addItem (1, "Rename...", ! info->main);
    juce::StringArray outs;
    if (info->app.isNotEmpty())
    {
        juce::PopupMenu dev;
        dev.addItem (200, "Windows default");
        outs = engine.getChannelDevices (false);
        for (int i = 0; i < outs.size(); ++i)
            dev.addItem (300 + i, outs[i]);
        menu.addSubMenu ("Play " + apps::displayName (info->app) + " itself on", dev);
    }
    menu.addSeparator();
    menu.addItem (2, "Remove this channel...", ! info->main);
    if (info->main)
        menu.addItem (-1, "The main channels can't be removed", false, false);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
                        [safe = juce::Component::SafePointer<ChannelsPanel> (this), id, name = info->name, app = info->app, outs] (int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r == 1)
                                safe->dialogs.prompt ("Rename channel", "Name", name, "Rename", [safe, id] (const juce::String& n)
                                {
                                    if (safe != nullptr)
                                        safe->engine.renameChannel (id, n);
                                });
                            else if (r == 2)
                                safe->dialogs.confirm ("Remove \"" + name + "\"?",
                                                       "The channel and its device setting are removed. Its graph stays in My Library.",
                                                       "Remove", [safe, id]
                                                       {
                                                           if (safe != nullptr)
                                                               safe->engine.removeChannel (id);
                                                       }, true);
                            else if (r == 200 || (r >= 300 && r - 300 < outs.size()))
                            {
                                const auto error = apps::setAppOutputDevice (app, r == 200 ? juce::String() : outs[r - 300]);
                                if (error.isNotEmpty())
                                    safe->dialogs.message ("Couldn't move " + apps::displayName (app), error);
                            }
                        });
}

void ChannelsPanel::renameVirtualMic()
{
    if (! cable.found)
        return;
    const auto current = cable.recordingDesc.isNotEmpty() ? cable.recordingDesc : juce::String ("CABLE Output");
    dialogs.prompt ("Name the virtual microphone", "Name shown in Discord, OBS and games",
                    current.startsWith ("CABLE") ? juce::String ("VoiceChanger Mic") : current, "Rename",
                    [safe = juce::Component::SafePointer<ChannelsPanel> (this), c = cable] (const juce::String& n)
                    {
                        if (safe == nullptr)
                            return;
                        vmic::rename (c, n.trim(), [safe] (juce::String error)
                        {
                            if (safe == nullptr)
                                return;
                            if (error.isNotEmpty())
                                safe->dialogs.message ("The name wasn't changed", error);
                            safe->cableFor = "\x01";   // look it up again
                            safe->builtFor = ~std::uint64_t {};
                        });
                    });
}

void ChannelsPanel::paint (juce::Graphics& g)
{
    const auto& m = metrics();
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), (float) m.radiusCard);
}

void ChannelsPanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds().reduced (m.space3, m.space2);
    auto head = r.removeFromTop (m.rowHeight);
    addButton.setBounds (head.removeFromRight (addButton.getIdealWidth()));
    head.removeFromRight (m.space2);
    title.setBounds (head.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (Theme::get().small (true), title.getText()) + m.space6));
    subtitle.setBounds (head);
    r.removeFromTop (m.space1);
    viewport.setBounds (r);
    const int w = r.getWidth() - (rows.size() * (Row::idealHeight() + m.space1) > r.getHeight() ? viewport.getScrollBarThickness() + 2 : 0);
    int y = 0;
    for (auto* row : rows)
    {
        row->setBounds (0, y, w, Row::idealHeight());
        y += Row::idealHeight() + m.space1;
    }
    list.setSize (w, juce::jmax (y, 1));
}

} // namespace vc::ui
