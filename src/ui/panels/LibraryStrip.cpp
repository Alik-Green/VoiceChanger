#include "LibraryStrip.h"

#include "ui/theme/Theme.h"

namespace vc::ui {

LibraryStrip::LibraryStrip (AudioEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    voiceBox.setTitle ("Voice");
    voiceBox.setTooltip ("The graph this channel runs. Your changes are saved automatically; picking another one keeps them.");
    voiceBox.setPlaceholder ("Unsaved voice");
    voiceBox.onChange = [this] (const juce::String& id)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<LibraryStrip> (this), id]
        {
            if (safe != nullptr)
                safe->apply (id.toStdString());
        });
    };
    saveAsButton.setTooltip ("Save a copy under a new name and switch to it (your changes are saved automatically)");
    saveAsButton.onClick = [this] { saveAs(); };
    menuButton.setTitle ("Voice options");
    menuButton.setTooltip ("Rename, duplicate, delete");
    menuButton.onClick = [this] { showMenu(); };
    for (auto* c : std::initializer_list<juce::Component*> { &caption, &voiceBox, &state, &saveAsButton, &menuButton })
        addAndMakeVisible (c);
    tick();
}

const VoicePreset* LibraryStrip::activePreset() const
{
    return engine.getLibrary().find (engine.getEditGraph());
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
        items.push_back ({ v->id, v->name, v->builtin ? "Starter voices (editing saves a copy)" : "My voices", true, detail });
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

    const bool pending = engine.isVoiceModified();
    const juce::String text = pending ? (p != nullptr && p->builtin ? juce::String ("Saving a copy...") : juce::String ("Saving..."))
                                      : p != nullptr && ! p->builtin ? juce::String ("Saved") : juce::String();
    if (text != lastState)
    {
        lastState = text;
        state.set (text, (int) (pending ? Role::warning : Role::success));
        state.setVisible (text.isNotEmpty());
        state.setTooltip ("Every change is saved into My Library automatically. Starter voices are read-only: "
                          "the first change saves a copy called \"My <name>\".");
        resized();
    }
}

void LibraryStrip::apply (const std::string& id)
{
    if (engine.getLibrary().find (id) == nullptr || id == engine.getEditGraph())
        return;
    // The current graph is autosaved first (applyLibraryVoice), so nothing to confirm.
    const auto error = engine.applyLibraryVoice (id);
    if (error.isNotEmpty())
    {
        const auto* p = engine.getLibrary().find (id);
        dialogs.message ("Couldn't load \"" + (p != nullptr ? p->name : juce::String()) + "\"", error + "\n\nThe voice kept running unchanged.");
    }
    tick();
    if (onApplied)
        onApplied();
}

void LibraryStrip::save()
{
    engine.saveEditedGraph();
    tick();
}

void LibraryStrip::saveAs()
{
    auto& lib = engine.getLibrary();
    const auto* p = activePreset();
    const auto base = p != nullptr ? (p->builtin ? "My " + p->name : p->name + " copy") : juce::String ("My voice");
    dialogs.prompt ("Save as", "NAME", lib.uniqueName (base), "Save copy", [this] (const juce::String& name)
    {
        const auto id = engine.saveEditedGraphAs (name);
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
        tick();
        if (onApplied)
            onApplied();
    }, VoiceLibrary::kMaxNameLength);
}

void LibraryStrip::showMenu()
{
    const auto* p = activePreset();
    const bool user = p != nullptr && ! p->builtin;
    juce::PopupMenu menu;
    menu.addItem (1, "Rename...", user);
    menu.addItem (2, "Duplicate", p != nullptr);
    menu.addSeparator();
    menu.addItem (4, "Delete from My Library...", user);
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
            safe->engine.saveEditedGraph();
            lib.duplicate (id);   // the channel keeps running the original
            safe->tick();
        }
        else if (r == 4)
        {
            const auto users = safe->engine.getChannelsUsing (id);
            safe->dialogs.confirm ("Delete \"" + v->name + "\"?",
                                   users.empty() ? juce::String ("It's removed from My Library.")
                                                 : "It's removed from My Library. The " + juce::String ((int) users.size())
                                                       + (users.size() == 1 ? " channel" : " channels")
                                                       + " running it keep the sound until you pick another voice.",
                                   "Delete",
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
    saveAsButton.setBounds (row (r.removeFromRight (saveAsButton.getIdealWidth())));
}

} // namespace vc::ui
