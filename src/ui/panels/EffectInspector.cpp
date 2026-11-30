#include "EffectInspector.h"

#include "nodes/PitchShiftNode.h"
#include "ui/theme/Theme.h"

#include <cmath>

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
    juce::String s (v, decimals);
    if ((unit == "dB" || unit == "st" || unit == "ct") && v > 0.0)
        s = "+" + s;
    if (unit.isEmpty())
        return s;
    return unit == "%" || unit == ":1" ? s + unit : s + " " + unit;
}

juce::String ms (int samples, double sr)
{
    return juce::String (samples * 1000.0 / sr, samples * 1000.0 / sr < 10.0 ? 1 : 0) + " ms";
}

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
    resetButton.setTooltip ("Reset every setting of this effect to its default");
    resetButton.onClick = [this]
    {
        if (node == nullptr)
            return;
        for (const auto& d : node->getParameterDescriptors())
            node->setParameter (d.id, d.defaultValue);
        syncFromNode();
    };
    addAndMakeVisible (resetButton);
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

void EffectInspector::setNode (std::shared_ptr<IAudioNode> n)
{
    if (n == node)
        return;
    node = std::move (n);
    controls.clear();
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
                    if (node) node->setParameter (id, t->getToggleState() ? 1.0f : 0.0f);
                };
            }
            else if (d.kind == ParamKind::choice)
            {
                juce::StringArray items;
                auto pitch = std::dynamic_pointer_cast<PitchShiftNode> (node);
                for (size_t k = 0; k < d.choices.size(); ++k)
                {
                    juce::String item (d.choices[k]);
                    if (pitch != nullptr && d.id == "mode")   // show each mode's cost up front
                        item << "  " << ms (pitch->latencyForMode ((int) k), sampleRate);
                    items.add (item);
                }
                c->segments = std::make_unique<SegmentedControl> (items);
                c->segments->setTitle (juce::String (d.name));
                c->segments->onChange = [this, id] (int i)
                {
                    if (node) node->setParameter (id, (float) i);
                    tick();
                };
                c->caption = std::make_unique<TextLabel> (juce::String (d.name), TextLabel::Style::small);
                c->caption->setColourRole ((int) Role::textSecondary);
                addAndMakeVisible (*c->caption);
            }
            else
            {
                c->knob = std::make_unique<Knob> (juce::String (d.name), d.minValue, d.maxValue, d.defaultValue, d.step);
                if (d.logScale && d.minValue > 0.0f)
                    c->knob->setSkewForCentre (std::sqrt ((double) d.minValue * d.maxValue));
                c->knob->setFormatter ([d] (double v) { return formatValue (d, v); });
                c->knob->slider().setDoubleClickReturnValue (true, d.defaultValue);
                c->knob->setTitle (juce::String (d.name));
                c->knob->onChange = [this, id] (double v)
                {
                    if (node) node->setParameter (id, (float) v);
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
    latencyLabel.setText (latencyText());
}

juce::String EffectInspector::latencyText() const
{
    if (node == nullptr)
        return {};
    const double sr = sampleRate;
    juce::String s;
    const int lat = node->getLatencySamples();
    s << "Latency: " << (lat == 0 ? juce::String ("0 ms (no added delay)")
                                  : ms (lat, sr) + " (reported by the effect; CI measures the same value)");
    if (const int creative = node->getCreativeDelaySamples(); creative > 0)
        s << "  |  Creative delay " << ms (creative, sr) << " (part of the sound, not latency)";
    return s;
}

void EffectInspector::tick()
{
    syncFromNode();
}

int EffectInspector::getIdealHeight (int width) const
{
    int h = 24 + controlGap();   // latency line + reset
    int knobs = 0;
    for (const auto& c : controls)
    {
        if (c->segments) h += 18 + controlRowHeight() + controlGap();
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

    // Choices and toggles first (they change what the knobs do), then knobs.
    for (auto& c : controls)
        if (c->segments)
        {
            c->caption->setBounds (r.removeFromTop (metrics().captionHeight));
            c->segments->setBounds (r.removeFromTop (controlRowHeight()).withWidth (juce::jmin (r.getWidth(), juce::jmax (c->segments->getMinimumWidth(), c->segments->getIdealWidth()))));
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
