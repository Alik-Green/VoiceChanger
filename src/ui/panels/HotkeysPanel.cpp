#include "HotkeysPanel.h"

#include "ui/theme/Theme.h"

namespace vc::ui {

using namespace hotkeys;

//==============================================================================
// KeyCaptureField

KeyCaptureField::KeyCaptureField()
{
    setWantsKeyboardFocus (true);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTitle ("Hotkey keys");
}

KeyCaptureField::~KeyCaptureField()
{
    if (listening && onListeningChanged)
        onListeningChanged (false);
}

void KeyCaptureField::startListening()
{
    if (listening || ! isEnabled())
        return;
    listening = true;
    armed = false;
    modsSeen = singleModifier = modifierKeysSeen = 0;
    hint = {};
    startedAt = juce::Time::getMillisecondCounterHiRes();
    if (! hasKeyboardFocus (false) && isShowing())
        grabKeyboardFocus();
    if (onListeningChanged)
        onListeningChanged (true);
    startTimer (15);
    repaint();
}

void KeyCaptureField::stopListening()
{
    if (! listening)
        return;
    listening = false;
    stopTimer();
    if (onListeningChanged)
        onListeningChanged (false);
    repaint();
}

void KeyCaptureField::finish (const KeyChord& c)
{
    chord = c;
    stopListening();
    if (onCapture)
        onCapture (c);
}

void KeyCaptureField::timerCallback()
{
    if (juce::Time::getMillisecondCounterHiRes() - startedAt > 15000.0)
    {
        stopListening();   // nothing pressed for 15 s
        return;
    }
    if (! isKeyDown)
        return;   // JUCE key presses (keyPressed) do the work

    // Modifier keys by side (the generic Shift/Ctrl/Alt codes duplicate them).
    struct Mod { int code, bit; };
    static constexpr Mod sides[] = { { vk::lcontrol, ctrl }, { vk::rcontrol, ctrl }, { vk::lmenu, alt }, { vk::rmenu, alt },
                                     { vk::lshift, shift }, { vk::rshift, shift }, { vk::lwin, win }, { vk::rwin, win } };
    int mods = 0, modKey = 0, modCount = 0;
    for (const auto& m : sides)
        if (isKeyDown (m.code))
        {
            mods |= m.bit;
            modKey = m.code;
            ++modCount;
        }
    int key = 0;
    for (int code = 1; code < 256 && key == 0; ++code)
    {
        if (code == vk::lbutton || code == vk::rbutton || isModifierKey (code))
            continue;   // clicks start / cancel the capture; modifiers handled above
        if (isKeyDown (code))
            key = code;
    }

    if (! armed)
    {
        // Wait until the keys used to start (Enter, Space, a click) are up.
        armed = key == 0 && mods == 0;
        return;
    }
    if (key != 0)
    {
        if (mods == 0 && key == vk::escape)
            stopListening();
        else if (mods == 0 && key == vk::back)
            finish ({});
        else
            finish ({ mods, key });
        return;
    }
    if (mods != 0)
    {
        modsSeen |= mods;
        modifierKeysSeen = std::max (modifierKeysSeen, modCount);
        singleModifier = modCount == 1 ? modKey : singleModifier;
        hint = toString ({ mods, 0 }) + "...";
        repaint();
        return;
    }
    if (modsSeen != 0)
    {
        // Only modifiers were pressed and all are up again.
        if (modifierKeysSeen == 1 && singleModifier != 0)
        {
            finish ({ 0, singleModifier });
            return;
        }
        modsSeen = modifierKeysSeen = singleModifier = 0;
        hint = "Add a key to the modifiers";
        repaint();
    }
}

KeyChord KeyCaptureField::fromKeyPress (const juce::KeyPress& k)
{
    KeyChord c;
    const auto m = k.getModifiers();
    c.mods = (m.isCtrlDown() ? ctrl : 0) | (m.isAltDown() ? alt : 0) | (m.isShiftDown() ? shift : 0);
    const int code = k.getKeyCode();
    if (code >= 'a' && code <= 'z')
        c.key = code - 'a' + 'A';
    else if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9'))
        c.key = code;
    else if (code >= juce::KeyPress::F1Key && code <= juce::KeyPress::F1Key + 23)
        c.key = vk::f1 + (code - juce::KeyPress::F1Key);
    else if (code >= juce::KeyPress::numberPad0 && code <= juce::KeyPress::numberPad9)
        c.key = vk::numpad0 + (code - juce::KeyPress::numberPad0);
    else
    {
        const std::pair<int, int> table[] = {
            { juce::KeyPress::spaceKey, vk::space },       { juce::KeyPress::escapeKey, vk::escape },
            { juce::KeyPress::returnKey, vk::enter },      { juce::KeyPress::tabKey, vk::tab },
            { juce::KeyPress::deleteKey, vk::del },        { juce::KeyPress::backspaceKey, vk::back },
            { juce::KeyPress::insertKey, vk::insert },     { juce::KeyPress::upKey, vk::up },
            { juce::KeyPress::downKey, vk::down },         { juce::KeyPress::leftKey, vk::left },
            { juce::KeyPress::rightKey, vk::right },       { juce::KeyPress::pageUpKey, vk::pageUp },
            { juce::KeyPress::pageDownKey, vk::pageDown }, { juce::KeyPress::homeKey, vk::home },
            { juce::KeyPress::endKey, vk::end },           { juce::KeyPress::numberPadAdd, vk::numAdd },
            { juce::KeyPress::numberPadSubtract, vk::numSubtract }, { juce::KeyPress::numberPadMultiply, vk::numMultiply },
            { juce::KeyPress::numberPadDivide, vk::numDivide },     { juce::KeyPress::numberPadDecimalPoint, vk::numDecimal },
            { juce::KeyPress::playKey, vk::mediaPlayPause },        { juce::KeyPress::stopKey, vk::mediaStop },
            { juce::KeyPress::fastForwardKey, vk::mediaNext },      { juce::KeyPress::rewindKey, vk::mediaPrev },
            { '-', vk::oemMinus }, { '=', vk::oemPlus }, { ',', vk::oemComma }, { '.', vk::oemPeriod },
            { ';', vk::oem1 },     { '/', vk::oem2 },    { '`', vk::oem3 },     { '[', vk::oem4 },
            { '\\', vk::oem5 },    { ']', vk::oem6 },    { '\'', vk::oem7 },
        };
        for (const auto& [from, to] : table)
            if (code == from)
                c.key = to;
    }
    if (c.key == 0)
        c.mods = 0;
    return c;
}

bool KeyCaptureField::keyPressed (const juce::KeyPress& k)
{
    if (! listening)
    {
        if (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey)
        {
            startListening();
            return true;
        }
        return false;
    }
    if (isKeyDown)
        return true;   // the poll records it (it also sees keys JUCE doesn't report)
    const auto c = fromKeyPress (k);
    if (c.key == vk::escape && c.mods == 0)
        stopListening();
    else if (c.key == vk::back && c.mods == 0)
        finish ({});
    else if (c.key != 0)
        finish (c);
    return true;
}

void KeyCaptureField::focusLost (FocusChangeType)
{
    stopListening();
}

void KeyCaptureField::mouseDown (const juce::MouseEvent&)
{
    if (listening)
        stopListening();
    else
        startListening();
}

void KeyCaptureField::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    auto fill = listening ? col (Role::accent).withAlpha (0.14f) : col (Role::raised);
    if (isMouseOver (true) && isEnabled() && ! listening)
        fill = t.hoverOf (fill);
    g.setColour (isEnabled() ? fill : fill.withMultipliedAlpha (0.5f));
    g.fillRoundedRectangle (r, t.m().radiusControl);
    g.setColour (listening ? col (Role::accent) : problem ? col (Role::danger)
                 : hasKeyboardFocus (false) ? col (Role::focus) : col (Role::divider));
    g.drawRoundedRectangle (r, t.m().radiusControl, listening || problem || hasKeyboardFocus (false) ? 1.5f : t.m().divider);

    auto content = r.reduced (10.0f, 0.0f);
    drawIcon (g, Icon::keyboard, content.removeFromLeft (16.0f).withSizeKeepingCentre (16.0f, 16.0f),
              listening ? col (Role::accent) : col (Role::textSecondary));
    content.removeFromLeft (8.0f);
    juce::String text;
    bool secondary = false;
    if (listening)
    {
        text = hint.isNotEmpty() ? hint : juce::String ("Press the keys... (Esc cancels, Backspace clears)");
        secondary = hint.isEmpty();
    }
    else if (chord.isEmpty())
    {
        text = "Click to set keys";
        secondary = true;
    }
    else
        text = toString (chord);
    g.setColour (! isEnabled() ? col (Role::textDisabled) : secondary ? col (Role::textSecondary) : col (Role::text));
    g.setFont (secondary ? t.small() : t.body (true));
    g.drawFittedText (text, content.toNearestInt(), juce::Justification::centredLeft, 1, 0.9f);
}

//==============================================================================
// One binding

class HotkeysPanel::Row final : public juce::Component
{
public:
    Row (HotkeysPanel& p, int i) : owner (p), index (i)
    {
        std::vector<DropdownItem> items;
        for (const auto& a : actions())
            items.push_back ({ a.id, a.label, a.kind == Kind::hold ? "While held" : "On press", true, {} });
        action.setItems (std::move (items));
        action.setSearchable (false);
        action.setTitle ("Hotkey action");
        action.onChange = [this] (const juce::String& id)
        {
            auto& b = binding();
            b.action = id.toStdString();
            b.target.clear();
            if (const auto* info = findAction (b.action))
                b.passThrough = info->defaultPassThrough;
            owner.apply (false);
            update();
            resized();
        };

        target.setTitle ("Voice or sound for this hotkey");
        target.onChange = [this] (const juce::String& id)
        {
            binding().target = id.toStdString();
            owner.apply (false);
        };

        keys.setTooltip ("Click, then press the keys (Esc cancels, Backspace clears)");
        keys.isKeyDown = owner.engine.getHotkeys().isSupported()
                             ? std::function<bool (int)> ([&e = owner.engine] (int code) { return e.getHotkeys().getBackend().isKeyDown (code); })
                             : std::function<bool (int)> {};
        keys.onListeningChanged = [this] (bool on)
        {
            owner.listeningRows = std::max (0, owner.listeningRows + (on ? 1 : -1));
            owner.engine.pauseHotkeys (owner.listeningRows > 0);   // statuses refresh on the panel's timer
        };
        keys.onCapture = [this] (const KeyChord& c)
        {
            binding().chord = c;
            owner.apply (false);
        };

        pass.setTooltip ("On: VoiceChanger only watches the key, so games and other apps still get it (needed for "
                         "push-to-talk on the same key as a game, mouse buttons and single keys like Left Shift). "
                         "Off: the keys are reserved for VoiceChanger and conflicts with other apps are detected.");
        pass.onClick = [this]
        {
            binding().passThrough = pass.getToggleState();
            owner.apply (false);
        };
        remove.onClick = [this]
        {
            auto& list = owner.settings.bindings;
            if (index < (int) list.size())
                list.erase (list.begin() + index);
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<HotkeysPanel> (&owner)]
            {
                if (safe != nullptr)
                    safe->apply (true);   // deletes this row: not from inside its own click
            });
        };
        status.setJustification (juce::Justification::centredLeft);
        for (auto* c : std::initializer_list<juce::Component*> { &action, &target, &keys, &pass, &remove, &status })
            addAndMakeVisible (c);
        update();
    }

    Binding& binding() { return owner.settings.bindings[(size_t) index]; }

    void update()
    {
        const auto& b = binding();
        action.setSelectedId (b.action);
        if (action.getSelectedId().isEmpty())
            action.setPlaceholder (juce::String (b.action) + " (not in this version)");
        const auto* info = findAction (b.action);
        target.setVisible (info != nullptr && info->needsTarget);
        if (target.isVisible())
        {
            target.setPlaceholder (b.action == "pad" ? "Choose a sound..." : "Choose a voice...");
            auto items = owner.targetItems (b.action);
            if (! b.target.empty() && std::none_of (items.begin(), items.end(), [&] (const auto& it) { return it.id == juce::String (b.target); }))
                items.push_back ({ b.target, "(removed)", {}, false, {} });
            if (items != target.getItems())
                target.setItems (std::move (items));
            target.setSelectedId (b.target);
        }
        if (! keys.isListening())
            keys.setChord (b.chord);
        pass.setToggleState (b.passThrough, juce::dontSendNotification);
    }

    void setStatus (const GlobalHotkeys::Status& s)
    {
        status.setText (describe (s, binding()));
        const bool bad = s.state == GlobalHotkeys::State::problem || s.state == GlobalHotkeys::State::taken;
        status.setColourRole ((int) (bad ? Role::danger
                                     : s.warning ? Role::warning
                                     : s.state == GlobalHotkeys::State::active ? Role::success
                                                                               : Role::textSecondary));
        status.setTip (juce::String (s.message));
        keys.setProblem (bad && ! binding().chord.isEmpty());
    }

    static int preferredHeight()
    {
        const auto& m = metrics();
        return m.inputHeight + m.space2 + m.rowHeight + m.space4;
    }

    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds().withTrimmedBottom (m.space4);
        auto line = r.removeFromTop (m.inputHeight);
        remove.setBounds (line.removeFromRight (m.iconButton).withSizeKeepingCentre (m.iconButton, m.iconButton));
        line.removeFromRight (m.space2);
        action.setBounds (line.removeFromLeft (juce::jmin (200, line.getWidth() / 3)));
        line.removeFromLeft (m.space2);
        if (target.isVisible())
        {
            target.setBounds (line.removeFromLeft (juce::jmin (170, line.getWidth() / 2)));
            line.removeFromLeft (m.space2);
        }
        keys.setBounds (line);
        r.removeFromTop (m.space2);
        auto second = r.removeFromTop (m.rowHeight);
        pass.setBounds (second.removeFromLeft (pass.getIdealWidth()));
        second.removeFromLeft (m.space3);
        status.setBounds (second);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (col (Role::divider));
        g.fillRect (getLocalBounds().removeFromBottom (1).toFloat().withTrimmedLeft (2.0f));
    }

    HotkeysPanel& owner;
    const int index;
    Dropdown action, target;
    KeyCaptureField keys;
    ToggleChip pass { "Games still see the key" };
    IconButton remove { Icon::trash, "Remove this hotkey" };
    TextLabel status { {}, TextLabel::Style::small };
};

//==============================================================================
// Panel

HotkeysPanel::HotkeysPanel (AudioEngine& e) : engine (e), settings (e.getHotkeySettings())
{
    enable.setToggleState (settings.enabled, juce::dontSendNotification);
    enable.setTooltip ("Turn every global hotkey on or off (the list is kept)");
    enable.onClick = [this]
    {
        settings.enabled = enable.getToggleState();
        apply (false);
    };
    addButton.setTooltip ("Add a hotkey: choose what it does, then press the keys");
    addButton.onClick = [this]
    {
        if ((int) settings.bindings.size() >= Settings::maxBindings)
            return;
        settings.bindings.push_back ({ "push_to_talk", {}, {}, true });
        apply (true);
        if (! rows.empty())
        {
            viewport.setViewPosition (0, list.getHeight());
            rows.back()->keys.startListening();
        }
    };
    suggestButton.setTooltip ("Mute Ctrl+Shift+F9, Bypass Ctrl+Shift+F10, Stop sounds Ctrl+Shift+F11, Next voice Ctrl+Shift+F8 "
                              "(keys no game or Windows uses by default)");
    suggestButton.onClick = [this]
    {
        for (const auto& b : suggestedBindings())
        {
            const bool used = std::any_of (settings.bindings.begin(), settings.bindings.end(),
                                           [&] (const Binding& o) { return o.action == b.action || o.chord == b.chord; });
            if (! used && (int) settings.bindings.size() < Settings::maxBindings)
                settings.bindings.push_back (b);
        }
        apply (true);
    };
    summary.setJustification (juce::Justification::topLeft);
    micState.setJustification (juce::Justification::centredLeft);
    emptyText.setJustification (juce::Justification::centred);
    emptyText.setText ("No hotkeys yet. Add one, or start with the suggested keys.");
    notes.setJustification (juce::Justification::topLeft);
    notes.setText ("Hotkeys work while VoiceChanger is in the background, e.g. in a game. Keys are reserved for "
                   "VoiceChanger (other apps don't get them, and keys another app already uses are reported) unless "
                   "\"Games still see the key\" is on: then VoiceChanger only reads the key, which suits push-to-talk. "
                   "No keyboard hook is installed. Hotkeys don't reach VoiceChanger while an app running as "
                   "administrator has the focus, unless VoiceChanger runs as administrator too.");
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    for (auto* c : std::initializer_list<juce::Component*> { &enable, &summary, &micState, &addButton, &suggestButton,
                                                              &viewport, &emptyText, &notes })
        addAndMakeVisible (c);
    rebuildRows();
    refreshStatus();
    startTimerHz (5);
}

HotkeysPanel::~HotkeysPanel()
{
    stopTimer();
    rows.clear();   // their capture fields release the pause
    engine.pauseHotkeys (false);
}

void HotkeysPanel::apply (bool rebuild)
{
    engine.setHotkeySettings (settings);
    if (rebuild)
        rebuildRows();
    else
        for (auto& r : rows)
            r->update();
    refreshStatus();
}

std::vector<DropdownItem> HotkeysPanel::targetItems (const std::string& action) const
{
    std::vector<DropdownItem> items;
    if (action == "pad")
    {
        int n = 0;
        for (const auto& p : engine.getSoundboard().getPads())
            items.push_back ({ p.settings.id, p.settings.name.isNotEmpty() ? p.settings.name : "Pad " + juce::String (n + 1), {}, true,
                               "pad " + juce::String (++n) });
    }
    else
    {
        for (const auto* v : engine.getLibrary().all())
            items.push_back ({ v->id, v->name, v->builtin ? "Starter voices" : "My voices", true, {} });
    }
    return items;
}

void HotkeysPanel::rebuildRows()
{
    rows.clear();
    listeningRows = 0;
    engine.pauseHotkeys (false);
    for (int i = 0; i < (int) settings.bindings.size(); ++i)
    {
        rows.push_back (std::make_unique<Row> (*this, i));
        list.addAndMakeVisible (*rows.back());
    }
    emptyText.setVisible (rows.empty());
    suggestButton.setVisible (std::any_of (suggestedBindings().begin(), suggestedBindings().end(), [this] (const Binding& b)
    {
        return std::none_of (settings.bindings.begin(), settings.bindings.end(),
                             [&] (const Binding& o) { return o.action == b.action || o.chord == b.chord; });
    }));
    addButton.setEnabled ((int) settings.bindings.size() < Settings::maxBindings);
    resized();
}

juce::String HotkeysPanel::describe (const GlobalHotkeys::Status& s, const Binding& b)
{
    using State = GlobalHotkeys::State;
    const auto* info = findAction (b.action);
    switch (s.state)
    {
        case State::off:         return "Off (global hotkeys are turned off)";
        case State::noKey:       return "No keys set";
        case State::unsupported: return "Works on Windows only";
        case State::paused:      return "Paused while you set keys";
        case State::problem:
        case State::taken:       return juce::String (s.message);
        case State::active:
        default:
            break;
    }
    if (s.warning)
        return juce::String (s.message);
    if (info != nullptr && info->kind == Kind::hold)
        return b.action == "push_to_talk" ? "Active: your voice is sent only while the keys are held"
                                          : "Active: your voice is muted while the keys are held";
    return b.passThrough ? "Active (other apps still get the keys)" : "Active (keys reserved for VoiceChanger)";
}

void HotkeysPanel::refreshStatus()
{
    const auto statuses = engine.getHotkeyStatus();
    for (int i = 0; i < (int) rows.size() && i < (int) statuses.size(); ++i)
        rows[(size_t) i]->setStatus (statuses[(size_t) i]);

    auto& hk = engine.getHotkeys();
    const int total = (int) settings.bindings.size();
    const int active = hk.getActiveCount();
    int problems = 0;
    for (const auto& s : statuses)
        problems += s.state == GlobalHotkeys::State::problem || s.state == GlobalHotkeys::State::taken ? 1 : 0;
    juce::String text;
    if (! hk.isSupported())
        text = "Global hotkeys work on Windows only. You can set them up here; they become active on Windows.";
    else if (! settings.enabled)
        text = "Global hotkeys are off.";
    else if (total == 0)
        text = "Control VoiceChanger from a game or any other app with keys or mouse buttons.";
    else
        text = juce::String (active) + " of " + juce::String (total) + (total == 1 ? " hotkey" : " hotkeys") + " active"
               + (problems > 0 ? juce::String (", ") + juce::String (problems) + " need attention (see below)." : juce::String ("."));
    summary.setText (text);
    summary.setColourRole ((int) (problems > 0 ? Role::warning : Role::text));

    if (engine.isPushToTalk())
    {
        const bool open = engine.isMicGateOpen();
        micState.setText (hk.isPaused() ? "Push to talk: mic closed while you set keys"
                                        : open ? "Push to talk: sending your voice now"
                                               : "Push to talk: mic closed (hold the key to talk)");
        micState.setColourRole ((int) (open && ! hk.isPaused() ? Role::success : Role::textSecondary));
    }
    else
        micState.setText ({});
}

void HotkeysPanel::timerCallback()
{
    // Voices / pads added or removed elsewhere: refresh the target lists.
    const auto key = engine.getSoundboard().getChangeCounter() * 1000003u + engine.getLibrary().getChangeCounter();
    if (key != targetsKey)
    {
        targetsKey = key;
        for (auto& r : rows)
            r->update();
    }
    refreshStatus();
}

void HotkeysPanel::showListening (int row)
{
    if (row >= 0 && row < (int) rows.size())
        rows[(size_t) row]->keys.startListening();
}

void HotkeysPanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    auto top = r.removeFromTop (m.inputHeight);
    enable.setBounds (top.removeFromLeft (enable.getIdealWidth()));
    top.removeFromLeft (m.space4);
    micState.setBounds (top);
    r.removeFromTop (m.space3);
    summary.setBounds (r.removeFromTop (m.captionHeight * 2));
    r.removeFromTop (m.space2);
    auto buttons = r.removeFromTop (m.inputHeight);
    addButton.setBounds (buttons.removeFromLeft (addButton.getIdealWidth()));
    buttons.removeFromLeft (m.space3);
    if (suggestButton.isVisible())
        suggestButton.setBounds (buttons.removeFromLeft (suggestButton.getIdealWidth()));
    r.removeFromTop (m.space4);

    notes.setBounds (r.removeFromBottom (m.captionHeight * 5));
    r.removeFromBottom (m.space3);
    viewport.setBounds (r);
    emptyText.setBounds (r);
    const int width = r.getWidth() - (rows.size() * (size_t) Row::preferredHeight() > (size_t) r.getHeight() ? 12 : 0);
    list.setSize (width, (int) rows.size() * Row::preferredHeight());
    for (int i = 0; i < (int) rows.size(); ++i)
        rows[(size_t) i]->setBounds (0, i * Row::preferredHeight(), width, Row::preferredHeight());
}

} // namespace vc::ui
