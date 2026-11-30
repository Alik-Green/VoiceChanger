#pragma once

#include <juce_core/juce_core.h>

#include "HotkeyBackend.h"
#include "Hotkeys.h"

#include <memory>
#include <mutex>
#include <vector>

namespace vc {

/**
    Runs the user's global hotkeys (Settings > Hotkeys).

    - Exclusive press bindings are registered with the backend
      (RegisterHotKey); presses arrive on the message thread -> onAction.
    - Pass-through bindings and every hold binding (push-to-talk / -mute) are
      polled every 5 ms on a background thread (GetAsyncKeyState). Hold
      bindings drive the mic gate directly from that thread (onGate, an
      atomic store in the engine), so a busy UI can't delay push-to-talk.
      Pass-through presses are queued and delivered by tick() (message thread).
      Exclusive hold bindings are registered too, only to keep the key from
      other apps.
    - setPaused (true) releases everything while the Settings key-capture
      field listens (otherwise pressing an existing combination would trigger
      it instead of being captured).

    Safety: with a push-to-talk key configured, the gate is closed unless the
    key is held; when hotkeys are paused, off or failing, the gate falls back
    to closed only while a push-to-talk binding is active, else open.
*/
class GlobalHotkeys final : private juce::Thread
{
public:
    enum class State { off, noKey, active, problem, taken, unsupported, paused };
    struct Status
    {
        State state = State::off;
        std::string message;     // why (problem / taken / warnings while active)
        bool warning = false;    // active, but with a warning worth showing
    };

    explicit GlobalHotkeys (std::unique_ptr<IHotkeyBackend> backend);
    ~GlobalHotkeys() override;

    // Set both callbacks before the first apply() (the poll thread starts there).
    /** Message thread: a press action fired. */
    std::function<void (const hotkeys::Binding&)> onAction;
    /** Poll thread or message thread: the microphone gate changed. */
    std::function<void (bool open)> onGate;

    /** Message thread. Registers / polls what `settings` asks for and updates
        the statuses. Cheap to call again (unchanged registrations are kept). */
    void apply (const hotkeys::Settings& settings, std::function<bool (const hotkeys::Binding&)> targetExists = {});
    const hotkeys::Settings& getSettings() const noexcept { return settings; }

    void setPaused (bool shouldPause);
    bool isPaused() const noexcept { return paused; }

    /** Message thread, regularly (engine tick): delivers pass-through presses. */
    void tick();

    /** Parallel to getSettings().bindings. */
    std::vector<Status> getStatus() const;
    int getActiveCount() const;
    bool isSupported() const;
    /** An active push-to-talk binding exists (the mic is sent only while held). */
    bool hasTalkKey() const;
    bool isTalkKeyHeld() const;
    bool isGateOpen() const;

    /** One poll pass now (tests; the thread does this every 5 ms). */
    void pollNow();

    IHotkeyBackend& getBackend() noexcept { return *backend; }

    static constexpr int pollIntervalMs = 5;

private:
    void run() override;
    void pollLocked (double nowMs);
    void updateGateLocked (double nowMs);
    void rebuild();
    void unregisterAll();

    struct Polled
    {
        hotkeys::Binding binding;
        hotkeys::KeyLatch latch;
        bool hold = false;
    };
    struct Registered
    {
        int id;
        hotkeys::KeyChord chord;
        hotkeys::Binding binding;
    };

    std::unique_ptr<IHotkeyBackend> backend;
    hotkeys::Settings settings;
    std::function<bool (const hotkeys::Binding&)> targetExists;
    std::vector<Status> statuses;
    std::vector<Registered> registered;   // message thread
    int nextId = 1;
    bool paused = false;

    mutable std::mutex lock;               // guards the poll state below
    std::vector<Polled> polled;
    std::vector<hotkeys::Binding> pendingPresses;
    hotkeys::TalkGate gate;
    bool talkKey = false, talkHeld = false, gateOpen = true, gateKnown = false;
};

} // namespace vc
