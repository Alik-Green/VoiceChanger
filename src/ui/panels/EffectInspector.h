#pragma once

#include "graph/IAudioNode.h"
#include "ui/components/Controls.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace vc::ui {

/**
    Auto-generated settings for any effect, built from its ParamDescriptors:
    continuous -> knob (log skew for frequencies), toggle -> chip,
    choice -> segmented control. Shows the effect's reported latency and its
    creative (musical) delay separately; for Pitch Shift it lists the latency
    of every mode so the trade-off is visible before switching.

    Edits go straight to the node (atomics, lock-free); the voice is saved by
    the usual snapshot path. Message thread only.
*/
class EffectInspector final : public juce::Component
{
public:
    EffectInspector();
    ~EffectInspector() override;

    void setNode (std::shared_ptr<IAudioNode> node);
    /** Rate the graph runs at (for ms readouts). */
    void setSampleRate (double sr);
    /** Current device buffer (compared with Pitch Shift's measured minimum). 0 = unknown. */
    void setBufferSize (int samples);
    const std::shared_ptr<IAudioNode>& getNode() const noexcept { return node; }

    /** Refresh values changed elsewhere + the latency line (~10 Hz is plenty). */
    void tick();

    /** Undo hooks (the Graph editor): called around every user edit - one
        knob drag (or wheel step / double-click), one click on a toggle or
        choice, Reset - so each is one undo step. Optional. */
    std::function<void (const juce::String& stepName)> onEditBegin;
    std::function<void()> onEditEnd;

    /** Blocks until the pitch minimum-buffer measurement for `sr` is done (screenshots only). */
    static bool waitForPitchAdvice (double sr, int timeoutMs);

    /** Height needed for the current controls at `width`. */
    int getIdealHeight (int width) const;

    void resized() override;

private:
    struct Control;
    void syncFromNode();
    juce::String latencyText (bool full) const;
    static int segmentRows (Control&, int width);
    void updateAdvice();
    /** Runs `edit` as one undo step (unless a knob drag already is one). */
    void editStep (const juce::String& name, const std::function<void()>& edit);
    bool dragging = false;
    TextLabel readoutLabel { {}, TextLabel::Style::small };   // live value ("Pitch now: 212 Hz")

    std::shared_ptr<IAudioNode> node;
    double sampleRate = 48000.0;
    std::vector<std::unique_ptr<Control>> controls;
    TextLabel latencyLabel { {}, TextLabel::Style::small };
    TextLabel adviceLabel { {}, TextLabel::Style::small };   // Pitch Shift: measured minimum buffer per mode
    int bufferSize = 0;
    bool isPitch() const;
    PushButton resetButton { "Reset", PushButton::Kind::neutral };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectInspector)
};

} // namespace vc::ui
