#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

/**
    Global hotkeys: the platform-free part (Stage 2 Phase 7).

    Keys are stored as Windows virtual-key codes (VK_*), the unit both
    RegisterHotKey and GetAsyncKeyState use. The text form ("Ctrl+Alt+M",
    "Mouse 4", "Num +") is what settings.json stores and the UI shows.

    Two ways a binding can listen (see DECISIONS D15):
    - exclusive (default for toggles): RegisterHotKey. The key combination is
      reserved for VoiceChanger while it runs (other apps and games don't see
      it) and Windows tells us when another app already owns it.
    - pass-through (default for hold actions): the key state is polled with
      GetAsyncKeyState. Games still see the key (push-to-talk on the same key
      as the game's own voice chat works), mouse buttons and single modifier
      keys work, and nothing is hooked. Conflicts with other apps can't be
      detected this way (they all see the key, by design).

    No low-level keyboard hooks are used: they add a system-wide input path
    that anti-cheat and antivirus tools flag, and a slow hook delays every
    keystroke on the PC.

    Header and implementation use only the standard library (the Windows
    backend and the tests include it without JUCE).
*/
namespace vc::hotkeys {

enum Modifier : int { ctrl = 1, alt = 2, shift = 4, win = 8 };

/** Windows virtual-key codes used by the rules and the UI (no <windows.h> here). */
namespace vk {
constexpr int lbutton = 0x01, rbutton = 0x02, mbutton = 0x04, xbutton1 = 0x05, xbutton2 = 0x06;
constexpr int back = 0x08, tab = 0x09, enter = 0x0D, shift = 0x10, control = 0x11, menu = 0x12, pause = 0x13,
              capsLock = 0x14, escape = 0x1B, space = 0x20, pageUp = 0x21, pageDown = 0x22, end = 0x23, home = 0x24,
              left = 0x25, up = 0x26, right = 0x27, down = 0x28, printScreen = 0x2C, insert = 0x2D, del = 0x2E;
constexpr int lwin = 0x5B, rwin = 0x5C, apps = 0x5D;
constexpr int numpad0 = 0x60, numpad9 = 0x69, numMultiply = 0x6A, numAdd = 0x6B, numSubtract = 0x6D, numDecimal = 0x6E,
              numDivide = 0x6F;
constexpr int f1 = 0x70, f4 = 0x73, f8 = 0x77, f9 = 0x78, f10 = 0x79, f11 = 0x7A, f12 = 0x7B, f13 = 0x7C, f24 = 0x87;
constexpr int numLock = 0x90, scrollLock = 0x91;
constexpr int lshift = 0xA0, rshift = 0xA1, lcontrol = 0xA2, rcontrol = 0xA3, lmenu = 0xA4, rmenu = 0xA5;
constexpr int volumeMute = 0xAD, volumeDown = 0xAE, volumeUp = 0xAF, mediaNext = 0xB0, mediaPrev = 0xB1, mediaStop = 0xB2,
              mediaPlayPause = 0xB3;
constexpr int oem1 = 0xBA, oemPlus = 0xBB, oemComma = 0xBC, oemMinus = 0xBD, oemPeriod = 0xBE, oem2 = 0xBF, oem3 = 0xC0,
              oem4 = 0xDB, oem5 = 0xDC, oem6 = 0xDD, oem7 = 0xDE;
} // namespace vk

/** A key plus the modifiers that must be held with it. key 0 = not set. */
struct KeyChord
{
    int mods = 0;   // Modifier bits
    int key = 0;    // Windows virtual-key code

    bool isEmpty() const noexcept { return key == 0; }
    bool operator== (const KeyChord&) const = default;
};

/** "Ctrl+Alt+M", "Mouse 4", "" for an empty chord. */
std::string toString (const KeyChord& chord);
/** Case-insensitive inverse of toString ("ctrl+shift+f9"). nullopt if unknown. */
std::optional<KeyChord> parse (const std::string& text);
/** Display name of one key ("Page Up", "Num 5", "Mouse 5"); "" if unknown. */
std::string keyName (int vkCode);

bool isMouseButton (int vkCode) noexcept;
/** A key that is itself a modifier (Ctrl, Left Alt, Win...). */
bool isModifierKey (int vkCode) noexcept;
/** Letters, digits, punctuation, Space, Enter, editing and arrow keys, the
    number pad: keys a plain (no Ctrl/Alt/Win) exclusive hotkey would take
    away from typing in every app. */
bool isTypingKey (int vkCode) noexcept;

//==============================================================================
enum class Kind { press, hold };

struct ActionInfo
{
    const char* id;
    const char* label;          // "Push to talk"
    Kind kind;
    bool needsTarget;           // a voice id or a pad id
    bool defaultPassThrough;
    const char* description;
};

/** Every action, in the order the UI offers them. */
const std::vector<ActionInfo>& actions();
const ActionInfo* findAction (const std::string& id);

struct Binding
{
    std::string action;          // ActionInfo::id
    std::string target;          // voice id (action "voice") or pad id (action "pad")
    KeyChord chord;
    bool passThrough = false;    // poll the key (games still see it) instead of RegisterHotKey

    bool operator== (const Binding&) const = default;
};

struct Settings
{
    bool enabled = true;
    std::vector<Binding> bindings;

    static constexpr int maxBindings = 48;
    bool operator== (const Settings&) const = default;
};

/** A safe starting set: Ctrl+Shift+F-keys don't type characters on any layout
    and aren't used by Windows (F12 avoided, see the rules). */
std::vector<Binding> suggestedBindings();

//==============================================================================
enum class Severity { warning, error };

struct Issue
{
    int binding = -1;            // index into the checked list
    Severity severity = Severity::warning;
    std::string message;
};

/** The app's own in-window shortcuts (Shortcuts.h). An exclusive global hotkey
    on the same keys takes them over everywhere; `action` is the hotkey action
    that does the same thing ("" if none), in which case that's harmless. */
struct InAppShortcut
{
    KeyChord chord;
    std::string action, label;
};
const std::vector<InAppShortcut>& inAppShortcuts();

/** Conflicts and mistakes, per binding. Errors mean the binding is not
    activated; warnings are shown but it works. `targetExists` (optional)
    reports voices / pads that were deleted. */
std::vector<Issue> check (const std::vector<Binding>& bindings,
                          const std::function<bool (const Binding&)>& targetExists = {});
bool hasError (const std::vector<Issue>& issues, int binding);

//==============================================================================
/** True if `chord.key` and every modifier it lists are down. Extra modifiers
    are ignored (push-to-talk keeps working while you sprint with Shift). */
bool chordDown (const KeyChord& chord, const std::function<bool (int vkCode)>& isDown);

/**
    Hold detection for one binding, fed by the poll thread. Activates when the
    whole chord is down; stays active while the main key is held (letting go
    of Ctrl first doesn't cut push-to-talk mid-word); releases when the key is
    up. `pressed` is true on the poll that activated it (press actions fire
    on it).
*/
class KeyLatch
{
public:
    struct Result
    {
        bool active = false, pressed = false;
    };
    Result update (const KeyChord& chord, const std::function<bool (int)>& isDown);
    void reset() noexcept { active = false; }
    bool isActive() const noexcept { return active; }

private:
    bool active = false;
};

/**
    Microphone gate from the hold actions. With a push-to-talk key configured
    the mic is sent only while it is held (plus a short release tail so the
    end of a word isn't cut); a push-to-mute key closes it while held. Without
    either, the gate stays open. Pure: the caller passes the time.
*/
class TalkGate
{
public:
    static constexpr double releaseTailMs = 150.0;

    /** Returns whether the mic should be sent now. */
    bool update (bool hasTalkKey, bool talkHeld, bool muteHeld, double nowMs) noexcept;
    bool isOpen() const noexcept { return open; }

private:
    bool open = true;
    bool wasTalking = false;
    double releasedAt = -1.0e12;
};

} // namespace vc::hotkeys
