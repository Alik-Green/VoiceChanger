#include "LibraryStrip.h"

#include "ui/theme/Theme.h"

namespace vc::ui {

LibraryStrip::LibraryStrip (AudioEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    voiceBox.setTitle ("Voice");
    voiceBox.setTooltip ("Choose a voice from My Library");
    voiceBox.setPlaceholder ("Unsaved voice");
    voiceBox.onChange = [this] (const juce::String& id)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LibraryStrip> (this), id]
        {
            if (safe != nullptr)
                safe->apply (id.toStdString());
        });
    };
    saveButton.setTooltip ("Save the changes into this voice (Ctrl+S)");
    saveButton.onClick = [this] { save(); };
    saveAsButton.setTooltip ("Save the current chain as a new voice in My Library");
    saveAsButton.onClick = [this] { saveAs(); };
    menuButton.setTitle ("Voice options");
    menuButton.setTooltip ("Rename, duplicate, delete, revert");
    menuButton.onClick = [this] { showMenu(); };
    for (auto* c : std::initializer_list<juce::Component*> { &caption, &voiceBox, &state, &saveButton, &saveAsButton, &menuButton })
        addAndMakeVisible (c);
    tick();
}

const VoicePreset* LibraryStrip::activePreset() const
{
    return engine.getLibrary().find (engine.getLibrary().getActiveId());
}

void LibraryStrip::rebuildItems()
{
    std::vector<DropdownItem> items;
    for (const auto* v : engine.getLibrary().all())
    {
        const bool graphVoice = v->isGraphVoice();
        juce::String detail = graphVoice ? juce::String ("graph, ") + juce::String ((int) v->graph->nodes.size()) + " nodes"
                                         : v->effects.empty() ? juce::String ("no effects")
                                                              : juce::String ((int) v->effects.size()) + (v->effects.size() == 1 ? " effect" : " effects");
        items.push_back ({ v->id, v->name, v->builtin ? "Starter voices" : "My voices", true, detail });
    }
    voiceBox.setItems (std::move (items));
}

void LibraryStrip::tick()
{
    auto& lib = engine.getLibrary();
    if (lib.getChangeCounter() != seenChange && ! voiceBox.isPopupOpen())
    {
        seenChange = lib.getChangeCounter();
        rebuildItems();
    }
    const auto* p = activePreset();
    if (! voiceBox.isPopupOpen() && voiceBox.getSelectedId() != juce::String (p != nullptr ? p->id : std::string()))
        voiceBox.setSelectedId (p != nullptr ? juce::String (p->id) : juce::String());

    const bool custom = engine.isCustomGraph();
    const auto current = custom ? std::vector<NodeSpec> {} : engine.getVoiceEffects();
    if (p != nullptr && p->isGraphVoice())
        modified = ! lib.sameGraph (*p->graph, engine.getGraphSnapshot());
    else if (p != nullptr)
        modified = custom || ! lib.sameEffects (p->effects, current);
    else
        modified = custom || ! current.empty();
    const bool hasContent = custom || ! current.empty();
    const juce::String text = p == nullptr ? (hasContent ? juce::String ("Not saved") : juce::String())
                                           : modified ? juce::String ("Modified") : juce::String();
    if (text != lastState)
    {
        lastState = text;
        state.set (text, (int) Role::warning);
        state.setVisible (text.isNotEmpty());
        state.setTooltip (p != nullptr && p->builtin ? "Starter voices are read-only. Save as a new voice to keep your changes."
                                                     : "The live voice differs from the saved one.");
        resized();
    }
    const bool canSaveInPlace = p != nullptr && ! p->builtin && modified;
    // A changed starter (or an unsaved chain) only has one way to save: as a new voice.
    const bool showSaveAs = p != nullptr && ! p->builtin;
    if (saveAsButton.isVisible() != showSaveAs)
    {
        saveAsButton.setVisible (showSaveAs);
        resized();
    }
    saveButton.setEnabled (modified);
    const juce::String saveText = canSaveInPlace || p == nullptr || ! modified ? "Save" : "Save as new";
    if (saveButton.getButtonText() != saveText)
    {
        saveButton.setButtonText (saveText);
        resized();
    }
    saveButton.setTooltip (canSaveInPlace ? "Save the changes into \"" + p->name + "\" (Ctrl+S)"
                                          : "Save the current voice as a new voice (Ctrl+S)");
}

void LibraryStrip::apply (const std::string& id)
{
    auto& lib = engine.getLibrary();
    const auto* p = lib.find (id);
    if (p == nullptr)
        return;
    const auto doApply = [this, id]
    {
        auto& library = engine.getLibrary();
        const auto* preset = library.find (id);
        if (preset == nullptr)
            return;
        const auto error = preset->isGraphVoice() ? engine.setGraphVoice (*preset->graph)
                                                  : engine.setVoiceEffects (preset->effects);
        if (error.isNotEmpty())
        {
            dialogs.message ("Couldn't load \"" + preset->name + "\"", error + "\n\nThe voice kept running unchanged.");
            tick();
            return;
        }
        library.setActiveId (id);
        tick();
        if (onApplied)
            onApplied();
    };
    if (modified && (engine.isCustomGraph() || ! engine.getVoiceEffects().empty()) && id != lib.getActiveId())
    {
        voiceBox.setSelectedId (lib.getActiveId());   // until confirmed
        dialogs.confirm ("Discard your changes?",
                         "The current voice has unsaved changes. Loading \"" + p->name + "\" replaces them. "
                         "Use Save as first to keep them.",
                         "Load " + p->name, doApply, true);
        return;
    }
    doApply();
}

void LibraryStrip::save()
{
    const auto* p = activePreset();
    if (p != nullptr && ! p->builtin)
    {
        // A voice keeps its kind unless the live voice changed kind: a custom
        // graph can't be stored as a chain, and a chain voice edited into a
        // graph is saved as a graph voice (the file supports both per voice).
        if (engine.isCustomGraph() || p->isGraphVoice())
            engine.getLibrary().updateGraphVoice (p->id, engine.getGraphSnapshot());
        else
            engine.getLibrary().updateVoice (p->id, engine.getVoiceEffects());
        tick();
        return;
    }
    saveAs();
}

void LibraryStrip::saveAs()
{
    auto& lib = engine.getLibrary();
    const auto* p = activePreset();
    const auto base = p != nullptr ? (p->builtin ? "My " + p->name : p->name + " copy") : juce::String ("My voice");
    dialogs.prompt ("Save voice", "NAME", lib.uniqueName (base), "Save", [this] (const juce::String& name)
    {
        auto& library = engine.getLibrary();
        const auto id = engine.isCustomGraph() ? library.addGraphVoice (name, engine.getGraphSnapshot())
                                               : library.addChainVoice (name, engine.getVoiceEffects());
        if (id.empty())
        {
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LibraryStrip> (this)]
            {
                if (safe != nullptr)
                    safe->dialogs.message ("My Library is full",
                                           "You can keep up to " + juce::String (VoiceLibrary::kMaxUserVoices)
                                               + " voices. Delete some to make room.");
            });
            return;
        }
        library.setActiveId (id);
        tick();
    }, VoiceLibrary::kMaxNameLength);
}

void LibraryStrip::showMenu()
{
    const auto* p = activePreset();
    const bool user = p != nullptr && ! p->builtin;
    juce::PopupMenu menu;
    menu.addItem (1, "Rename...", user);
    menu.addItem (2, p != nullptr && p->builtin ? "Duplicate to edit" : "Duplicate", p != nullptr);
    menu.addItem (3, "Revert changes", p != nullptr && modified);
    menu.addSeparator();
    menu.addItem (4, "Delete...", user);
    const auto id = p != nullptr ? p->id : std::string();
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton),
                        [safe = juce::Component::SafePointer<LibraryStrip> (this), id] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& lib = safe->engine.getLibrary();
        const auto* v = lib.find (id);
        if (v == nullptr)
            return;
        if (r == 1)
        {
            safe->dialogs.prompt ("Rename voice", "NAME", v->name, "Rename", [safe, id] (const juce::String& name)
            {
                if (safe != nullptr)
                {
                    safe->engine.getLibrary().rename (id, name);
                    safe->tick();
                }
            }, VoiceLibrary::kMaxNameLength);
        }
        else if (r == 2)
        {
            const auto copy = lib.duplicate (id);
            if (! copy.empty())
            {
                // The live chain stays as it is; it now belongs to the copy
                // only if it was unmodified.
                if (! safe->modified)
                    lib.setActiveId (copy);
                safe->tick();
            }
        }
        else if (r == 3)
        {
            if (v->isGraphVoice())
                safe->engine.setGraphVoice (*v->graph);
            else
                safe->engine.setVoiceEffects (v->effects);
            safe->tick();
            if (safe->onApplied)
                safe->onApplied();
        }
        else if (r == 4)
        {
            safe->dialogs.confirm ("Delete \"" + v->name + "\"?",
                                   "It's removed from My Library. The voice you hear doesn't change.", "Delete",
                                   [safe, id]
                                   {
                                       if (safe != nullptr)
                                       {
                                           safe->engine.getLibrary().remove (id);
                                           safe->tick();
                                       }
                                   }, true);
        }
    });
}

void LibraryStrip::paint (juce::Graphics& g)
{
    const auto& m = metrics();
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), (float) m.radiusCard);
}

void LibraryStrip::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds().reduced (m.space3, 0);
    const auto row = [&] (juce::Rectangle<int> b) { return b.withSizeKeepingCentre (b.getWidth(), m.inputHeight); };
    caption.setBounds (r.removeFromLeft (m.labelColumn - m.space3));
    voiceBox.setBounds (row (r.removeFromLeft (juce::jmin (m.labelColumn * 2 + m.space6, r.getWidth() / 2))));
    r.removeFromLeft (m.space2);
    if (state.isVisible())
    {
        state.setBounds (r.removeFromLeft (state.getIdealWidth()).withSizeKeepingCentre (state.getIdealWidth(), m.rowHeight));
        r.removeFromLeft (m.space2);
    }
    menuButton.setBounds (row (r.removeFromRight (m.inputHeight)));
    r.removeFromRight (m.space1);
    if (saveAsButton.isVisible())
    {
        saveAsButton.setBounds (row (r.removeFromRight (saveAsButton.getIdealWidth())));
        r.removeFromRight (m.space1);
    }
    saveButton.setBounds (row (r.removeFromRight (saveButton.getIdealWidth())));
}

} // namespace vc::ui
