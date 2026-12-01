#include "VoicePanel.h"

#include "EqPanel.h"
#include "EffectInspector.h"
#include "LibraryStrip.h"
#include "ui/components/Catalogue.h"
#include "graph/VoiceChain.h"
#include "nodes/ParametricEqNode.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
int rowHeight() { return metrics().chainRowHeight; }
int endpointHeight() { return metrics().chainEndpointHeight; }
int connectorGap() { return metrics().chainConnectorGap; }
} // namespace

//==============================================================================
/** Fixed start / end of the chain ("Microphone", "Mixer > Limiter > Output"). */
class VoicePanel::Endpoint final : public juce::Component
{
public:
    Endpoint (juce::String t, Icon i) : text (std::move (t)), icon (i) { setInterceptsMouseClicks (false, false); }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (col (Role::divider));
        g.drawRoundedRectangle (r, r.getHeight() / 2.0f, 1.0f);
        auto inner = getLocalBounds().reduced (metrics().space3, 0);
        drawIcon (g, icon, inner.removeFromLeft (metrics().space4).toFloat().withSizeKeepingCentre ((float) (metrics().space3 + metrics().space0), (float) (metrics().space3 + metrics().space0)), col (Role::textSecondary));
        inner.removeFromLeft (metrics().space2);
        g.setColour (col (Role::textSecondary));
        g.setFont (Theme::get().small());
        g.drawFittedText (text, inner, juce::Justification::centredLeft, 1, 1.0f);
    }

private:
    juce::String text;
    Icon icon;
};

//==============================================================================
class VoicePanel::EffectRow final : public juce::Component
{
public:
    explicit EffectRow (juce::String effectId) : id (std::move (effectId))
    {
        power.setClickingTogglesState (true);
        power.setOnColourRole ((int) Role::success);
        for (auto* c : std::initializer_list<juce::Component*> { &power, &up, &down, &remove })
            addAndMakeVisible (c);
        setWantsKeyboardFocus (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void set (juce::String n, juce::String s, bool on, bool sel, bool first, bool last)
    {
        name = std::move (n);
        summary = std::move (s);
        power.setToggleState (on, juce::dontSendNotification);
        power.setTooltip (on ? "Turn " + name + " off" : "Turn " + name + " on");
        selected = sel;
        up.setEnabled (! first);
        down.setEnabled (! last);
        setTitle (name + ", " + summary);
        repaint();
    }
    void setSummary (const juce::String& s)
    {
        if (s != summary)
        {
            summary = s;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float rad = metrics().radiusControl;
        g.setColour (col (selected ? Role::raised : Role::panel));
        g.fillRoundedRectangle (r, rad);
        g.setColour (selected ? col (Role::accent) : col (Role::divider));
        g.drawRoundedRectangle (r, rad, selected ? 1.5f : 1.0f);
        if (hasKeyboardFocus (false))
        {
            g.setColour (col (Role::focus));
            g.drawRoundedRectangle (r.reduced ((float) metrics().space0), rad - 1.0f, 1.5f);
        }

        auto text = textArea;
        const bool on = power.getToggleState();
        g.setColour (on ? col (Role::text) : col (Role::textSecondary));
        g.setFont (Theme::get().body (true));
        g.drawFittedText (name, text.removeFromTop (text.getHeight() / 2), juce::Justification::bottomLeft, 1, 1.0f);
        g.setColour (col (Role::textSecondary));
        g.setFont (Theme::get().small());
        g.drawFittedText (summary, text, juce::Justification::topLeft, 1, 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (metrics().space2, 0);
        power.setBounds (r.removeFromLeft (metrics().inputHeight).withSizeKeepingCentre (metrics().inputHeight, metrics().inputHeight));
        r.removeFromLeft ((metrics().space1 + metrics().space0));
        remove.setBounds (r.removeFromRight (metrics().rowHeight).withSizeKeepingCentre (metrics().rowHeight, metrics().rowHeight));
        down.setBounds (r.removeFromRight (metrics().rowHeight).withSizeKeepingCentre (metrics().rowHeight, metrics().rowHeight));
        up.setBounds (r.removeFromRight (metrics().rowHeight).withSizeKeepingCentre (metrics().rowHeight, metrics().rowHeight));
        r.removeFromRight (metrics().space1);
        textArea = r.reduced (0, (metrics().space1 + metrics().space0));
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked() && onSelect)
            onSelect();
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey)
        {
            if (onRemove) onRemove();
            return true;
        }
        if (k == juce::KeyPress::spaceKey || k == juce::KeyPress::returnKey)
        {
            if (onSelect) onSelect();
            return true;
        }
        return false;
    }
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override { repaint(); }

    juce::String id, name, summary;
    bool selected = false;
    IconButton power { Icon::power, "On / off" }, up { Icon::arrowUp, "Move earlier in the chain" },
        down { Icon::arrowDown, "Move later in the chain" }, remove { Icon::trash, "Remove effect" };
    std::function<void()> onSelect, onRemove;

private:
    juce::Rectangle<int> textArea;
};

//==============================================================================
VoicePanel::VoicePanel (AudioEngine& e, DialogHost& d)
    : engine (e), dialogs (d),
      micEnd (std::make_unique<Endpoint> ("Microphone", Icon::mic)),
      outEnd (std::make_unique<Endpoint> ("Mixer (+ soundboard)  >  Limiter  >  Output", Icon::speaker))
{
    chainCard.setSubtitle ("Runs top to bottom");
    bypassAll.setOnColourRole ((int) Role::warning);
    bypassAll.setTooltip ("Skip every effect: clean, zero-latency path. Each effect's own on/off is kept.");
    bypassAll.onClick = [this]
    {
        if (onBypassClicked)
            onBypassClicked (bypassAll.getToggleState());
    };

    addButton.setTooltip ("Add an effect from the catalogue to the end of the chain");
    addButton.onClick = [this]
    {
        if (! customMode)
            showCatalogue();
        else if (onOpenGraph)
            onOpenGraph();
    };

    library = std::make_unique<LibraryStrip> (engine, dialogs);
    library->onApplied = [this] { voiceReplaced(); };
    addAndMakeVisible (*library);

    chainNote.setJustification (juce::Justification::topLeft);
    for (auto* c : std::initializer_list<juce::Component*> { &bypassAll, &addButton, micEnd.get(), outEnd.get(), &chainNote })
        chainCard.addAndMakeVisible (c);
    addAndMakeVisible (chainCard);

    eqPanel = std::make_unique<EqPanel> (dialogs);
    eqPanel->onBypassChanged = [this]
    {
        refresh();
        if (onChainChanged)
            onChainChanged();
    };
    inspectorCard.addChildComponent (*eqPanel);
    inspector = std::make_unique<EffectInspector>();
    inspectorCard.addChildComponent (*inspector);
    emptyText.setJustification (juce::Justification::topLeft);
    inspectorCard.addChildComponent (emptyText);
    addAndMakeVisible (inspectorCard);

    bypassAll.setToggleState (engine.isBypassed(), juce::dontSendNotification);
    refresh();
}

VoicePanel::~VoicePanel() = default;

juce::String VoicePanel::displayName (const std::vector<NodeSpec>& fx, const NodeSpec& effect)
{
    const auto* info = builtinNodeRegistry().find (effect.type);
    juce::String name = info != nullptr ? juce::String (info->displayName) : juce::String (effect.type);
    int sameType = 0, index = 0;
    for (const auto& f : fx)
        if (f.type == effect.type)
        {
            ++sameType;
            if (f.id == effect.id)
                index = sameType;
        }
    return sameType > 1 ? name + " " + juce::String (index) : name;
}

juce::String VoicePanel::summaryFor (const NodeSpec& spec) const
{
    auto node = engine.getGraph().getNode (spec.id);
    if (node == nullptr)
        return "Unavailable";
    if (node->isBypassed())
        return "Off";
    juce::String s;
    if (auto eq = std::dynamic_pointer_cast<ParametricEqNode> (node))
    {
        int n = 0;
        for (int b = 0; b < ParametricEqNode::numBands; ++b)
            if (eq->getParameter (std::string (ParametricEqNode::bandPrefix (b)) + "_on") >= 0.5f)
                ++n;
        s = n == 0 ? juce::String ("Flat (skipped)") : juce::String (n) + (n == 1 ? " band" : " bands");
    }
    const int lat = node->getLatencySamples();
    const double sr = engine.getGraph().getSampleRate() > 0.0 ? engine.getGraph().getSampleRate() : 48000.0;
    s << (s.isEmpty() ? "" : "  |  ") << (lat == 0 ? juce::String ("0 ms") : juce::String (lat * 1000.0 / sr, 1) + " ms");
    return s;
}

void VoicePanel::refresh()
{
    const bool wasCustom = customMode;
    customMode = engine.isCustomGraph();
    if (customMode)
    {
        // Every adjustable node in signal order (not the fixed mic / mixer /
        // soundboard / limiter / output).
        effects = voice::adjustableNodes (engine.getGraphSnapshot());
    }
    else
    {
        effects = engine.getVoiceEffects();
    }
    // Another channel's graph is being edited (picked in the Graph view): say whose.
    const auto channel = engine.getEditChannelOrEmpty();
    const juce::String whose = channel == "out_1" ? juce::String()
                             : channel.empty()    ? juce::String (" - not running on a channel")
                                                  : " - " + engine.getChannelName (channel);
    if (wasCustom != customMode || addButton.getButtonText().isEmpty() || whose != shownChannel)
    {
        shownChannel = whose;
        chainCard.setTitle ((customMode ? "Custom graph" : "Voice chain") + whose);
        chainCard.setSubtitle (customMode ? "Signal order" : "Runs top to bottom");
        addButton.setButtonText (customMode ? "Edit in Graph" : "Add effect");
        addButton.setTooltip (customMode ? "This voice has branches: change its wiring in the Graph workspace (Ctrl+4)"
                                         : "Add an effect from the catalogue to the end of the chain");
    }
    if (selectedId.isNotEmpty()
        && std::none_of (effects.begin(), effects.end(), [&] (const NodeSpec& n) { return selectedId == juce::String (n.id); }))
        selectedId = {};
    if (selectedId.isEmpty() && ! effects.empty())
        selectedId = effects.front().id;

    // Rebuild rows only if the list of ids changed (keeps focus while toggling).
    bool same = rows.size() == (int) effects.size();
    for (int i = 0; same && i < rows.size(); ++i)
        same = rows[i]->id == juce::String (effects[(size_t) i].id);
    if (! same)
    {
        rows.clear();
        for (const auto& fx : effects)
        {
            auto* row = rows.add (new EffectRow (fx.id));
            const juce::String id (fx.id);
            row->onSelect = [this, id] { selectEffect (id); };
            row->onRemove = [this, id] { removeEffect (id); };
            row->up.onClick = [this, id] { moveEffect (id, -1); };
            row->down.onClick = [this, id] { moveEffect (id, 1); };
            row->remove.onClick = [this, id] { removeEffect (id); };
            row->power.onClick = [this, row, id]
            {
                if (auto n = engine.getGraph().getNode (id.toStdString()))
                    n->setBypassed (! row->power.getToggleState());
                refresh();
                if (onChainChanged)
                    onChainChanged();
            };
            chainCard.addAndMakeVisible (row);
        }
    }
    for (int i = 0; i < rows.size(); ++i)
    {
        const auto& fx = effects[(size_t) i];
        auto node = engine.getGraph().getNode (fx.id);
        rows[i]->set (displayName (effects, fx), summaryFor (fx), node != nullptr && ! node->isBypassed(),
                      rows[i]->id == selectedId, i == 0, i == rows.size() - 1);
        rows[i]->up.setVisible (! customMode);
        rows[i]->down.setVisible (! customMode);
        rows[i]->remove.setVisible (! customMode);
        rows[i]->power.setVisible (node != nullptr && node->isBypassable());
    }

    const int latency = engine.getGraph().getLatencySamples();
    if (customMode)
        chainNote.setText ("Custom graph with branches: " + juce::String ((int) effects.size()) + " adjustable nodes. Latency "
                           + (latency == 0 ? juce::String ("0 ms") : juce::String (latency * 1000.0 / juce::jmax (1.0, engine.getGraph().getSampleRate()), 1) + " ms")
                           + "; parallel paths are lined up automatically.");
    else
    chainNote.setText (effects.empty()
                           ? juce::String ("No effects: the mic goes straight through (bit-exact, zero app latency).")
                           : "Chain latency: " + (latency == 0 ? juce::String ("0 ms (Tier A)")
                                                               : juce::String (latency * 1000.0 / juce::jmax (1.0, engine.getGraph().getSampleRate()), 1) + " ms (reported by the effects)")
                                 + ". Switched-off and flat effects are skipped entirely.");
    updateInspector();
    resized();
}

void VoicePanel::tick()
{
    library->tick();
    for (int i = 0; i < rows.size() && i < (int) effects.size(); ++i)
        rows[i]->setSummary (summaryFor (effects[(size_t) i]));
    if (eqPanel->isVisible())
        eqPanel->tick();
    if (inspector->isVisible())
    {
        inspector->setBufferSize (engine.getStatus().bufferSize);
        inspector->tick();
    }
}

void VoicePanel::saveToLibrary()
{
    library->save();
}

void VoicePanel::showCatalogue()
{
    if (customMode)   // adding to a chain would flatten the graph
    {
        if (onOpenGraph)
            onOpenGraph();
        return;
    }
    const auto& m = metrics();
    auto browser = std::make_unique<CatalogueBrowser> (catalogueEntries (builtinNodeRegistry(), true));
    browser->setSize (m.catalogueWidth, m.catalogueHeight);
    auto* b = browser.get();
    b->onChoose = [this] (const juce::String& typeId)
    {
        dialogs.close();   // destroys the browser
        addEffect (typeId);
    };
    dialogs.show ("Add effect", std::move (browser), { { "Cancel", PushButton::Kind::neutral, {} } });
    b->focusSearch();
}

void VoicePanel::selectEffect (const juce::String& id)
{
    selectedId = id;
    for (auto* r : rows)
        if (r->selected != (r->id == id))
        {
            r->selected = r->id == id;
            r->repaint();
        }
    updateInspector();
}

void VoicePanel::setBypassState (bool b)
{
    bypassAll.setToggleState (b, juce::dontSendNotification);
}

void VoicePanel::updateInspector()
{
    const NodeSpec* spec = nullptr;
    for (const auto& f : effects)
        if (juce::String (f.id) == selectedId)
            spec = &f;

    auto eq = spec != nullptr ? engine.getGraph().getNodeAs<ParametricEqNode> (spec->id) : nullptr;
    if (spec != nullptr)
    {
        const auto name = displayName (effects, *spec);
        inspectorCard.setTitle (name);
        const auto* info = builtinNodeRegistry().find (spec->type);
        inspectorCard.setSubtitle (info != nullptr ? juce::String (info->description) : juce::String());
        if (eq != nullptr && eqPanel->getNode() != eq)
            eqPanel->setNode (eq, name);
    }
    else
    {
        inspectorCard.setTitle ("Effect");
        inspectorCard.setSubtitle ({});
        eqPanel->setNode (nullptr, {});
    }
    auto generic = (spec != nullptr && eq == nullptr) ? engine.getGraph().getNode (spec->id) : nullptr;
    inspector->setSampleRate (engine.getGraph().getSampleRate());
    inspector->setNode (generic);
    eqPanel->setVisible (eq != nullptr);
    inspector->setVisible (generic != nullptr);
    emptyText.setVisible (eq == nullptr && generic == nullptr);
    emptyText.setText (spec == nullptr
                           ? "Add an effect with \"Add effect\" or pick a voice from My Library. With no effects the mic goes straight through "
                             "with zero app latency."
                           : "This effect isn't available.");
    inspectorCard.repaint();
}

void VoicePanel::applyEffects (const std::vector<NodeSpec>& fx, const juce::String& select)
{
    const auto error = engine.setVoiceEffects (fx);
    if (error.isNotEmpty())
        dialogs.message ("Couldn't change the voice", error + "\n\nThe voice kept running unchanged.");
    if (select.isNotEmpty())
        selectedId = select;
    refresh();
    if (onChainChanged)
        onChainChanged();
}

void VoicePanel::moveEffect (const juce::String& id, int delta)
{
    if (customMode)
        return;
    auto fx = engine.getVoiceEffects();
    for (size_t i = 0; i < fx.size(); ++i)
        if (juce::String (fx[i].id) == id)
        {
            const auto j = (size_t) juce::jlimit (0, (int) fx.size() - 1, (int) i + delta);
            if (j != i)
            {
                std::swap (fx[i], fx[j]);
                applyEffects (fx, id);
            }
            return;
        }
}

void VoicePanel::removeEffect (const juce::String& id)
{
    if (customMode)
        return;
    const auto fx = engine.getVoiceEffects();
    const auto it = std::find_if (fx.begin(), fx.end(), [&] (const NodeSpec& n) { return juce::String (n.id) == id; });
    if (it == fx.end())
        return;
    dialogs.confirm ("Remove " + displayName (fx, *it) + "?", "Its settings are removed with it.", "Remove", [this, id]
                     {
                         auto now = engine.getVoiceEffects();
                         now.erase (std::remove_if (now.begin(), now.end(),
                                                    [&] (const NodeSpec& n) { return juce::String (n.id) == id; }),
                                    now.end());
                         applyEffects (now, {});
                     }, true);
}

void VoicePanel::addEffect (const juce::String& typeId)
{
    if (customMode)
        return;
    const auto* info = builtinNodeRegistry().find (typeId.toStdString());
    if (info == nullptr || ! info->available)
        return;
    auto fx = engine.getVoiceEffects();
    NodeSpec n;
    n.type = info->typeId;
    n.id = voice::newEffectId (fx, n.type);
    fx.push_back (n);
    applyEffects (fx, n.id);
}

void VoicePanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    library->setBounds (r.removeFromTop (m.libraryStripHeight));
    r.removeFromTop (m.space3);
    chainCard.setBounds (r.removeFromLeft (juce::jlimit (metrics().chainColumnMin, metrics().chainColumnMax, r.getWidth() * 30 / 100)));
    r.removeFromLeft (m.space3);
    inspectorCard.setBounds (r);

    auto c = chainCard.getContentBounds();
    bypassAll.setBounds (c.removeFromTop (metrics().inputHeight).withWidth (juce::jmin (c.getWidth(), bypassAll.getIdealWidth())));
    c.removeFromTop (m.space3);
    micEnd->setBounds (c.removeFromTop (endpointHeight()));
    c.removeFromTop (connectorGap());
    for (auto* row : rows)
    {
        row->setBounds (c.removeFromTop (rowHeight()));
        c.removeFromTop (connectorGap());
    }
    addButton.setBounds (c.removeFromTop (metrics().space6));
    c.removeFromTop (connectorGap());
    outEnd->setBounds (c.removeFromTop (endpointHeight()));
    c.removeFromTop (m.space3);
    chainNote.setBounds (c.removeFromTop ((metrics().space6 + metrics().space4)));

    auto ic = inspectorCard.getContentBounds();
    eqPanel->setBounds (ic);
    inspector->setBounds (ic);
    emptyText.setBounds (ic.withHeight (juce::jmin (ic.getHeight(), 80)));
}

void VoicePanel::voiceReplaced()
{
    selectedId = {};
    refresh();
    if (onChainChanged)
        onChainChanged();
}

} // namespace vc::ui
