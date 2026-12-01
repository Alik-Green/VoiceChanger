#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AppAudio.h"
#include "app/AudioEngine.h"
#include "app/VirtualMic.h"
#include "ui/components/Controls.h"
#include "ui/components/Meter.h"
#include "ui/components/Overlays.h"

#include <memory>
#include <optional>

namespace vc::ui {

/**
    The Mixer workspace (D35): one big row per channel, like a mixing desk.

    Each row: a channel strip (name, vertical fader, LED meter, mute) | the
    device it records from / plays on | the My Library graph it runs | the
    apps on it. Master is the first row: apps that aren't on a channel (they
    play normally through Windows, or through Master when "Take over all audio"
    is on). Apps are dragged between rows. The top bar
    adds channels. Clicking a row selects it: the Graph view edits its graph.

    Message thread only. tick() at 30 fps while the Mixer is shown.
*/
class MixerPanel final : public juce::Component,
                         public juce::DragAndDropContainer
{
public:
    MixerPanel (AudioEngine& engine, DialogHost& dialogs);
    ~MixerPanel() override;

    /** `status`: the engine status (or the screenshot sample status). */
    void tick (const AudioEngine::Status& status);
    /** "Edit" on a row (the engine already edits that channel). */
    std::function<void()> onOpenGraph;
    /** After a channel's graph changed (other views refresh). */
    std::function<void()> onGraphChanged;

    /** Screenshots: the virtual cable (no Windows calls) and fixed meter levels. */
    void setPreview (std::optional<vmic::Cable> cable);

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Rows in display order (Master, inputs, outputs). */
    static std::vector<AudioEngine::ChannelInfo> ordered (std::vector<AudioEngine::ChannelInfo> list);

private:
    class AppChip;
    class Row;
    friend class Row;
    friend class AppChip;
    void rebuild (const AudioEngine::Status& status);
    void showAddMenu();
    void showRowMenu (const std::string& id, juce::Component* anchor);
    void showAppMenu (const AudioEngine::AppInfo& app, juce::Component* anchor);
    void dropApp (const juce::String& exe, const std::string& channelId);
    void renameVirtualMic();
    void selectChannel (const std::string& id);
    juce::String routingText (const AudioEngine::ChannelInfo& c, const AudioEngine::Status& s) const;
    juce::String micHealthText (const AudioEngine::Status& s, int& role) const;
    juce::String deviceStatus (const AudioEngine::ChannelInfo& c, const AudioEngine::Status& s, int& role) const;

    AudioEngine& engine;
    DialogHost& dialogs;
    TextLabel title { "Channels", TextLabel::Style::caps };
    TextLabel subtitle { "Each channel runs a graph. Drag apps onto a channel to play them through it.", TextLabel::Style::small };
    PushButton addButton { "Add channel", PushButton::Kind::neutral, Icon::plus };
    juce::Rectangle<int> headArea;
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;
    juce::String builtKey;
    juce::String outputFor { "\x01" };   // the output device `cable` was looked up for (\x01 = not yet)
    vmic::Cable cable;
    bool preview = false;
    int ticks = 0;
};

} // namespace vc::ui
