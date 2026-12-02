#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AppAudio.h"
#include "app/AudioEngine.h"
#include "app/VirtualMic.h"
#include "ui/components/Controls.h"
#include "ui/components/Meter.h"
#include "ui/components/Overlays.h"

#include <map>
#include <memory>
#include <optional>

namespace vc::ui {

/**
    The Mixer workspace (D35, D38): one big row per channel, like a mixing desk.

    SOURCES feed the main graph: the microphone (and other inputs, from the
    Add channel menu), Master (every app not on another app channel) and app
    channels such as "Media". OUTPUTS are where the main graph plays: the main
    output (the virtual mic) and others such as headphones. Each row: a strip
    (name, vertical fader, LED meter, mute) | its device, or its apps (dragged
    between app channels) | where it is heard (output toggles = direct wires
    in the main graph; read-only since D41: wiring is done in the Graph
    view). Outputs list what feeds them. The top bar holds THE VoiceChanger
    switch (D41) and adds channels.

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
    /** "Graph" on a row: show the main graph. */
    std::function<void()> onOpenGraph;
    /** After the main graph changed (routes, channels added or removed). */
    std::function<void()> onGraphChanged;

    /** Screenshots: the virtual cable (no Windows calls) and fixed meter levels. */
    void setPreview (std::optional<vmic::Cable> cable);

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Rows in display order (mic, inputs, Master, app channels, outputs). */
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
    juce::String routingText (const AudioEngine::ChannelInfo& c, const AudioEngine::Status& s) const;
    juce::String micHealthText (const AudioEngine::Status& s, int& role) const;
    juce::String deviceStatus (const AudioEngine::ChannelInfo& c, const AudioEngine::Status& s, int& role) const;

    AudioEngine& engine;
    DialogHost& dialogs;
    TextLabel title { "Channels", TextLabel::Style::caps };
    TextLabel subtitle { "Every app starts in Master; drag apps between channels. Where each channel is heard, and its effects, are set in the Graph view.", TextLabel::Style::small };
    ToggleChip powerButton { "VoiceChanger", Icon::power };
    void syncPower();
    TextLabel sourcesHeader { "SOURCES", TextLabel::Style::caps };
    TextLabel outputsHeader { "OUTPUTS", TextLabel::Style::caps };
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
