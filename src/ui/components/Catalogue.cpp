#include "Catalogue.h"

#include <algorithm>

#include "graph/VoiceChain.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

Icon iconForNodeType (const std::string& type)
{
    if (type == "input") return Icon::mic;
    if (type == "output") return Icon::speaker;
    if (type == "eq") return Icon::eq;
    if (type == "pitch_shift" || type == "neural_voice") return Icon::wand;
    if (type == "soundboard_source") return Icon::grid;
    if (type == "mixer" || type == "add" || type == "blend" || type == "subtract") return Icon::layers;
    if (type == "limiter" || type == "compressor" || type == "gate") return Icon::bolt;
    if (type == "delay" || type == "delay_comp" || type == "reverb") return Icon::clock;
    if (type == "gain" || type == "monitor_send") return Icon::headphones;
    if (type == "chorus") return Icon::loop;
    if (type == "noise_reduction") return Icon::denoise;
    if (type == "distortion" || type == "bitcrusher" || type == "robot" || type == "radio" || type == "whisper"
        || type == "vocoder" || type == "stutter") return Icon::waveform;
    if (type == "voice_isolation" || type == "hum_remover" || type == "de_esser") return Icon::denoise;
    if (type == "tremolo" || type == "vibrato" || type == "phaser" || type == "ring_mod" || type == "auto_wah"
        || type == "freq_shift") return Icon::sine;
    if (type == "filter") return Icon::eq;
    if (type == "stereo" || type == "pan" || type == "channels" || type == "stereo_split" || type == "stereo_join"
        || type == "crossfeed" || type == "panner_3d" || type == "direction_detect" || type == "direction_enhance") return Icon::headphones;
    if (type == "ducker" || type == "auto_level" || type == "transient" || type == "expander" || type == "multiband") return Icon::bolt;
    if (type == "doppler") return Icon::headphones;
    if (type == "looper") return Icon::loop;
    if (type == "crossover") return Icon::layers;
    if (type == "octaver") return Icon::wand;
    if (type == "exciter" || type == "reverse" || type == "granular" || type == "freeze") return Icon::waveform;
    if (type == "tone" || type.rfind ("ctl_", 0) == 0) return Icon::sine;
    if (type == "act_notify") return Icon::bell;
    if (type == "act_sound") return Icon::play;
    if (type == "act_app") return Icon::gear;
    if (type == "act_gate" || type == "act_switch") return Icon::power;
    if (type == "trig_timer" || type == "trig_delay" || type == "trig_hold" || type == "trig_cooldown") return Icon::clock;
    if (type == "trig_keyword") return Icon::mic;
    if (type == "trig_button") return Icon::check;
    if (type.rfind ("trig_", 0) == 0) return Icon::trigger;
    if (type == "subgraph" || type == "sub_in" || type == "sub_out") return Icon::subgraph;
    return Icon::graph;
}

std::vector<CatalogueEntry> catalogueEntries (const NodeRegistry& registry, bool effectsOnly)
{
    std::vector<CatalogueEntry> out;
    for (const auto* info : registry.list())
    {
        if (effectsOnly ? ! voice::isCatalogueType (*info) : info->category == "Internal")
            continue;
        CatalogueEntry e;
        e.id = info->typeId;
        e.name = info->displayName;
        e.category = info->category;
        e.description = info->description;
        e.enabled = info->available;
        e.icon = iconForNodeType (info->typeId);
        if (! info->available)
            e.note = "coming soon";
        else if (info->typeId == "pitch_shift" || info->typeId == "noise_reduction" || info->typeId == "voice_isolation")
            e.note = "adds latency";
        out.push_back (e);
    }
    // Enabled first, then by category and name (stable for the UI).
    std::stable_sort (out.begin(), out.end(), [] (const CatalogueEntry& a, const CatalogueEntry& b)
    {
        if (a.enabled != b.enabled) return a.enabled;
        if (a.category != b.category) return a.category < b.category;
        return a.name < b.name;
    });
    return out;
}

//==============================================================================
CatalogueBrowser::CatalogueBrowser (std::vector<CatalogueEntry> e, bool singleClickChooses)
    : entries (std::move (e)), singleClick (singleClickChooses)
{
    search.setTextToShowWhenEmpty ("Search effects", col (Role::textDisabled));
    styleTextField (search);
    search.setTitle ("Search");
    search.addListener (this);
    addAndMakeVisible (search);

    for (const auto& entry : entries)
        if (! categories.contains (entry.category))
            categories.add (entry.category);
    categories.sort (true);
    categories.insert (0, "All");
    for (const auto& c : categories)
    {
        auto* chip = chips.add (new ToggleChip (c));
        chip->setClickingTogglesState (false);
        chip->setToggleState (c == "All", juce::dontSendNotification);
        chip->onClick = [this, c]
        {
            category = c == "All" ? juce::String() : c;
            for (auto* other : chips)
                other->setToggleState (other->getButtonText() == c, juce::dontSendNotification);
            refilter();
        };
        addAndMakeVisible (chip);
    }

    list.setRowHeight (metrics().catalogueRowHeight);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setTitle ("Effects");
    addAndMakeVisible (list);
    refilter();
}

CatalogueBrowser::~CatalogueBrowser()
{
    search.removeListener (this);
}

void CatalogueBrowser::focusSearch()
{
    if (search.isShowing())
        search.grabKeyboardFocus();
}

void CatalogueBrowser::setSearchText (const juce::String& t)
{
    search.setText (t, true);
    refilter();
}

void CatalogueBrowser::refilter()
{
    const auto q = search.getText().trim();
    visible.clear();
    for (int i = 0; i < (int) entries.size(); ++i)
    {
        const auto& e = entries[(size_t) i];
        if (category.isNotEmpty() && e.category != category)
            continue;
        if (q.isNotEmpty() && ! e.name.containsIgnoreCase (q) && ! e.category.containsIgnoreCase (q)
            && ! e.description.containsIgnoreCase (q))
            continue;
        visible.push_back (i);
    }
    list.updateContent();
    int first = -1;
    for (int r = 0; r < (int) visible.size() && first < 0; ++r)
        if (entries[(size_t) visible[(size_t) r]].enabled)
            first = r;
    list.selectRow (first);
    list.repaint();
}

void CatalogueBrowser::choose (int row)
{
    if (row < 0 || row >= (int) visible.size())
        return;
    const auto& e = entries[(size_t) visible[(size_t) row]];
    if (e.enabled && onChoose)
        onChoose (e.id);
}

void CatalogueBrowser::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
{
    if (row < 0 || row >= (int) visible.size())
        return;
    const auto& th = Theme::get();
    const auto& m = th.m();
    const auto& e = entries[(size_t) visible[(size_t) row]];
    auto r = juce::Rectangle<int> (0, 0, w, h).reduced (0, m.space0);
    if (selected)
    {
        g.setColour (col (Role::hover));
        g.fillRoundedRectangle (r.toFloat(), m.radiusControl);
    }
    r.reduce (m.space2, 0);
    const auto ink = e.enabled ? col (Role::text) : col (Role::textDisabled);
    drawIcon (g, e.icon, r.removeFromLeft ((int) m.iconMedium).toFloat().withSizeKeepingCentre (m.iconMedium, m.iconMedium),
              e.enabled ? col (Role::accent) : col (Role::textDisabled));
    r.removeFromLeft (m.space3);

    auto top = r.removeFromTop (h / 2);
    g.setFont (th.small());
    const auto tag = e.category + (e.note.isNotEmpty() ? "  |  " + e.note : juce::String());
    // Narrow lists drop the tag; the category chips filter instead.
    if (w >= 300 || e.note.isNotEmpty())
    {
        const auto shown = w >= 300 ? tag : e.note;
        const int tagW = juce::GlyphArrangement::getStringWidthInt (th.small(), shown) + m.space3;
        g.setColour (col (Role::textSecondary));
        g.drawText (shown, top.removeFromRight (tagW), juce::Justification::bottomRight);
    }
    g.setColour (ink);
    g.setFont (th.body (true));
    g.drawText (e.name, top, juce::Justification::bottomLeft);
    g.setFont (th.small());
    g.setColour (e.enabled ? col (Role::textSecondary) : col (Role::textDisabled));
    g.drawFittedText (e.description, r, juce::Justification::topLeft, 1, 1.0f);
}

void CatalogueBrowser::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (singleClick)
        choose (row);
}

void CatalogueBrowser::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    choose (row);
}

void CatalogueBrowser::returnKeyPressed (int row)
{
    choose (row);
}

juce::String CatalogueBrowser::getNameForRow (int row)
{
    if (row < 0 || row >= (int) visible.size())
        return {};
    const auto& e = entries[(size_t) visible[(size_t) row]];
    return e.name + ", " + e.category + (e.enabled ? juce::String() : ", unavailable") + ". " + e.description;
}

bool CatalogueBrowser::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::downKey || k == juce::KeyPress::upKey)
    {
        const int n = (int) visible.size();
        if (n == 0)
            return true;
        int row = list.getSelectedRow();
        const int step = k == juce::KeyPress::downKey ? 1 : -1;
        for (int i = 0; i < n; ++i)
        {
            row = juce::jlimit (0, n - 1, row + step);
            if (entries[(size_t) visible[(size_t) row]].enabled)
                break;
        }
        list.selectRow (row);
        return true;
    }
    return false;
}

void CatalogueBrowser::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    search.setBounds (r.removeFromTop (m.inputHeight));
    r.removeFromTop (m.space2);
    // Category chips wrap onto as many lines as needed.
    int x = 0, y = r.getY();
    for (auto* chip : chips)
    {
        const int w = chip->getIdealWidth();
        if (x > 0 && x + w > r.getWidth())
        {
            x = 0;
            y += m.rowHeight + m.space1;
        }
        chip->setBounds (r.getX() + x, y, w, m.rowHeight);
        x += w + m.space1;
    }
    r.setTop (y + m.rowHeight + m.space2);
    list.setBounds (r);
}

void CatalogueBrowser::setSearchPlaceholder (const juce::String& t)
{
    search.setTextToShowWhenEmpty (t, col (Role::textDisabled));
}

juce::var CatalogueBrowser::getDragSourceDescription (const juce::SparseSet<int>& rows)
{
    if (! dragEnabled || rows.isEmpty())
        return {};
    const int row = rows[0];
    if (row < 0 || row >= (int) visible.size())
        return {};
    const auto& e = entries[(size_t) visible[(size_t) row]];
    return e.enabled ? juce::var ("node:" + e.id) : juce::var();
}

} // namespace vc::ui
