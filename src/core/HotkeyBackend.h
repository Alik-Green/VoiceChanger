#pragma once

#include "Hotkeys.h"

#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>

namespace vc {

/**
    The operating-system side of global hotkeys. Windows: RegisterHotKey on a
    message-only window + GetAsyncKeyState (src/app/HotkeyBackendPlatform.cpp).
    Other platforms report isSupported() == false. Tests, the engine
    self-test and screenshots use FakeHotkeyBackend.
*/
class IHotkeyBackend
{
public:
    virtual ~IHotkeyBackend() = default;

    virtual bool isSupported() const = 0;
    /** Message thread. Reserves the combination system-wide; "" on success,
        otherwise "taken" (another app or Windows owns it) or a reason. */
    virtual std::string registerHotkey (int id, const hotkeys::KeyChord& chord) = 0;
    virtual void unregisterHotkey (int id) = 0;
    /** Any thread: is this key physically down right now (focus-independent). */
    virtual bool isKeyDown (int vkCode) const = 0;

    /** Set by GlobalHotkeys; called on the message thread when a registered
        combination is pressed. */
    std::function<void (int id)> onHotkey;
};

/** Scriptable backend: keys are "pressed" by the caller; combinations listed
    in `taken` fail to register as if another app owned them. Thread-safe. */
class FakeHotkeyBackend final : public IHotkeyBackend
{
public:
    explicit FakeHotkeyBackend (bool supportedPlatform = true) : supported (supportedPlatform) {}

    bool isSupported() const override { return supported; }

    std::string registerHotkey (int id, const hotkeys::KeyChord& chord) override
    {
        std::lock_guard<std::mutex> l (lock);
        if (! supported)
            return "unsupported";
        if (taken.count (hotkeys::toString (chord)) != 0)
            return "taken";
        registered[id] = chord;
        return {};
    }

    void unregisterHotkey (int id) override
    {
        std::lock_guard<std::mutex> l (lock);
        registered.erase (id);
    }

    bool isKeyDown (int vkCode) const override
    {
        std::lock_guard<std::mutex> l (lock);
        return down.count (vkCode) != 0;
    }

    void setKeyDown (int vkCode, bool isDown)
    {
        std::lock_guard<std::mutex> l (lock);
        if (isDown)
            down.insert (vkCode);
        else
            down.erase (vkCode);
    }

    /** Holds / releases the modifiers and key of a chord. */
    void setChordDown (const hotkeys::KeyChord& c, bool isDown)
    {
        if (c.mods & hotkeys::ctrl)  setKeyDown (hotkeys::vk::control, isDown);
        if (c.mods & hotkeys::alt)   setKeyDown (hotkeys::vk::menu, isDown);
        if (c.mods & hotkeys::shift) setKeyDown (hotkeys::vk::shift, isDown);
        if (c.mods & hotkeys::win)   setKeyDown (hotkeys::vk::lwin, isDown);
        setKeyDown (c.key, isDown);
    }

    /** Message thread: what Windows does on WM_HOTKEY. Returns false if the
        combination isn't registered (another app would get it). */
    bool pressRegistered (const hotkeys::KeyChord& c)
    {
        int id = -1;
        {
            std::lock_guard<std::mutex> l (lock);
            for (const auto& [i, chord] : registered)
                if (chord == c)
                    id = i;
        }
        if (id < 0 || ! onHotkey)
            return false;
        onHotkey (id);
        return true;
    }

    bool isRegistered (const hotkeys::KeyChord& c) const
    {
        std::lock_guard<std::mutex> l (lock);
        for (const auto& [i, chord] : registered)
            if (chord == c)
                return true;
        return false;
    }

    int registeredCount() const
    {
        std::lock_guard<std::mutex> l (lock);
        return (int) registered.size();
    }

    std::set<std::string> taken;   // set before apply()

private:
    bool supported;
    mutable std::mutex lock;
    std::map<int, hotkeys::KeyChord> registered;
    std::set<int> down;
};

} // namespace vc
