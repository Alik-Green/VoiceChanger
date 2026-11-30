// Global hotkeys (Stage 2 Phase 7): key text, the conflict rules, hold
// detection, the manager against a fake backend, and the mic gate.

#include "TestHarness.h"
#include "AllocationGuard.h"

#include "core/GlobalHotkeys.h"
#include "core/HotkeyBackend.h"
#include "core/Hotkeys.h"
#include "core/MicGate.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

using namespace vc;
using namespace vc::hotkeys;

namespace {

bool hasIssue (const std::vector<Issue>& issues, int binding, Severity s, const std::string& fragment = {})
{
    for (const auto& i : issues)
        if (i.binding == binding && i.severity == s && i.message.find (fragment) != std::string::npos)
            return true;
    return false;
}

struct Rig
{
    FakeHotkeyBackend* fake = nullptr;
    std::unique_ptr<GlobalHotkeys> hk;
    std::vector<std::string> actionsFired;
    std::atomic<int> gateEvents { 0 };
    std::atomic<bool> gate { true };

    explicit Rig (bool supported = true, std::vector<std::string> taken = {})
    {
        auto b = std::make_unique<FakeHotkeyBackend> (supported);
        for (auto& t : taken)
            b->taken.insert (t);
        fake = b.get();
        hk = std::make_unique<GlobalHotkeys> (std::move (b));
        hk->onAction = [this] (const Binding& bd) { actionsFired.push_back (bd.action + (bd.target.empty() ? "" : ":" + bd.target)); };
        hk->onGate = [this] (bool open) { gate = open; ++gateEvents; };
    }
};

Binding bind (const char* action, const char* keys, bool passThrough = false, const char* target = "")
{
    return { action, target, parse (keys).value_or (KeyChord {}), passThrough };
}

} // namespace

TEST (hotkeys_text_round_trips_and_parses_loosely)
{
    CHECK (toString ({ ctrl | shift, vk::f9 }) == std::string ("Ctrl+Shift+F9"));
    CHECK (toString ({ ctrl | alt | shift | win, 'M' }) == std::string ("Ctrl+Alt+Shift+Win+M"));
    CHECK (toString ({ 0, vk::xbutton1 }) == std::string ("Mouse 4"));
    CHECK (toString ({ 0, vk::numAdd }) == std::string ("Num +"));
    CHECK (toString ({}).empty());

    // Every code that has a name (and the "Key N" fallback) survives text -> chord -> text.
    for (int code = 1; code < 256; ++code)
        for (int mods : { 0, (int) ctrl, ctrl | alt | shift })
        {
            const KeyChord c { mods, code };
            const auto text = toString (c);
            const auto back = parse (text);
            CHECK (back.has_value());
            if (back)
                CHECK (*back == c);
        }

    CHECK (parse ("ctrl+shift+f9") == std::optional<KeyChord> (KeyChord { ctrl | shift, vk::f9 }));
    CHECK (parse (" Alt + Page Up ") == std::optional<KeyChord> (KeyChord { alt, vk::pageUp }));
    CHECK (parse ("Control+M") == std::optional<KeyChord> (KeyChord { ctrl, 'M' }));
    CHECK (parse ("") == std::optional<KeyChord> (KeyChord {}));
    CHECK (! parse ("Ctrl+").has_value());
    CHECK (! parse ("Ctrl+Banana").has_value());
    CHECK (! parse ("F9+F10").has_value());
    CHECK (! parse ("Key 999").has_value());

    CHECK (isTypingKey ('A') && isTypingKey (vk::space) && isTypingKey (vk::numpad0) && ! isTypingKey (vk::f9));
    CHECK (isMouseButton (vk::xbutton2) && ! isMouseButton ('A'));
    CHECK (isModifierKey (vk::lshift) && isModifierKey (vk::control) && ! isModifierKey (vk::capsLock));
    CHECK_EQ ((int) actions().size(), 10);
    CHECK (findAction ("push_to_talk") != nullptr && findAction ("push_to_talk")->defaultPassThrough);
    CHECK (findAction ("nope") == nullptr);
}

TEST (hotkeys_rules_find_conflicts_and_mistakes)
{
    // The suggested set is clean (no errors, no warnings).
    CHECK (check (suggestedBindings()).empty());

    const std::vector<Binding> list {
        bind ("mute", "M"),                       // 0: typing key, exclusive -> error
        bind ("push_to_talk", "V", true),         // 1: typing key, pass-through -> warning only
        bind ("bypass", "Alt+F4"),                // 2: reserved by Windows
        bind ("monitor", "Mouse 4"),              // 3: mouse needs pass-through
        bind ("push_to_mute", "Mouse 5", true),   // 4: fine
        bind ("stop_sounds", "Ctrl+Shift+F11"),   // 5: duplicate with 6
        bind ("next_voice", "Ctrl+Shift+F11"),    // 6
        bind ("voice", "Ctrl+Shift+F1"),          // 7: no target
        bind ("pad", "Ctrl+Shift+F2", false, "pad-gone"),   // 8: target removed
        bind ("prev_voice", "Ctrl+B"),            // 9: takes over the in-app Bypass shortcut (warning)
        bind ("bypass", "Ctrl+M"),                // 10: in-app Mute -> warning
        bind ("mute", "F12"),                     // 11: reserved F12
        bind ("push_to_talk", "Left Shift", false),   // 12: single modifier exclusive -> error
        bind ("push_to_talk", "Mouse Left", true),    // 13: left mouse never
        bind ("mute", "Ctrl+Alt+K"),              // 14: AltGr warning
        bind ("future_action", "Ctrl+Shift+F3"),  // 15: unknown action
    };
    const auto issues = check (list, [] (const Binding& b) { return b.target != "pad-gone"; });

    CHECK (hasIssue (issues, 0, Severity::error, "typing"));
    CHECK (! hasError (issues, 1) && hasIssue (issues, 1, Severity::warning, "type"));
    CHECK (hasIssue (issues, 2, Severity::error, "reserved by Windows"));
    CHECK (hasIssue (issues, 3, Severity::error, "Mouse buttons"));
    CHECK (! hasError (issues, 4));
    CHECK (hasIssue (issues, 5, Severity::error, "Next voice") && hasIssue (issues, 6, Severity::error, "Stop all sounds"));
    CHECK (hasIssue (issues, 7, Severity::error, "Choose which voice"));
    CHECK (hasIssue (issues, 8, Severity::error, "removed from the soundboard"));
    CHECK (! hasError (issues, 9) && hasIssue (issues, 9, Severity::warning, "in-app shortcut"));
    CHECK (! hasError (issues, 10) && hasIssue (issues, 10, Severity::warning, "Mute mic"));
    CHECK (hasIssue (issues, 11, Severity::error, "F12"));
    CHECK (hasIssue (issues, 12, Severity::error, "modifier"));
    CHECK (hasIssue (issues, 13, Severity::error, "left and right mouse"));
    CHECK (! hasError (issues, 14) && hasIssue (issues, 14, Severity::warning, "AltGr"));
    CHECK (hasIssue (issues, 15, Severity::error, "isn't available"));

    // The same in-app shortcut for the same action is harmless.
    CHECK (check ({ bind ("mute", "Ctrl+M") }).empty());

    // Pass-through overlap: holding Ctrl+V also holds V.
    const auto overlap = check ({ bind ("push_to_talk", "V", true), bind ("mute", "Ctrl+V") });
    CHECK (hasIssue (overlap, 0, Severity::warning, "also triggers this"));

    // Too many bindings.
    std::vector<Binding> many ((size_t) Settings::maxBindings + 1, Binding { "mute", "", {}, false });
    CHECK (hasError (check (many), Settings::maxBindings) && ! hasError (check (many), 0));
}

TEST (hotkeys_latch_and_talk_gate)
{
    std::vector<int> down;
    const auto isDown = [&] (int k) { return std::find (down.begin(), down.end(), k) != down.end(); };
    const KeyChord chord { ctrl, 'T' };
    KeyLatch latch;

    CHECK (! latch.update (chord, isDown).active);
    down = { 'T' };                                  // key without Ctrl: nothing
    CHECK (! latch.update (chord, isDown).active);
    down = { vk::control, 'T' };
    auto r = latch.update (chord, isDown);
    CHECK (r.active && r.pressed);
    r = latch.update (chord, isDown);
    CHECK (r.active && ! r.pressed);                 // pressed fires once
    down = { 'T', vk::shift };                       // Ctrl let go first, extra Shift: still held
    CHECK (latch.update (chord, isDown).active);
    down = { vk::control };
    CHECK (! latch.update (chord, isDown).active);
    down = { vk::control, vk::shift, 'T' };          // extra modifiers don't block activation
    CHECK (latch.update (chord, isDown).pressed);

    TalkGate g;
    CHECK (g.update (false, false, false, 0.0));            // no talk key: open
    CHECK (! g.update (false, false, true, 1.0));            // push-to-mute held: closed
    CHECK (! g.update (true, false, false, 2.0));            // talk key configured, not held
    CHECK (g.update (true, true, false, 3.0));
    CHECK (g.update (true, true, true, 4.0) == false);       // mute wins
    CHECK (g.update (true, true, false, 10.0));
    CHECK (g.update (true, false, false, 11.0));             // released: tail keeps it open
    CHECK (g.update (true, false, false, 11.0 + TalkGate::releaseTailMs - 1.0));
    CHECK (! g.update (true, false, false, 11.0 + TalkGate::releaseTailMs + 1.0));
    CHECK (! g.isOpen());
}

TEST (global_hotkeys_register_report_taken_and_pause)
{
    Rig rig (true, { "Ctrl+Shift+F10" });
    Settings s;
    s.bindings = {
        bind ("mute", "Ctrl+Shift+F9"),
        bind ("bypass", "Ctrl+Shift+F10"),          // another app owns it
        bind ("stop_sounds", "M"),                  // rule error: not registered
        bind ("next_voice", ""),                    // no key
        bind ("push_to_talk", "Mouse 4", true),     // polled, not registered
        bind ("push_to_mute", "Ctrl+Shift+F7"),     // exclusive hold: registered AND polled
    };
    rig.hk->apply (s);
    auto st = rig.hk->getStatus();
    CHECK_EQ ((int) st.size(), 6);
    CHECK (st[0].state == GlobalHotkeys::State::active);
    CHECK (st[1].state == GlobalHotkeys::State::taken && st[1].message.find ("already used") != std::string::npos);
    CHECK (st[2].state == GlobalHotkeys::State::problem);
    CHECK (st[3].state == GlobalHotkeys::State::noKey);
    CHECK (st[4].state == GlobalHotkeys::State::active);
    CHECK (st[5].state == GlobalHotkeys::State::active);
    CHECK_EQ (rig.hk->getActiveCount(), 3);
    CHECK_EQ (rig.fake->registeredCount(), 2);
    CHECK (rig.fake->isRegistered ({ ctrl | shift, vk::f9 }) && rig.fake->isRegistered ({ ctrl | shift, 0x76 }));
    CHECK (rig.hk->hasTalkKey());

    // An exclusive press arrives from the backend (WM_HOTKEY) -> onAction.
    CHECK (rig.fake->pressRegistered ({ ctrl | shift, vk::f9 }));
    CHECK (rig.actionsFired == std::vector<std::string> { "mute" });
    CHECK (rig.fake->pressRegistered ({ ctrl | shift, 0x76 }));   // a hold binding's registration fires nothing
    CHECK_EQ ((int) rig.actionsFired.size(), 1);

    // Re-applying unchanged settings keeps the registrations (no flicker, same ids).
    rig.hk->apply (s);
    CHECK_EQ (rig.fake->registeredCount(), 2);

    // Paused (key capture): nothing registered, polled list empty, mic stays closed.
    rig.hk->setPaused (true);
    CHECK_EQ (rig.fake->registeredCount(), 0);
    CHECK (rig.hk->getStatus()[0].state == GlobalHotkeys::State::paused);
    CHECK (rig.hk->hasTalkKey() && ! rig.hk->isGateOpen());
    CHECK (! rig.fake->pressRegistered ({ ctrl | shift, vk::f9 }));
    rig.hk->setPaused (false);
    CHECK_EQ (rig.fake->registeredCount(), 2);

    // Off: everything released, the gate opens again.
    s.enabled = false;
    rig.hk->apply (s);
    CHECK_EQ (rig.fake->registeredCount(), 0);
    CHECK (rig.hk->getStatus()[0].state == GlobalHotkeys::State::off);
    CHECK (! rig.hk->hasTalkKey() && rig.hk->isGateOpen());

    // Removed pad: the binding is a problem (not registered), the rest still work.
    Settings p;
    p.bindings = { bind ("pad", "Ctrl+Shift+F1", false, "p1"), bind ("pad", "Ctrl+Shift+F2", false, "p2") };
    rig.hk->apply (p, [] (const Binding& b) { return b.target == "p1"; });
    CHECK (rig.hk->getStatus()[0].state == GlobalHotkeys::State::active);
    CHECK (rig.hk->getStatus()[1].state == GlobalHotkeys::State::problem);
    CHECK (rig.fake->pressRegistered ({ ctrl | shift, 0x70 }));
    CHECK (rig.actionsFired.back() == "pad:p1");

    // Unsupported platform: clear status, nothing registered.
    Rig none (false);
    s.enabled = true;
    none.hk->apply (s);
    CHECK (none.hk->getStatus()[0].state == GlobalHotkeys::State::unsupported);
    CHECK_EQ (none.fake->registeredCount(), 0);
}

TEST (global_hotkeys_push_to_talk_and_pass_through)
{
    Rig rig;
    Settings s;
    s.bindings = { bind ("push_to_talk", "Ctrl+T", true), bind ("push_to_mute", "Mouse 5", true),
                   bind ("stop_sounds", "F11", true) };
    rig.hk->apply (s);
    CHECK (rig.hk->hasTalkKey());
    CHECK (! rig.hk->isGateOpen() && ! rig.gate);    // push-to-talk configured: closed until held

    rig.fake->setChordDown ({ ctrl, 'T' }, true);
    rig.hk->pollNow();
    CHECK (rig.hk->isTalkKeyHeld() && rig.hk->isGateOpen() && rig.gate);
    rig.fake->setKeyDown (vk::xbutton2, true);       // push-to-mute wins while held
    rig.hk->pollNow();
    CHECK (! rig.hk->isGateOpen());
    rig.fake->setKeyDown (vk::xbutton2, false);
    rig.hk->pollNow();
    CHECK (rig.hk->isGateOpen());

    // Re-apply while held (user edits another binding): the latch survives, the mic stays open.
    s.bindings[2].chord = { ctrl | shift, vk::f11 };
    rig.hk->apply (s);
    CHECK (rig.hk->isTalkKeyHeld() && rig.hk->isGateOpen());

    rig.fake->setChordDown ({ ctrl, 'T' }, false);
    rig.hk->pollNow();
    CHECK (! rig.hk->isTalkKeyHeld());
    CHECK (rig.hk->isGateOpen());                     // release tail
    juce::Thread::sleep ((int) TalkGate::releaseTailMs + 60);   // the poll thread closes it after the tail
    CHECK (! rig.hk->isGateOpen() && ! rig.gate);

    // Pass-through press: queued on the poll thread, delivered once by tick().
    rig.fake->setChordDown ({ ctrl | shift, vk::f11 }, true);
    rig.hk->pollNow();
    rig.hk->pollNow();
    CHECK (rig.actionsFired.empty());
    rig.hk->tick();
    CHECK (rig.actionsFired == std::vector<std::string> { "stop_sounds" });
    rig.hk->tick();
    CHECK_EQ ((int) rig.actionsFired.size(), 1);
    rig.fake->setChordDown ({ ctrl | shift, vk::f11 }, false);

    // Removing push-to-talk opens the mic again.
    s.bindings.erase (s.bindings.begin());
    rig.hk->apply (s);
    CHECK (! rig.hk->hasTalkKey() && rig.hk->isGateOpen() && rig.gate);
}

TEST (mic_gate_ramps_without_clicks_and_is_transparent_when_open)
{
    MicGate gate;
    constexpr double sr = 48000.0;
    constexpr int block = 64;
    gate.prepare (sr, 512, 2);
    CHECK (gate.isTransparent());
    CHECK_EQ (gate.getCapacity(), 512);

    std::vector<float> l (block, 0.5f), r (block, -0.25f);
    const float* in[2] { l.data(), r.data() };
    int channels = 0;

    gate.setOpen (false);
    CHECK (! gate.isTransparent());
    float previous = 0.5f;
    double maxStep = 0.0;
    int blocksToSilence = 0;
    vctest::resetAudioThreadAllocationStats();
    {
        vctest::ScopedAudioThread audio;
        for (int b = 0; b < 40 && gate.getGain() > 0.0f; ++b, ++blocksToSilence)
        {
            const auto* out = gate.process (in, 2, 0, block, channels);
            for (int i = 0; i < block; ++i)
            {
                maxStep = std::max (maxStep, (double) std::abs (out[0][i] - previous));
                previous = out[0][i];
                CHECK_NEAR (out[1][i], out[0][i] * -0.5f, 1.0e-6);   // same gain on every channel
            }
        }
        CHECK_EQ (channels, 2);
        const auto* silent = gate.process (in, 2, 0, block, channels);
        CHECK_EQ (silent[0][block - 1], 0.0f);

        gate.setOpen (true);
        for (int b = 0; b < 40 && ! gate.isTransparent(); ++b)
            gate.process (in, 2, 0, block, channels);
        CHECK (gate.isTransparent());
    }
    CHECK_EQ (vctest::getAudioThreadAllocationStats().allocations, (std::size_t) 0);

    // 10 ms down at 48 kHz = 480 samples = 7.5 blocks of 64.
    CHECK (blocksToSilence >= 7 && blocksToSilence <= 8);
    CHECK (maxStep <= 0.5 / 480.0 + 1.0e-6);

    // Offsets read the right samples; missing channels give silence.
    for (int i = 0; i < block; ++i)
        l[(size_t) i] = (float) i;
    gate.setOpen (false);
    gate.prepare (sr, 512, 2);   // starts at the target (closed): gain 0
    const float* partial[2] { l.data(), nullptr };
    gate.setOpen (true);
    const auto* out = gate.process (partial, 2, 32, 16, channels);
    CHECK (out[0][15] > 0.0f && out[0][15] <= 47.0f);
    CHECK_EQ (out[1][15], 0.0f);
}
