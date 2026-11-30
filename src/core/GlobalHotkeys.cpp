#include "GlobalHotkeys.h"

#include <algorithm>

namespace vc {

using namespace hotkeys;

GlobalHotkeys::GlobalHotkeys (std::unique_ptr<IHotkeyBackend> b)
    : juce::Thread ("Hotkey poll"), backend (std::move (b))
{
    jassert (backend != nullptr);
    backend->onHotkey = [this] (int id)
    {
        for (const auto& r : registered)
            if (r.id == id)
            {
                const auto binding = r.binding;   // a copy: the action may re-apply the hotkeys
                const auto* info = findAction (binding.action);
                if (info != nullptr && info->kind == Kind::press && onAction)
                    onAction (binding);
                return;
            }
    };
    // The poll thread starts on the first apply(), after the owner has set
    // onGate / onAction (they are read by that thread without a lock).
}

GlobalHotkeys::~GlobalHotkeys()
{
    signalThreadShouldExit();
    notify();
    stopThread (2000);
    unregisterAll();
    backend->onHotkey = nullptr;
}

void GlobalHotkeys::unregisterAll()
{
    for (const auto& r : registered)
        backend->unregisterHotkey (r.id);
    registered.clear();
}

void GlobalHotkeys::apply (const Settings& s, std::function<bool (const Binding&)> exists)
{
    settings = s;
    targetExists = std::move (exists);
    rebuild();
}

void GlobalHotkeys::setPaused (bool shouldPause)
{
    if (paused == shouldPause)
        return;
    paused = shouldPause;
    rebuild();
}

void GlobalHotkeys::rebuild()
{
    const auto issues = check (settings.bindings, targetExists);
    const bool supported = backend->isSupported();
    const int n = (int) settings.bindings.size();
    statuses.assign ((size_t) n, {});

    // 1. What each binding should do.
    std::vector<bool> wantsRegistration ((size_t) n, false), wantsPoll ((size_t) n, false);
    bool talkConfigured = false;   // a usable push-to-talk binding, even while paused
    for (int i = 0; i < n; ++i)
    {
        const auto& b = settings.bindings[(size_t) i];
        auto& st = statuses[(size_t) i];
        const auto* info = findAction (b.action);
        std::string warnings;
        for (const auto& issue : issues)
            if (issue.binding == i)
            {
                if (issue.severity == Severity::error && st.message.empty())
                    st.message = issue.message;
                else if (issue.severity == Severity::warning)
                    warnings += (warnings.empty() ? "" : " ") + issue.message;
            }

        if (! settings.enabled)                    st.state = State::off;
        else if (! supported)                      { st.state = State::unsupported; st.message = "Global hotkeys work on Windows only."; }
        else if (hasError (issues, i))             st.state = State::problem;
        else if (b.chord.isEmpty())                st.state = State::noKey;
        else if (paused)
        {
            st.state = State::paused;
            talkConfigured = talkConfigured || b.action == "push_to_talk";
        }
        else
        {
            st.state = State::active;
            st.message = warnings;
            st.warning = ! warnings.empty();
            const bool hold = info != nullptr && info->kind == Kind::hold;
            wantsRegistration[(size_t) i] = ! b.passThrough;
            wantsPoll[(size_t) i] = b.passThrough || hold;
            talkConfigured = talkConfigured || b.action == "push_to_talk";
        }
    }

    // 2. Registrations: keep unchanged ones, drop the rest, add new ones.
    for (auto it = registered.begin(); it != registered.end();)
    {
        bool keep = false;
        for (int i = 0; i < n && ! keep; ++i)
            keep = wantsRegistration[(size_t) i] && settings.bindings[(size_t) i].chord == it->chord;
        if (keep)
        {
            ++it;
            continue;
        }
        backend->unregisterHotkey (it->id);
        it = registered.erase (it);
    }
    for (int i = 0; i < n; ++i)
    {
        if (! wantsRegistration[(size_t) i])
            continue;
        const auto& b = settings.bindings[(size_t) i];
        auto existing = std::find_if (registered.begin(), registered.end(), [&] (const Registered& r) { return r.chord == b.chord; });
        if (existing != registered.end())
        {
            existing->binding = b;   // same keys, maybe a new action / target
            continue;
        }
        const int id = nextId;
        nextId = nextId >= 0xBFFF ? 1 : nextId + 1;   // RegisterHotKey's application id range
        const auto error = backend->registerHotkey (id, b.chord);
        if (error.empty())
        {
            registered.push_back ({ id, b.chord, b });
            continue;
        }
        auto& st = statuses[(size_t) i];
        const auto* info = findAction (b.action);
        const auto keys = "\"" + toString (b.chord) + "\"";
        if (info != nullptr && info->kind == Kind::hold)
        {
            // Polling still sees the key: it works, it just isn't exclusive.
            st.warning = true;
            st.message = keys + " is also used by another app, so that app (or a game) will see it too.";
        }
        else
        {
            st.state = State::taken;
            st.message = error == "taken" ? keys + " is already used by another app or by Windows. Choose other keys, "
                                                   "or turn on \"Games still see the key\"."
                                          : keys + ": " + error;
        }
    }

    // 3. Poll list (keep the latch of unchanged bindings so a held key survives).
    {
        std::lock_guard<std::mutex> l (lock);
        std::vector<Polled> next;
        for (int i = 0; i < n; ++i)
        {
            if (! wantsPoll[(size_t) i])
                continue;
            const auto& b = settings.bindings[(size_t) i];
            const auto* info = findAction (b.action);
            Polled p { b, {}, info != nullptr && info->kind == Kind::hold };
            for (const auto& old : polled)
                if (old.binding.chord == b.chord && old.binding.action == b.action)
                    p.latch = old.latch;
            next.push_back (std::move (p));
        }
        polled = std::move (next);
        talkKey = talkConfigured;   // paused: the mic stays closed (never opens by accident)
        if (polled.empty())
            talkHeld = false;
        updateGateLocked (juce::Time::getMillisecondCounterHiRes());
    }
    if (! isThreadRunning())
        startThread (juce::Thread::Priority::high);
    notify();
}

void GlobalHotkeys::tick()
{
    std::vector<Binding> presses;
    {
        std::lock_guard<std::mutex> l (lock);
        presses.swap (pendingPresses);
    }
    if (onAction)
        for (const auto& b : presses)
            onAction (b);
}

std::vector<GlobalHotkeys::Status> GlobalHotkeys::getStatus() const { return statuses; }

int GlobalHotkeys::getActiveCount() const
{
    return (int) std::count_if (statuses.begin(), statuses.end(), [] (const Status& s) { return s.state == State::active; });
}

bool GlobalHotkeys::isSupported() const { return backend->isSupported(); }

bool GlobalHotkeys::hasTalkKey() const
{
    std::lock_guard<std::mutex> l (lock);
    return talkKey;
}

bool GlobalHotkeys::isTalkKeyHeld() const
{
    std::lock_guard<std::mutex> l (lock);
    return talkHeld;
}

bool GlobalHotkeys::isGateOpen() const
{
    std::lock_guard<std::mutex> l (lock);
    return gateOpen;
}

void GlobalHotkeys::pollNow()
{
    std::lock_guard<std::mutex> l (lock);
    pollLocked (juce::Time::getMillisecondCounterHiRes());
}

void GlobalHotkeys::run()
{
    while (! threadShouldExit())
    {
        bool any = false;
        {
            std::lock_guard<std::mutex> l (lock);
            any = ! polled.empty();
            if (any)
                pollLocked (juce::Time::getMillisecondCounterHiRes());
            else if (gate.isOpen() != gateOpen || talkKey)
                updateGateLocked (juce::Time::getMillisecondCounterHiRes());   // release tail
        }
        wait (any ? pollIntervalMs : 250);
    }
}

void GlobalHotkeys::pollLocked (double nowMs)
{
    const auto isDown = [this] (int code) { return backend->isKeyDown (code); };
    bool talk = false, mute = false;
    for (auto& p : polled)
    {
        const auto r = p.latch.update (p.binding.chord, isDown);
        if (p.hold)
        {
            talk = talk || (r.active && p.binding.action == "push_to_talk");
            mute = mute || (r.active && p.binding.action == "push_to_mute");
        }
        else if (r.pressed && pendingPresses.size() < 64)
        {
            pendingPresses.push_back (p.binding);
        }
    }
    talkHeld = talk;
    const bool open = gate.update (talkKey, talk, mute, nowMs);
    if (! gateKnown || open != gateOpen)
    {
        gateKnown = true;
        gateOpen = open;
        if (onGate)
            onGate (open);
    }
}

void GlobalHotkeys::updateGateLocked (double nowMs)
{
    bool mute = false;
    for (const auto& p : polled)
        mute = mute || (p.hold && p.binding.action == "push_to_mute" && p.latch.isActive());
    const bool open = gate.update (talkKey, talkHeld, mute, nowMs);
    if (! gateKnown || open != gateOpen)
    {
        gateKnown = true;
        gateOpen = open;
        if (onGate)
            onGate (open);
    }
}

} // namespace vc
