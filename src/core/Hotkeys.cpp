#include "Hotkeys.h"

#include <algorithm>
#include <cctype>

namespace vc::hotkeys {

namespace {

struct KeyNameEntry
{
    int code;
    const char* name;
};

/** Named keys (letters, digits and F-keys are generated). */
const std::vector<KeyNameEntry>& namedKeys()
{
    static const std::vector<KeyNameEntry> list {
        { vk::lbutton, "Mouse Left" }, { vk::rbutton, "Mouse Right" }, { vk::mbutton, "Mouse Middle" }, { vk::xbutton1, "Mouse 4" }, { vk::xbutton2, "Mouse 5" },
        { vk::back, "Backspace" }, { vk::tab, "Tab" }, { vk::enter, "Enter" }, { vk::pause, "Pause" },
        { vk::capsLock, "Caps Lock" }, { vk::escape, "Esc" }, { vk::space, "Space" }, { vk::pageUp, "Page Up" },
        { vk::pageDown, "Page Down" }, { vk::end, "End" }, { vk::home, "Home" }, { vk::left, "Left" }, { vk::up, "Up" },
        { vk::right, "Right" }, { vk::down, "Down" }, { vk::printScreen, "Print Screen" }, { vk::insert, "Insert" },
        { vk::del, "Delete" }, { vk::apps, "Menu" },
        { vk::numMultiply, "Num *" }, { vk::numAdd, "Num +" }, { vk::numSubtract, "Num -" }, { vk::numDecimal, "Num ." },
        { vk::numDivide, "Num /" }, { vk::numLock, "Num Lock" }, { vk::scrollLock, "Scroll Lock" },
        { vk::lshift, "Left Shift" }, { vk::rshift, "Right Shift" }, { vk::lcontrol, "Left Ctrl" },
        { vk::rcontrol, "Right Ctrl" }, { vk::lmenu, "Left Alt" }, { vk::rmenu, "Right Alt" },
        { vk::lwin, "Left Win" }, { vk::rwin, "Right Win" },
        { vk::volumeMute, "Volume Mute" }, { vk::volumeDown, "Volume Down" }, { vk::volumeUp, "Volume Up" },
        { vk::mediaNext, "Next Track" }, { vk::mediaPrev, "Previous Track" }, { vk::mediaStop, "Stop Media" },
        { vk::mediaPlayPause, "Play/Pause" },
        { vk::oem1, ";" }, { vk::oemPlus, "=" }, { vk::oemComma, "," }, { vk::oemMinus, "-" }, { vk::oemPeriod, "." },
        { vk::oem2, "/" }, { vk::oem3, "`" }, { vk::oem4, "[" }, { vk::oem5, "\\" }, { vk::oem6, "]" }, { vk::oem7, "'" },
    };
    return list;
}

std::string lower (std::string s)
{
    std::transform (s.begin(), s.end(), s.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
    return s;
}

bool startsWithNoCase (const std::string& s, const std::string& prefix)
{
    return s.size() >= prefix.size() && lower (s.substr (0, prefix.size())) == lower (prefix);
}

std::string modsText (int mods)
{
    std::string s;
    if (mods & ctrl)  s += "Ctrl+";
    if (mods & alt)   s += "Alt+";
    if (mods & shift) s += "Shift+";
    if (mods & win)   s += "Win+";
    return s;
}

std::string quoted (const KeyChord& c)
{
    std::string s (1, '"');   // appended, not "x" + string (GCC 12 -Wrestrict false positive)
    s += toString (c);
    s += '"';
    return s;
}

} // namespace

//==============================================================================
std::string keyName (int code)
{
    if (code >= 'A' && code <= 'Z')
        return std::string (1, (char) code);
    if (code >= '0' && code <= '9')
        return std::string (1, (char) code);
    if (code >= vk::f1 && code <= vk::f24)
        return std::string ("F").append (std::to_string (code - vk::f1 + 1));
    if (code >= vk::numpad0 && code <= vk::numpad9)
        return std::string ("Num ").append (std::to_string (code - vk::numpad0));
    for (const auto& k : namedKeys())
        if (k.code == code)
            return k.name;
    return {};
}

std::string toString (const KeyChord& c)
{
    if (c.isEmpty())
        return {};
    const auto name = keyName (c.key);
    return modsText (c.mods) + (name.empty() ? std::string ("Key ").append (std::to_string (c.key)) : name);
}

std::optional<KeyChord> parse (const std::string& textIn)
{
    std::string text = textIn;
    while (! text.empty() && text.front() == ' ')
        text.erase (text.begin());
    while (! text.empty() && text.back() == ' ')
        text.pop_back();
    if (text.empty())
        return KeyChord {};

    // Modifier words, each followed by '+' (spaces around it allowed, as are
    // the hand-written spellings "Control" and "Windows").
    KeyChord c;
    for (bool again = true; again;)
    {
        again = false;
        for (const auto& [word, bit] : { std::pair<const char*, int> { "Control", ctrl }, { "Ctrl", ctrl }, { "Alt", alt },
                                         { "Shift", shift }, { "Windows", win }, { "Win", win } })
        {
            if (! startsWithNoCase (text, word))
                continue;
            size_t i = std::string (word).size();
            while (i < text.size() && text[i] == ' ')
                ++i;
            if (i >= text.size() || text[i] != '+')
                continue;
            ++i;
            while (i < text.size() && text[i] == ' ')
                ++i;
            if (i >= text.size())
                continue;   // "Ctrl+" alone: no key
            c.mods |= bit;
            text = text.substr (i);
            again = true;
            break;
        }
    }
    const auto key = lower (text);
    for (int code = 1; code < 256; ++code)
        if (const auto n = keyName (code); ! n.empty() && lower (n) == key)
        {
            c.key = code;
            return c;
        }
    if (startsWithNoCase (text, "Key "))   // unnamed codes round-trip
    {
        try
        {
            const int code = std::stoi (text.substr (4));
            if (code > 0 && code < 256)
            {
                c.key = code;
                return c;
            }
        }
        catch (...) {}
    }
    return std::nullopt;
}

bool isMouseButton (int code) noexcept
{
    return code == vk::lbutton || code == vk::rbutton || code == vk::mbutton || code == vk::xbutton1 || code == vk::xbutton2;
}

bool isModifierKey (int code) noexcept
{
    return code == vk::shift || code == vk::control || code == vk::menu || code == vk::lwin || code == vk::rwin
           || (code >= vk::lshift && code <= vk::rmenu);
}

bool isTypingKey (int code) noexcept
{
    return (code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || (code >= vk::numpad0 && code <= vk::numDivide)
           || (code >= vk::oem1 && code <= vk::oem3) || (code >= vk::oem4 && code <= vk::oem7) || code == vk::space
           || code == vk::enter || code == vk::tab || code == vk::back || code == vk::del || code == vk::insert
           || code == vk::escape || (code >= vk::pageUp && code <= vk::down);
}

//==============================================================================
const std::vector<ActionInfo>& actions()
{
    static const std::vector<ActionInfo> list {
        { "push_to_talk", "Push to talk", Kind::hold, false, true,
          "Your voice is sent only while the key is held (sounds always play)." },
        { "push_to_mute", "Push to mute", Kind::hold, false, true, "Mutes your voice while the key is held." },
        { "mute", "Mute mic on / off", Kind::press, false, false, "Same as the Mute mic button." },
        { "bypass", "Bypass effects on / off", Kind::press, false, false, "Your plain voice, zero app latency." },
        { "monitor", "Monitor on / off", Kind::press, false, false, "Hear yourself on the monitor device." },
        { "stop_sounds", "Stop all sounds", Kind::press, false, false, "Stops every soundboard sound." },
        { "next_voice", "Next voice", Kind::press, false, false, "The next voice in My Library." },
        { "prev_voice", "Previous voice", Kind::press, false, false, "The previous voice in My Library." },
        { "voice", "Switch to voice", Kind::press, true, false, "Loads one voice from My Library." },
        { "pad", "Play sound", Kind::press, true, false, "Plays one soundboard pad (like clicking it)." },
    };
    return list;
}

const ActionInfo* findAction (const std::string& id)
{
    for (const auto& a : actions())
        if (id == a.id)
            return &a;
    return nullptr;
}

std::vector<Binding> suggestedBindings()
{
    return {
        { "mute", {}, { ctrl | shift, vk::f9 }, false },
        { "bypass", {}, { ctrl | shift, vk::f10 }, false },
        { "stop_sounds", {}, { ctrl | shift, vk::f11 }, false },
        { "next_voice", {}, { ctrl | shift, vk::f8 }, false },
    };
}

const std::vector<InAppShortcut>& inAppShortcuts()
{
    static const std::vector<InAppShortcut> list {
        { { ctrl, '1' }, "", "Mixer view" }, { { ctrl, '2' }, "", "Voice view" }, { { ctrl, '3' }, "", "Soundboard view" },
        { { ctrl, '4' }, "", "Graph view" }, { { ctrl, 'B' }, "bypass", "Bypass" }, { { ctrl, 'M' }, "mute", "Mute mic" },
        { { ctrl, 'H' }, "monitor", "Monitor" }, { { ctrl, 'S' }, "", "Save voice" }, { { ctrl, vk::oemComma }, "", "Settings" },
        { { 0, vk::f1 }, "", "Shortcut list" }, { { 0, vk::escape }, "stop_sounds", "Stop all sounds" },
    };
    return list;
}

//==============================================================================
std::vector<Issue> check (const std::vector<Binding>& bindings, const std::function<bool (const Binding&)>& targetExists)
{
    std::vector<Issue> issues;
    const auto add = [&] (int i, Severity s, std::string m) { issues.push_back ({ i, s, std::move (m) }); };

    for (int i = 0; i < (int) bindings.size(); ++i)
    {
        const auto& b = bindings[(size_t) i];
        const auto* info = findAction (b.action);
        if (info == nullptr)
        {
            add (i, Severity::error, "This action isn't available in this version.");
            continue;
        }
        if (i >= Settings::maxBindings)
        {
            add (i, Severity::error, "Too many hotkeys (the limit is " + std::to_string (Settings::maxBindings) + ").");
            continue;
        }
        if (info->needsTarget && b.target.empty())
            add (i, Severity::error, std::string ("Choose which ") + (b.action == "pad" ? "sound" : "voice") + " it should use.");
        else if (info->needsTarget && targetExists && ! targetExists (b))
            add (i, Severity::error, b.action == "pad" ? "This sound was removed from the soundboard."
                                                       : "This voice was removed from My Library.");
        if (b.chord.isEmpty())
            continue;   // "No key set" is a state, not an issue

        const auto& c = b.chord;
        const auto name = quoted (c);
        const bool strongMod = (c.mods & (ctrl | alt | win)) != 0;

        if (c.key == vk::lbutton || c.key == vk::rbutton)
            add (i, Severity::error, "The left and right mouse buttons can't be hotkeys.");
        else if (b.passThrough)
        {
            if (isTypingKey (c.key) && c.mods == 0)
                add (i, Severity::warning, name + " also triggers while you type (e.g. in a game's chat).");
        }
        else
        {
            if (isMouseButton (c.key))
                add (i, Severity::error, "Mouse buttons only work with \"Games still see the key\" on.");
            else if (isModifierKey (c.key))
                add (i, Severity::error, "A single modifier key only works with \"Games still see the key\" on.");
            else if (isTypingKey (c.key) && ! strongMod)
                add (i, Severity::error, name + " would stop that key from typing in every app. Add Ctrl or Alt, "
                                         "or turn on \"Games still see the key\".");
            else if (c.key == vk::f12 && c.mods == 0)
                add (i, Severity::error, "F12 alone is reserved by Windows (for debuggers).");
        }

        // Combinations Windows keeps for itself, whatever the mode.
        const KeyChord reserved[] = { { alt, vk::tab },          { alt | shift, vk::tab }, { alt, vk::escape },
                                      { alt, vk::f4 },            { ctrl, vk::escape },     { ctrl | alt, vk::del },
                                      { ctrl | shift, vk::escape }, { win, 'L' },          { alt, vk::space } };
        if (std::find (std::begin (reserved), std::end (reserved), c) != std::end (reserved))
            add (i, Severity::error, name + " is reserved by Windows.");
        else if ((c.mods & win) != 0 && ! b.passThrough)
            add (i, Severity::warning, "Windows uses many Win-key shortcuts; " + name + " may not reach VoiceChanger.");
        else if ((c.mods & ctrl) && (c.mods & alt) && ! (c.mods & shift) && isTypingKey (c.key) && ! b.passThrough)
            add (i, Severity::warning, "On some keyboard layouts Ctrl+Alt is AltGr: " + name
                                         + " may type a character there (and then stops typing it).");
        if (! b.passThrough && (c.key == vk::printScreen || (c.key >= vk::volumeMute && c.key <= vk::mediaPlayPause)))
            add (i, Severity::warning, name + " stops doing its usual job while VoiceChanger runs.");

        // Duplicates and overlaps between bindings.
        for (int j = 0; j < (int) bindings.size(); ++j)
        {
            if (j == i || bindings[(size_t) j].chord.isEmpty())
                continue;
            const auto& o = bindings[(size_t) j];
            const auto* oi = findAction (o.action);
            const std::string other = oi != nullptr ? oi->label : o.action;
            if (o.chord == c)
                add (i, Severity::error, name + " is also used for \"" + other + "\".");
            else if (b.passThrough && o.chord.key == c.key && (o.chord.mods & c.mods) == c.mods)
                add (i, Severity::warning, "Pressing " + quoted (o.chord) + " (\"" + other + "\") also triggers this.");
        }

        // The app's own shortcuts: an exclusive hotkey takes them over everywhere.
        if (! b.passThrough)
            for (const auto& s : inAppShortcuts())
                if (s.chord == c && s.action != b.action)
                    add (i, Severity::warning, "Replaces the in-app shortcut " + name + " (" + s.label + ").");
    }
    return issues;
}

bool hasError (const std::vector<Issue>& issues, int binding)
{
    return std::any_of (issues.begin(), issues.end(),
                        [binding] (const Issue& i) { return i.binding == binding && i.severity == Severity::error; });
}

//==============================================================================
bool chordDown (const KeyChord& c, const std::function<bool (int)>& isDown)
{
    if (c.isEmpty() || ! isDown (c.key))
        return false;
    if ((c.mods & ctrl) && ! isDown (vk::control))
        return false;
    if ((c.mods & alt) && ! isDown (vk::menu))
        return false;
    if ((c.mods & shift) && ! isDown (vk::shift))
        return false;
    if ((c.mods & win) && ! (isDown (vk::lwin) || isDown (vk::rwin)))
        return false;
    return true;
}

KeyLatch::Result KeyLatch::update (const KeyChord& chord, const std::function<bool (int)>& isDown)
{
    Result r;
    if (! active)
    {
        if (chordDown (chord, isDown))
            active = r.pressed = true;
    }
    else if (chord.isEmpty() || ! isDown (chord.key))
    {
        active = false;
    }
    r.active = active;
    return r;
}

bool TalkGate::update (bool hasTalkKey, bool talkHeld, bool muteHeld, double nowMs) noexcept
{
    if (wasTalking && ! talkHeld)
        releasedAt = nowMs;
    wasTalking = talkHeld;
    const bool talking = ! hasTalkKey || talkHeld || nowMs - releasedAt < releaseTailMs;
    open = talking && ! muteHeld;
    return open;
}

} // namespace vc::hotkeys
