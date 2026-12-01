#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "ui/components/Controls.h"
#include "ui/components/Overlays.h"

#include <memory>

namespace vc::ui {

class EqPanel;
class EffectInspector;
class LibraryStrip;

/**
    The Voice view: the voice's effect chain (left) and the selected effect's
    inspector (right).

    Chain: Microphone -> effects in order -> Mixer -> Limiter -> Output. Effects
    come from the catalogue ("Add effect"), can be switched off, reordered and
    removed. Every effect is an ordinary graph node, so the same types are used
    by custom graphs later. The Equalizer's inspector is the full EQ editor.

    Message thread only. Structural edits go through AudioEngine::setVoiceEffects
    (state-preserving: unchanged effects keep their instance).

    Custom graphs (branches, made in the Graph workspace) can't be shown as a
    chain: the panel then lists every adjustable node in signal order. They can
    still be selected, switched off and adjusted here; reordering, removing and
    adding are replaced by "Edit in Graph" (onOpenGraph).
*/
class VoicePanel final : public juce::Component
{
public:
    VoicePanel (AudioEngine& engine, DialogHost& dialogs);
    ~VoicePanel() override;

    /** Rebuilds the rows from the engine's graph (after any structural change). */
    void refresh();
    /** UI timer (~5 Hz): row summaries + inspector. */
    void tick();
    void selectEffect (const juce::String& id);
    /** The whole voice was replaced from outside (a global hotkey): clears the
        selection and rebuilds. */
    void voiceReplaced();
    const juce::String& getSelectedEffect() const noexcept { return selectedId; }
    /** Mirrors the global Bypass switch (top bar) without notifying. */
    void setBypassState (bool bypassed);
    /** Ctrl+S: save the live chain to My Library. */
    void saveToLibrary();
    /** Opens the effect catalogue (search + categories). */
    void showCatalogue();

    /** After effects were added / removed / reordered / switched. */
    std::function<void()> onChainChanged;
    /** "Edit in Graph" (custom graphs). */
    std::function<void()> onOpenGraph;
    /** The panel's own "Bypass effects" switch was clicked. */
    std::function<void (bool)> onBypassClicked;

    void resized() override;

    /** "Equalizer", or "Equalizer 2" when the voice has several of that type. */
    static juce::String displayName (const std::vector<NodeSpec>& fx, const NodeSpec& effect);

private:
    class EffectRow;
    class Endpoint;

    void applyEffects (const std::vector<NodeSpec>& fx, const juce::String& select);
    void moveEffect (const juce::String& id, int delta);
    void removeEffect (const juce::String& id);
    void addEffect (const juce::String& typeId);
    juce::String summaryFor (const NodeSpec& spec) const;
    void updateInspector();

    AudioEngine& engine;
    DialogHost& dialogs;
    std::vector<NodeSpec> effects;
    juce::String selectedId;
    bool customMode = false;

    Card chainCard { "Voice chain" }, inspectorCard { "Effect" };
    ToggleChip bypassAll { "Bypass effects", Icon::power };
    PushButton addButton { "Add effect", PushButton::Kind::neutral, Icon::plus };
    std::unique_ptr<LibraryStrip> library;
    std::unique_ptr<Endpoint> micEnd, outEnd;
    juce::OwnedArray<EffectRow> rows;
    TextLabel chainNote { {}, TextLabel::Style::small };
    juce::String shownChannel;   // " - <name>" while another channel than the main output is edited

    std::unique_ptr<EqPanel> eqPanel;
    std::unique_ptr<EffectInspector> inspector;
    TextLabel emptyText { {}, TextLabel::Style::secondary };
};

} // namespace vc::ui
