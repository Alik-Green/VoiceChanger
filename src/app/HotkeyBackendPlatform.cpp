// Global hotkeys, operating-system side. Standard C++ and <windows.h> only (no
// JUCE), so this file can be compile-checked for Windows on any machine.

#include "HotkeyBackendPlatform.h"

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <set>
 #ifndef MOD_NOREPEAT
  #define MOD_NOREPEAT 0x4000
 #endif
#endif

namespace vc {

#ifdef _WIN32
namespace {

/**
    RegisterHotKey needs a window: WM_HOTKEY is posted to it and JUCE's
    message loop dispatches it to wndProc on the message thread. A
    message-only window (HWND_MESSAGE) is invisible and gets no broadcasts.
    MOD_NOREPEAT: holding the keys fires once, not at the keyboard repeat rate.
*/
class WinHotkeyBackend final : public IHotkeyBackend
{
public:
    WinHotkeyBackend()
    {
        const auto instance = GetModuleHandleW (nullptr);
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof (wc);
        wc.lpfnWndProc = &WinHotkeyBackend::wndProc;
        wc.hInstance = instance;
        wc.lpszClassName = className;
        RegisterClassExW (&wc);   // fails harmlessly if a previous instance registered it
        hwnd = CreateWindowExW (0, className, L"VoiceChanger hotkeys", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
        if (hwnd != nullptr)
            SetWindowLongPtrW (hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (this));
    }

    ~WinHotkeyBackend() override
    {
        if (hwnd == nullptr)
            return;
        for (const int id : ids)
            UnregisterHotKey (hwnd, id);
        SetWindowLongPtrW (hwnd, GWLP_USERDATA, 0);
        DestroyWindow (hwnd);
    }

    bool isSupported() const override { return hwnd != nullptr; }

    std::string registerHotkey (int id, const hotkeys::KeyChord& c) override
    {
        if (hwnd == nullptr)
            return "the hotkey window couldn't be created";
        UINT mods = MOD_NOREPEAT;
        if (c.mods & hotkeys::ctrl)  mods |= MOD_CONTROL;
        if (c.mods & hotkeys::alt)   mods |= MOD_ALT;
        if (c.mods & hotkeys::shift) mods |= MOD_SHIFT;
        if (c.mods & hotkeys::win)   mods |= MOD_WIN;
        if (RegisterHotKey (hwnd, id, mods, (UINT) c.key))
        {
            ids.insert (id);
            return {};
        }
        const DWORD error = GetLastError();
        if (error == ERROR_HOTKEY_ALREADY_REGISTERED)
            return "taken";
        return "Windows refused it (error " + std::to_string ((unsigned long) error) + ")";
    }

    void unregisterHotkey (int id) override
    {
        if (hwnd != nullptr && ids.erase (id) != 0)
            UnregisterHotKey (hwnd, id);
    }

    bool isKeyDown (int vkCode) const override
    {
        // Physical state, whichever window has focus (most significant bit = down now).
        return (GetAsyncKeyState (vkCode) & 0x8000) != 0;
    }

private:
    static LRESULT CALLBACK wndProc (HWND h, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_HOTKEY)
        {
            if (auto* self = reinterpret_cast<WinHotkeyBackend*> (GetWindowLongPtrW (h, GWLP_USERDATA)))
                if (self->onHotkey)
                    self->onHotkey ((int) wParam);
            return 0;
        }
        return DefWindowProcW (h, message, wParam, lParam);
    }

    static constexpr const wchar_t* className = L"VoiceChangerHotkeyWindow";
    HWND hwnd = nullptr;
    std::set<int> ids;
};

} // namespace

std::unique_ptr<IHotkeyBackend> createPlatformHotkeyBackend()
{
    return std::make_unique<WinHotkeyBackend>();
}

#else

namespace {
class UnsupportedHotkeyBackend final : public IHotkeyBackend
{
public:
    bool isSupported() const override { return false; }
    std::string registerHotkey (int, const hotkeys::KeyChord&) override { return "unsupported"; }
    void unregisterHotkey (int) override {}
    bool isKeyDown (int) const override { return false; }
};
} // namespace

std::unique_ptr<IHotkeyBackend> createPlatformHotkeyBackend()
{
    return std::make_unique<UnsupportedHotkeyBackend>();
}

#endif

} // namespace vc
