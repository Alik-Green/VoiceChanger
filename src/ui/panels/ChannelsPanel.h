#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "app/VirtualMic.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <memory>
#include <optional>

namespace vc::ui {

/**
    The Mixer's channel list (D31 / D32): every input and output channel with
    the My Library graph it runs, its source (a device, or an app for input
    channels), where an input channel is sent, and the virtual-microphone
    routing of the main output.

    Like SteelSeries Sonar: an app (Spotify, a game, Discord) can be an input
    channel; its graph processes it and its sends mix it into outputs (your
    headphones, the virtual mic). The app's own sound can be muted in Windows
    so it is only heard through the channel.

    Message thread only; tick() at ~5 Hz while the Mixer is shown.
*/
class ChannelsPanel final : public juce::Component
{
public:
    ChannelsPanel (AudioEngine& engine, DialogHost& dialogs);
    ~ChannelsPanel() override;

    void tick();
    /** "Edit" on a row: the graph editor opens on that channel. */
    std::function<void()> onOpenGraph;
    /** After a channel's graph changed (other views refresh). */
    std::function<void()> onGraphChanged;
    /** Screenshots: the apps listed as sources and the virtual cable (no Windows calls). */
    void setPreview (std::vector<juce::String> apps, std::optional<vmic::Cable> cable);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Row;
    void rebuild();
    void showAddMenu();
    void showRowMenu (const std::string& id, juce::Component* anchor);
    void renameVirtualMic();
    juce::String routingText (const AudioEngine::ChannelInfo& c) const;

    AudioEngine& engine;
    DialogHost& dialogs;
    TextLabel title { "CHANNELS", TextLabel::Style::caps };
    TextLabel subtitle { "Every input and output runs a graph from My Library. Apps can be inputs too.", TextLabel::Style::small };
    PushButton addButton { "Add channel", PushButton::Kind::neutral, Icon::plus };
    juce::Viewport viewport;
    juce::Component list;
    juce::OwnedArray<Row> rows;
    std::uint64_t builtFor = ~std::uint64_t {};
    juce::String statusKey;
    int ticks = 0;
    std::vector<juce::String> appNames;   // exe names offered as input sources
    bool previewApps = false;
    vmic::Cable cable;
    juce::String cableFor { "\x01" };    // the output device `cable` was looked up for (\x01 = not yet)
};

} // namespace vc::ui
