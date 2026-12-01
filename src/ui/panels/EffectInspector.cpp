#include "EffectInspector.h"

#include "nodes/PitchBufferAdvice.h"
#include "nodes/PitchShiftNode.h"
#include "ui/theme/Theme.h"

#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

namespace vc::ui {

namespace {

juce::String formatValue (const ParamDescriptor& d, double v)
{
    const int decimals = d.step >= 1.0f ? 0 : d.step >= 0.1f ? 1 : 2;
    juce::String unit (d.unit);
    if (unit == "Hz" && v >= 1000.0)
        return juce::String (v / 1000.0, v >= 10000.0 ? 1 : 2) + " kHz";
    if (unit == "ms" && v >= 1000.0)
        return juce::String (v / 1000.0, 2) + " s";
    juce::String s = decimals == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, decimals);   // (v, 0) prints every digit
    if ((unit == "dB" || unit == "st" || unit == "ct") && v > 0.0)
        s = "+" + s;
    if (unit.isEmpty())
        return s;
    return unit == "%" || unit == ":1" ? s + unit : s + " " + unit;
}

juce::String ms (int samples, double sr)
{
    const double v = samples * 1000.0 / sr;   // (juce::String (x, 0) would print every digit)
    return (v < 10.0 ? juce::String (v, 1) : juce::String (juce::roundToInt (v))) + " ms";
}

/**
    Measures the pitch modes' minimum buffer once per sample rate on a
    background thread (~0.5-1 s of CPU) and keeps the results for the session.
*/
class PitchAdviceCache
{
public:
    static PitchAdviceCache& get()
    {
        static PitchAdviceCache instance;
        return instance;
    }

    /** The results for `sr`, or nullptr while they are being measured (starts the measurement). */
    const std::vector<PitchModeAdvice>* lookup (double sr)
    {
        const int key = (int) std::lround (sr);
        std::lock_guard<std::mutex> l (lock);
        if (auto it = done.find (key); it != done.end())
            return &it->second;
        if (running == 0)
        {
            if (worker.joinable())
                worker.join();
            running = key;
            worker = std::thread ([this, key]
            {
                auto res = measurePitchAdvice ((double) key, 0.5, &cancel);
                std::lock_guard<std::mutex> g (lock);
                if (! cancel.load())
                    done[key] = std::move (res);
                running = 0;
            });
        }
        return nullptr;
    }

    ~PitchAdviceCache()
    {
        cancel = true;
        if (worker.joinable())
            worker.join();
    }

private:
    std::mutex lock;
    std::map<int, std::vector<PitchModeAdvice>> done;
    int running = 0;
    std::thread worker;
    std::atomic<bool> cancel { false };
};

// Sizes come from the theme tokens (docs/DESIGN.md).
int knobWidth() { return metrics().knobWidth; }
int knobHeight() { return metrics().knobHeight; }
int controlRowHeight() { return metrics().inputHeight; }
int controlGap() { return metrics().space3; }

} // namespace

struct EffectInspector::Control
{
    ParamDescriptor desc;
    std::unique_ptr<Knob> knob;
    std::unique_ptr<ToggleChip> toggle;
    std::unique_ptr<SegmentedControl> segments;
    std::unique_ptr<TextLabel> caption;
    juce::StringArray longItems, shortItems;   // choices: with / without the per-option detail

    juce::Component* component() const
    {
        if (knob) return knob.get();
        if (toggle) return toggle.get();
        return segments.get();
    }
};

EffectInspector::EffectInspector()
{
    latencyLabel.setJustification (juce::Justification::centredLeft);
    latencyLabel.setColourRole ((int) Role::textSecondary);
    addAndMakeVisible (latencyLabel);
    adviceLabel.setJustification (juce::Justification::topLeft);
    adviceLabel.setColourRole ((int) Role::textSecondary);
    addChildComponent (adviceLabel);
    resetButton.setTooltip ("Reset every setting of this effect to its default");
    resetButton.onClick = [this]
    {
        if (node == nullptr)
            return;
        editStep ("Reset settings", [this]
        {
            for (const auto& d : node->getParameterDescriptors())
                node->setParameter (d.id, d.defaultValue);
        });
        syncFromNode();
    };
    addAndMakeVisible (resetButton);
    readoutLabel.setJustification (juce::Justification::centredLeft);
    readoutLabel.setColourRole ((int) Role::accent);
    addChildComponent (readoutLabel);
}

void EffectInspector::editStep (const juce::String& name, const std::function<void()>& edit)
{
    const bool step = ! dragging && onEditBegin != nullptr;
    if (step)
        onEditBegin (name);
    edit();
    if (step && onEditEnd != nullptr)
        onEditEnd();
}

EffectInspector::~EffectInspector() = default;

void EffectInspector::setSampleRate (double sr)
{
    sr = sr > 0.0 ? sr : 48000.0;
    if (sr == sampleRate)
        return;
    sampleRate = sr;
    auto n = std::move (node);   // labels include ms values: rebuild
    setNode (std::move (n));
}

bool EffectInspector::waitForPitchAdvice (double sr, int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (PitchAdviceCache::get().lookup (sr) == nullptr)
    {
        if (juce::Time::getMillisecondCounter() > end)
            return false;
        juce::Thread::sleep (50);
    }
    return true;
}

void EffectInspector::setBufferSize (int samples)
{
    if (samples == bufferSize)
        return;
    bufferSize = samples;
    updateAdvice();
}

bool EffectInspector::isPitch() const
{
    return std::dynamic_pointer_cast<PitchShiftNode> (node) != nullptr;
}

void EffectInspector::updateAdvice()
{
    adviceLabel.setVisible (isPitch());
    if (! isPitch())
        return;
    const auto rateText = juce::String (sampleRate / 1000.0, sampleRate == std::floor (sampleRate / 1000.0) * 1000.0 ? 0 : 1) + " kHz";
    const auto* advice = PitchAdviceCache::get().lookup (sampleRate);
    if (advice == nullptr)
    {
        adviceLabel.setText ("Measuring the minimum buffer size for each mode at " + rateText + " on this PC...");
        adviceLabel.setColourRole ((int) Role::textSecondary);
        return;
    }
    const int current = std::clamp ((int) std::lround (node->getParameter ("mode")), 0, PitchShiftNode::numModes - 1);
    juce::StringArray parts;
    int currentMin = 0;
    for (const auto& a : *advice)
    {
        const juce::String size = a.minBlockSize > 0 ? juce::String (a.minBlockSize) : juce::String ("> 1024");
        parts.add (juce::String (PitchShiftNode::modeName (a.mode)) + " " + size);
        if (a.mode == current)
            currentMin = a.minBlockSize;
    }
    juce::String text = "Minimum buffer at " + rateText + ", measured on this PC (p99 block time <= "
                        + juce::String ((int) pitchAdviceP99BudgetPct) + " % of the period): " + parts.joinIntoString (", ")
                        + " samples.";
    const bool tooSmall = bufferSize > 0 && (currentMin == 0 || bufferSize < currentMin);
    if (bufferSize > 0)
        text << (tooSmall ? " Your buffer (" + juce::String (bufferSize) + ") is below this mode's minimum: dropouts are likely."
                          : " Your buffer: " + juce::String (bufferSize) + ".");
    // Two short lines lead with what matters for the current mode; the full
    // per-mode table is the tooltip (the label is narrow in the Graph editor).
    juce::String brief = "Minimum buffer for this mode at " + rateText + ": "
                         + (currentMin > 0 ? juce::String (currentMin) + " samples" : juce::String ("over 1024 samples")) + " (measured on this PC).";
    if (bufferSize > 0)
        brief << (tooSmall ? " Yours (" + juce::String (bufferSize) + ") is below it: dropouts are likely."
                           : " Yours: " + juce::String (bufferSize) + ".");
    adviceLabel.setText (brief);
    if (text != adviceLabel.getTooltip())
        adviceLabel.setTip (text);
    adviceLabel.setColourRole (tooSmall ? (int) Role::warning : (int) Role::textSecondary);
}

void EffectInspector::setNode (std::shared_ptr<IAudioNode> n)
{
    if (n == node)
        return;
    if (dragging)
    {
        dragging = false;
        if (onEditEnd != nullptr)
            onEditEnd();
    }
    node = std::move (n);
    controls.clear();
    readoutLabel.setText ({});
    readoutLabel.setVisible (false);
    if (node != nullptr)
    {
        for (const auto& d : node->getParameterDescriptors())
        {
            auto c = std::make_unique<Control>();
            c->desc = d;
            const std::string id = d.id;
            if (d.kind == ParamKind::toggle)
            {
                c->toggle = std::make_unique<ToggleChip> (juce::String (d.name));
                c->toggle->setClickingTogglesState (true);
                c->toggle->onClick = [this, id, t = c->toggle.get()]
                {
                    if (node)
                        editStep ("Change " + t->getButtonText(),
                                  [this, id, t] { node->setParameter (id, t->getToggleState() ? 1.0f : 0.0f); });
                };
            }
            else if (d.kind == ParamKind::choice)
            {
                juce::StringArray items, tips;
                auto pitch = std::dynamic_pointer_cast<PitchShiftNode> (node);
                for (size_t k = 0; k < d.choices.size(); ++k)
                {
                    juce::String item (d.choices[k]);
                    c->shortItems.add (item);
                    if (pitch != nullptr && d.id == "mode")   // show each mode's cost up front
                    {
                        const auto cost = ms (pitch->latencyForMode ((int) k), sampleRate);
                        item << "  " << cost;
                        tips.add (juce::String (d.choices[k]) + ": " + cost + " latency");
                    }
                    items.add (item);
                }
                c->longItems = items;
                c->segments = std::make_unique<SegmentedControl> (items);
                c->segments->setItemTooltips (tips);
                c->segments->setTitle (juce::String (d.name));
                c->segments->onChange = [this, id, name = juce::String (d.name)] (int i)
                {
                    if (node)
                        editStep ("Change " + name, [this, id, i] { node->setParameter (id, (float) i); });
                    tick();
                };
                c->caption = std::make_unique<TextLabel> (juce::String (d.name), TextLabel::Style::small);
                c->caption->setColourRole ((int) Role::textSecondary);
                addAndMakeVisible (*c->caption);
            }
            else
            {
                c->knob = std::make_unique<Knob> (juce::String (d.name), d.minValue, d.maxValue, d.defaultValue, d.step);
                if (d.hasCentre && d.centre > d.minValue && d.centre < d.maxValue)
                    c->knob->setSkewForCentre (d.centre);
                else if (d.logScale && d.minValue > 0.0f)
                    c->knob->setSkewForCentre (std::sqrt ((double) d.minValue * d.maxValue));
                c->knob->setFormatter ([d] (double v) { return formatValue (d, v); });
                c->knob->slider().setDoubleClickReturnValue (true, d.defaultValue);
                c->knob->setTitle (juce::String (d.name));
                c->knob->onChange = [this, id, name = juce::String (d.name)] (double v)
                {
                    if (node)
                        editStep ("Change " + name, [this, id, v] { node->setParameter (id, (float) v); });
                };
                // A drag is one undo step (begin at the press, end at the release).
                c->knob->slider().onDragStart = [this, name = juce::String (d.name)]
                {
                    if (onEditBegin != nullptr)
                        onEditBegin ("Change " + name);
                    dragging = true;
                };
                c->knob->slider().onDragEnd = [this]
                {
                    dragging = false;
                    if (onEditEnd != nullptr)
                        onEditEnd();
                };
            }
            addAndMakeVisible (c->component());
            controls.push_back (std::move (c));
        }
    }
    syncFromNode();
    resized();
}

void EffectInspector::syncFromNode()
{
    if (node == nullptr)
        return;
    for (auto& c : controls)
    {
        const float v = node->getParameter (c->desc.id);
        if (c->knob && std::abs (c->knob->getValue() - v) > 1e-6 && ! c->knob->slider().isMouseButtonDown())
        {
            c->knob->setValue (v);
            c->knob->repaint();
        }
        if (c->toggle && c->toggle->getToggleState() != (v >= 0.5f))
            c->toggle->setToggleState (v >= 0.5f, juce::dontSendNotification);
        if (c->segments && c->segments->getSelectedIndex() != (int) std::lround (v))
            c->segments->setSelectedIndex ((int) std::lround (v), juce::dontSendNotification);
    }
    // Short line (fits the narrow Graph inspector); the explanation is the tooltip.
    latencyLabel.setText (latencyText (false));
    if (const auto tip = latencyText (true); tip != latencyLabel.getTooltip())
        latencyLabel.setTip (tip);
    updateAdvice();
    const juce::String readout (node->getReadout());
    if (readout != readoutLabel.getText() || readout.isNotEmpty() != readoutLabel.isVisible())
    {
        readoutLabel.setText (readout);
        if (readout.isNotEmpty() != readoutLabel.isVisible())
        {
            readoutLabel.setVisible (readout.isNotEmpty());
            resized();
        }
    }
}

juce::String EffectInspector::latencyText (bool full) const
{
    if (node == nullptr)
        return {};
    const double sr = sampleRate;
    juce::String s;
    const int lat = node->getLatencySamples();
    if (! full)
    {
        s << "Latency " << (lat == 0 ? juce::String ("0 ms") : ms (lat, sr));
        if (const int creative = node->getCreativeDelaySamples(); creative > 0)
            s << "  |  creative delay " << ms (creative, sr);
        return s;
    }
    s << "Latency: " << (lat == 0 ? juce::String ("0 ms (no added delay)")
                                  : ms (lat, sr) + " (" + juce::String (lat) + " samples, reported by the effect; the tests measure the same value)");
    if (const int creative = node->getCreativeDelaySamples(); creative > 0)
        s << "\nCreative delay " << ms (creative, sr) << " (part of the sound, not latency)";
    return s;
}

void EffectInspector::tick()
{
    syncFromNode();
}

int EffectInspector::segmentRows (Control& c, int width)
{
    // Labels with their detail ("Balanced  50 ms") when they fit in two rows,
    // otherwise the plain names (the detail moves to each segment's tooltip
    // and the latency line) - never truncated.
    c.segments->setItems (c.longItems);
    if (int rows = c.segments->getRowsForWidth (width); rows <= 2 || c.shortItems == c.longItems)
        return rows;
    c.segments->setItems (c.shortItems);
    return c.segments->getRowsForWidth (width);
}

int EffectInspector::getIdealHeight (int width) const
{
    int h = metrics().space5 + controlGap();   // latency line + reset
    if (isPitch())
        h += metrics().inputHeight + metrics().space1 + controlGap();   // minimum-buffer advice (2 lines)
    if (readoutLabel.isVisible())
        h += metrics().captionHeight + controlGap();
    int knobs = 0;
    for (const auto& c : controls)
    {
        if (c->segments) h += 18 + controlRowHeight() * segmentRows (*c, width) + controlGap();
        else if (c->toggle) h += controlRowHeight() + controlGap();
        else ++knobs;
    }
    const int perRow = juce::jmax (1, width / knobWidth());
    h += ((knobs + perRow - 1) / perRow) * (knobHeight() + controlGap());
    return h;
}

void EffectInspector::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (metrics().space5);
    resetButton.setBounds (top.removeFromRight (resetButton.getIdealWidth()));
    top.removeFromRight (controlGap());
    latencyLabel.setBounds (top);
    r.removeFromTop (controlGap());
    if (readoutLabel.isVisible())
    {
        readoutLabel.setBounds (r.removeFromTop (metrics().captionHeight));
        r.removeFromTop (controlGap());
    }
    if (adviceLabel.isVisible())
    {
        adviceLabel.setBounds (r.removeFromTop (metrics().inputHeight + metrics().space1));
        r.removeFromTop (controlGap());
    }

    // Choices and toggles first (they change what the knobs do), then knobs.
    for (auto& c : controls)
        if (c->segments)
        {
            c->caption->setBounds (r.removeFromTop (metrics().captionHeight));
            const int rows = segmentRows (*c, r.getWidth());   // also picks long / short labels
            const int w = juce::jmin (r.getWidth(), juce::jmax (c->segments->getMinimumWidth(), c->segments->getIdealWidth()));
            c->segments->setBounds (r.removeFromTop (controlRowHeight() * rows).withWidth (w));
            r.removeFromTop (controlGap());
        }
    auto toggles = r.removeFromTop (0);
    bool anyToggle = false;
    for (auto& c : controls)
        if (c->toggle)
        {
            if (! anyToggle)
            {
                toggles = r.removeFromTop (controlRowHeight());
                r.removeFromTop (controlGap());
                anyToggle = true;
            }
            c->toggle->setBounds (toggles.removeFromLeft (c->toggle->getIdealWidth()));
            toggles.removeFromLeft (controlGap());
        }
    const int perRow = juce::jmax (1, r.getWidth() / knobWidth());
    int i = 0;
    for (auto& c : controls)
        if (c->knob)
        {
            const int col = i % perRow, row = i / perRow;
            c->knob->setBounds (r.getX() + col * knobWidth(), r.getY() + row * (knobHeight() + controlGap()), knobWidth(), knobHeight());
            ++i;
        }
}

} // namespace vc::ui
