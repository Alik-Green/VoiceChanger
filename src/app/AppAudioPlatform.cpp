// Apps -> channels (D32): audio sessions, process loopback capture, per-app
// mute and per-app output device. See AppAudio.h.

#include "AppAudio.h"

#include "core/AppBoost.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <mutex>
#include <thread>

namespace vc::apps {

juce::String displayName (const juce::String& exe)
{
    auto name = exe.endsWithIgnoreCase (".exe") ? exe.dropLastCharacters (4) : exe;
    return name.isNotEmpty() ? name : exe;
}

std::vector<AudioApp> listPlatform();
juce::String setAppTurnedDownPlatform (const juce::String& exe, bool down);

namespace {
std::mutex previewLock;
std::optional<std::vector<AudioApp>> previewApps;
}

void setPreviewApps (std::optional<std::vector<AudioApp>> apps)
{
    const std::lock_guard<std::mutex> l (previewLock);
    previewApps = std::move (apps);
}

std::vector<AudioApp> list()
{
    {
        const std::lock_guard<std::mutex> l (previewLock);
        if (previewApps)
            return *previewApps;
    }
    return listPlatform();
}

juce::String setAppTurnedDown (const juce::String& exe, bool down)
{
    {
        const std::lock_guard<std::mutex> l (previewLock);
        if (previewApps || isTestApp (exe))
            return {};   // previews / the test app: nothing to turn down in Windows
    }
    return setAppTurnedDownPlatform (exe, down);
}

/** The built-in test app: a 440 Hz tone at -12 dBFS in 10 ms packets. */
struct ProcessCapture::Tone final : private juce::Thread
{
    Tone (double r, Sink s) : juce::Thread ("VC test tone"), rate (r > 0.0 ? r : 48000.0), sink (std::move (s)) { startThread(); }
    ~Tone() override { stopThread (2000); }
    std::atomic<std::uint32_t> packets { 0 };

private:
    void run() override
    {
        const int n = juce::jmax (16, (int) (rate / 100.0));
        std::vector<float> l ((size_t) n), r ((size_t) n);
        const float* ch[2] { l.data(), r.data() };
        double phase = 0.0;
        const double step = juce::MathConstants<double>::twoPi * 440.0 / rate;
        auto next = juce::Time::getMillisecondCounterHiRes();
        while (! threadShouldExit())
        {
            for (int i = 0; i < n; ++i, phase += step)
                l[(size_t) i] = r[(size_t) i] = 0.25f * (float) std::sin (phase);
            sink (ch, 2, n);
            packets.fetch_add (1, std::memory_order_relaxed);
            next += 1000.0 * n / rate;
            const auto wait = next - juce::Time::getMillisecondCounterHiRes();
            if (wait > 0.0)
                juce::Thread::sleep ((int) wait);
        }
    }
    double rate;
    Sink sink;
};

juce::String ProcessCapture::startTone (double sampleRate, Sink sink)
{
    tone = std::make_unique<Tone> (sampleRate, std::move (sink));
    return {};
}
void ProcessCapture::stopTone() { tone = nullptr; }
bool ProcessCapture::toneRunning() const noexcept { return tone != nullptr; }
std::uint32_t ProcessCapture::tonePackets() const noexcept { return tone != nullptr ? tone->packets.load (std::memory_order_relaxed) : 0u; }

} // namespace vc::apps

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#if ! defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
 #undef _WIN32_WINNT
 #define _WIN32_WINNT 0x0A00   // process loopback / AudioPolicyConfig need the Windows 10 declarations
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <propsys.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <tlhelp32.h>
#include <roapi.h>
#include <winstring.h>
#include <winver.h>

#include <map>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mmdevapi.lib")
#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "version.lib")

namespace vc::apps {

namespace {

// Documented property keys (functiondiscoverykeys_devpkey.h), defined locally
// so no INITGUID is needed (the SDK only declares them).
constexpr PROPERTYKEY keyFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

template <typename T>
struct Com
{
    T* p = nullptr;
    Com() = default;
    Com (const Com&) = delete;
    Com& operator= (const Com&) = delete;
    ~Com() { reset(); }
    void reset() { if (p != nullptr) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

/** COM for the calling thread (the message thread is usually initialised by
    JUCE already; S_FALSE / RPC_E_CHANGED_MODE are fine). */
struct ComScope
{
    HRESULT hr;
    ComScope() : hr (CoInitializeEx (nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() { if (SUCCEEDED (hr)) CoUninitialize(); }
};

juce::String hrText (const char* what, HRESULT h)
{
    return juce::String (what) + " failed (0x" + juce::String::toHexString ((juce::uint32) h).paddedLeft ('0', 8) + ")";
}

juce::String pathOfProcess (DWORD pid)
{
    juce::String path;
    if (HANDLE h = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
    {
        wchar_t buffer[MAX_PATH * 2] {};
        DWORD size = (DWORD) (sizeof (buffer) / sizeof (buffer[0]));
        if (QueryFullProcessImageNameW (h, 0, buffer, &size))
            path = juce::String (buffer);
        CloseHandle (h);
    }
    return path;
}

juce::String exeOfProcess (DWORD pid)
{
    const auto path = pathOfProcess (pid);
    return path.isEmpty() ? juce::String() : juce::File (path).getFileName();
}

/** The program's own name from its version resource (FileDescription, else
    ProductName): "Helium" for a browser whose file is chrome.exe. "" if it has
    none. Cached per path. */
juce::String programName (const juce::String& path)
{
    static std::mutex lock;
    static std::map<juce::String, juce::String> cache;
    {
        const std::lock_guard<std::mutex> l (lock);
        if (auto it = cache.find (path); it != cache.end())
            return it->second;
    }
    juce::String name;
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW (path.toWideCharPointer(), &ignored);
    if (size > 0)
    {
        std::vector<BYTE> data (size);
        if (GetFileVersionInfoW (path.toWideCharPointer(), 0, size, data.data()))
        {
            struct Translation { WORD language, codePage; };
            Translation* tr = nullptr;
            UINT trBytes = 0;
            std::vector<juce::String> prefixes;
            if (VerQueryValueW (data.data(), L"\\VarFileInfo\\Translation", (void**) &tr, &trBytes) && tr != nullptr)
                for (UINT i = 0; i < trBytes / sizeof (Translation); ++i)
                    prefixes.push_back ("\\StringFileInfo\\" + juce::String::toHexString ((int) tr[i].language).paddedLeft ('0', 4)
                                        + juce::String::toHexString ((int) tr[i].codePage).paddedLeft ('0', 4) + "\\");
            prefixes.push_back ("\\StringFileInfo\\040904b0\\");
            prefixes.push_back ("\\StringFileInfo\\040904e4\\");
            for (const auto* key : { "FileDescription", "ProductName" })
            {
                for (const auto& prefix : prefixes)
                {
                    wchar_t* value = nullptr;
                    UINT chars = 0;
                    const auto query = prefix + key;
                    if (VerQueryValueW (data.data(), query.toWideCharPointer(), (void**) &value, &chars) && value != nullptr && chars > 1)
                    {
                        name = juce::String (value).trim();
                        break;
                    }
                }
                if (name.isNotEmpty())
                    break;
            }
        }
    }
    if (name.length() > 40)
        name = {};   // a sentence, not a name
    const std::lock_guard<std::mutex> l (lock);
    cache[path] = name;
    return name;
}

struct ProcessEntry { DWORD pid, parent; juce::String exe; };

std::vector<ProcessEntry> processes()
{
    std::vector<ProcessEntry> out;
    HANDLE snap = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return out;
    PROCESSENTRY32W e {};
    e.dwSize = sizeof (e);
    for (BOOL ok = Process32FirstW (snap, &e); ok; ok = Process32NextW (snap, &e))
        out.push_back ({ e.th32ProcessID, e.th32ParentProcessID, juce::String (e.szExeFile) });
    CloseHandle (snap);
    return out;
}

template <typename Fn> HRESULT forEachSession (Fn&& fn);

/** The root process of `exe` (its parent is another program), so capturing
    "the process tree" includes the helper processes browsers and chat apps
    play audio from. The tree of a process that is PLAYING sound right now is
    preferred: two programs can share a file name (chrome.exe is Chrome and
    other Chromium browsers), and a browser can have background instances.
    0 if it isn't running. */
DWORD rootProcessOf (const juce::String& exe)
{
    ComScope com;   // the session list below is COM
    const auto list = processes();
    std::map<DWORD, const ProcessEntry*> byPid;
    for (const auto& p : list)
        byPid[p.pid] = &p;
    auto rootOf = [&] (DWORD pid)
    {
        for (int guard = 0; guard < 64; ++guard)
        {
            const auto self = byPid.find (pid);
            if (self == byPid.end())
                break;
            const auto parent = byPid.find (self->second->parent);
            if (parent == byPid.end() || parent->first == pid || ! parent->second->exe.equalsIgnoreCase (exe))
                break;
            pid = parent->first;
        }
        return pid;
    };

    // 1. Processes of `exe` with an audio session, active ones first.
    DWORD active = 0, inactive = 0;
    forEachSession ([&] (IAudioSessionControl2& session, DWORD pid)
    {
        const auto it = byPid.find (pid);
        if (it == byPid.end() || ! it->second->exe.equalsIgnoreCase (exe))
            return;
        AudioSessionState state = AudioSessionStateInactive;
        session.GetState (&state);
        if (state == AudioSessionStateActive && active == 0)
            active = pid;
        else if (inactive == 0)
            inactive = pid;
    });
    if (active != 0)
        return rootOf (active);
    if (inactive != 0)
        return rootOf (inactive);

    // 2. Any process of `exe` whose parent is another program.
    DWORD any = 0;
    for (const auto& p : list)
    {
        if (! p.exe.equalsIgnoreCase (exe))
            continue;
        any = any != 0 ? any : p.pid;
        const auto parent = byPid.find (p.parent);
        if (parent == byPid.end() || ! parent->second->exe.equalsIgnoreCase (exe))
            return p.pid;
    }
    return any;
}

/** Calls fn (session control 2, its process id) for every audio session on every active playback device. */
template <typename Fn>
HRESULT forEachSession (Fn&& fn)
{
    Com<IMMDeviceEnumerator> en;
    HRESULT h = CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator), (void**) en.put());
    if (FAILED (h))
        return h;
    Com<IMMDeviceCollection> devices;
    if (FAILED (h = en->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, devices.put())))
        return h;
    UINT count = 0;
    devices->GetCount (&count);
    for (UINT i = 0; i < count; ++i)
    {
        Com<IMMDevice> dev;
        if (FAILED (devices->Item (i, dev.put())))
            continue;
        Com<IAudioSessionManager2> manager;
        if (FAILED (dev->Activate (__uuidof (IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**) manager.put())))
            continue;
        Com<IAudioSessionEnumerator> sessions;
        if (FAILED (manager->GetSessionEnumerator (sessions.put())))
            continue;
        int n = 0;
        sessions->GetCount (&n);
        for (int s = 0; s < n; ++s)
        {
            Com<IAudioSessionControl> control;
            if (FAILED (sessions->GetSession (s, control.put())))
                continue;
            Com<IAudioSessionControl2> control2;
            if (FAILED (control->QueryInterface (__uuidof (IAudioSessionControl2), (void**) control2.put())))
                continue;
            if (control2->IsSystemSoundsSession() == S_OK)
                continue;
            DWORD pid = 0;
            control2->GetProcessId (&pid);   // AUDCLNT_S_NO_SINGLE_PROCESS still sets a pid
            if (pid == 0)
                continue;
            fn (*control2.p, pid);
        }
    }
    return S_OK;
}

//------------------------------------------------------------------------------
// Process loopback (Windows 10 2004+). Declared here so older SDK headers work.
struct LoopbackParams
{
    DWORD targetProcessId;
    int mode;   // PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE = 0
};
struct ActivationParams
{
    int activationType;   // AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK = 1
    LoopbackParams loopback;
};
constexpr const wchar_t* kProcessLoopbackDevice = L"VAD\\Process_Loopback";   // VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK

class ActivationHandler final : public IActivateAudioInterfaceCompletionHandler, public IAgileObject
{
public:
    ActivationHandler() : done (CreateEventW (nullptr, TRUE, FALSE, nullptr)) {}
    ~ActivationHandler() { CloseHandle (done); }

    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG) InterlockedIncrement (&refs); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto r = InterlockedDecrement (&refs);
        if (r == 0)
            delete this;
        return (ULONG) r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface (REFIID iid, void** out) override
    {
        if (iid == __uuidof (IUnknown) || iid == __uuidof (IActivateAudioInterfaceCompletionHandler))
            *out = static_cast<IActivateAudioInterfaceCompletionHandler*> (this);
        else if (iid == __uuidof (IAgileObject))
            *out = static_cast<IAgileObject*> (this);
        else
        {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ActivateCompleted (IActivateAudioInterfaceAsyncOperation* op) override
    {
        HRESULT activated = E_FAIL;
        IUnknown* unknown = nullptr;
        result = op->GetActivateResult (&activated, &unknown);
        if (SUCCEEDED (result))
            result = activated;
        if (SUCCEEDED (result) && unknown != nullptr)
            result = unknown->QueryInterface (__uuidof (IAudioClient), (void**) &client);
        if (unknown != nullptr)
            unknown->Release();
        SetEvent (done);
        return S_OK;
    }

    HANDLE done;
    HRESULT result = E_FAIL;
    IAudioClient* client = nullptr;   // owned by the caller once done

private:
    LONG refs = 1;
};

} // namespace

bool isCaptureSupported()
{
    // RtlGetVersion isn't affected by the compatibility manifest.
    using Fn = LONG (WINAPI*) (OSVERSIONINFOW*);
    static const bool supported = []
    {
        OSVERSIONINFOW v {};
        v.dwOSVersionInfoSize = sizeof (v);
        if (auto* ntdll = GetModuleHandleW (L"ntdll.dll"))
            if (auto fn = reinterpret_cast<Fn> (reinterpret_cast<void*> (GetProcAddress (ntdll, "RtlGetVersion"))))
                if (fn (&v) == 0)
                    return v.dwMajorVersion > 10 || (v.dwMajorVersion == 10 && v.dwBuildNumber >= 19041);
        return false;
    }();
    return supported;
}

std::vector<AudioApp> listPlatform()
{
    ComScope com;
    std::vector<AudioApp> out;
    const auto self = GetCurrentProcessId();
    std::map<DWORD, juce::String> pathCache;
    forEachSession ([&] (IAudioSessionControl2& session, DWORD pid)
    {
        if (pid == self)
            return;
        auto it = pathCache.find (pid);
        if (it == pathCache.end())
            it = pathCache.emplace (pid, pathOfProcess (pid)).first;
        const auto& path = it->second;
        const auto exe = path.isEmpty() ? juce::String() : juce::File (path).getFileName();
        if (exe.isEmpty())
            return;
        AudioSessionState state = AudioSessionStateInactive;
        session.GetState (&state);
        for (auto& a : out)
            if (a.exe.equalsIgnoreCase (exe))
            {
                a.playing = a.playing || state == AudioSessionStateActive;
                return;
            }
        const auto own = programName (path);
        out.push_back ({ exe, own.isNotEmpty() ? own : displayName (exe), (std::uint32_t) pid, state == AudioSessionStateActive });
    });
    std::sort (out.begin(), out.end(), [] (const AudioApp& a, const AudioApp& b)
               { return a.playing != b.playing ? a.playing : a.name.compareIgnoreCase (b.name) < 0; });
    return out;
}

juce::String setAppTurnedDownPlatform (const juce::String& exe, bool down)
{
    // Process loopback records after the app's Windows volume, so the app is
    // turned down (not muted) and its recording boosted back (D39).
    static std::mutex lock;
    static std::map<juce::String, float> before;   // exe (lower case) -> its volume before we turned it down
    const auto key = exe.toLowerCase();
    ComScope com;
    std::map<DWORD, juce::String> exeCache;
    const std::lock_guard<std::mutex> l (lock);
    const HRESULT h = forEachSession ([&] (IAudioSessionControl2& session, DWORD pid)
    {
        auto it = exeCache.find (pid);
        if (it == exeCache.end())
            it = exeCache.emplace (pid, exeOfProcess (pid)).first;
        if (! it->second.equalsIgnoreCase (exe))
            return;
        Com<ISimpleAudioVolume> volume;
        if (FAILED (session.QueryInterface (__uuidof (ISimpleAudioVolume), (void**) volume.put())))
            return;
        BOOL muted = FALSE;
        volume->GetMute (&muted);
        if (muted != FALSE)
            volume->SetMute (FALSE, nullptr);   // 0.6 - 0.7.0 muted apps: a muted app records silence
        float now = 1.0f;
        volume->GetMasterVolume (&now);
        if (down)
        {
            if (now > AppBoost::kTurnDown * 1.01f || now < AppBoost::kTurnDown * 0.99f)
            {
                if (before.count (key) == 0)
                    before[key] = AppBoost::volumeToRestore (now);
                volume->SetMasterVolume (AppBoost::kTurnDown, nullptr);
            }
        }
        else if (now <= AppBoost::kTurnDown * 2.0f)
        {
            // Still turned down by us (or left so by a crash): give the volume back.
            const auto it2 = before.find (key);
            volume->SetMasterVolume (it2 != before.end() ? it2->second : 1.0f, nullptr);
        }
    });
    if (! down)
        before.erase (key);
    if (FAILED (h))
        return hrText ("Listing the audio sessions", h);
    return {};
}

juce::String setAppOutputDevice (const juce::String& exe, const juce::String& outputDevice)
{
    ComScope com;
    const DWORD pid = rootProcessOf (exe);
    if (pid == 0)
        return displayName (exe) + " isn't running.";

    // The endpoint id of the device, as Windows' per-app setting wants it.
    juce::String interfacePath;
    if (outputDevice.isNotEmpty())
    {
        Com<IMMDeviceEnumerator> en;
        HRESULT h = CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator), (void**) en.put());
        if (FAILED (h))
            return hrText ("Opening the device list", h);
        Com<IMMDeviceCollection> devices;
        en->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, devices.put());
        UINT count = 0;
        if (devices)
            devices->GetCount (&count);
        for (UINT i = 0; i < count && interfacePath.isEmpty(); ++i)
        {
            Com<IMMDevice> dev;
            Com<IPropertyStore> props;
            if (FAILED (devices->Item (i, dev.put())) || FAILED (dev->OpenPropertyStore (STGM_READ, props.put())))
                continue;
            PROPVARIANT v;
            PropVariantInit (&v);
            if (SUCCEEDED (props->GetValue (keyFriendlyName, &v)) && v.vt == VT_LPWSTR
                && juce::String (v.pwszVal) == outputDevice)
            {
                LPWSTR id = nullptr;
                if (SUCCEEDED (dev->GetId (&id)) && id != nullptr)
                {
                    interfacePath = "\\\\?\\SWD#MMDEVAPI#" + juce::String (id) + "#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
                    CoTaskMemFree (id);
                }
            }
            PropVariantClear (&v);
        }
        if (interfacePath.isEmpty())
            return "\"" + outputDevice + "\" isn't connected.";
    }

    // IAudioPolicyConfigFactory (undocumented; the layout EarTrumpet uses).
    // Its first 19 methods after IInspectable aren't needed.
    struct IPolicyFactory : public IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE unused01() = 0; virtual HRESULT STDMETHODCALLTYPE unused02() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused03() = 0; virtual HRESULT STDMETHODCALLTYPE unused04() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused05() = 0; virtual HRESULT STDMETHODCALLTYPE unused06() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused07() = 0; virtual HRESULT STDMETHODCALLTYPE unused08() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused09() = 0; virtual HRESULT STDMETHODCALLTYPE unused10() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused11() = 0; virtual HRESULT STDMETHODCALLTYPE unused12() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused13() = 0; virtual HRESULT STDMETHODCALLTYPE unused14() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused15() = 0; virtual HRESULT STDMETHODCALLTYPE unused16() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused17() = 0; virtual HRESULT STDMETHODCALLTYPE unused18() = 0;
        virtual HRESULT STDMETHODCALLTYPE unused19() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPersistedDefaultAudioEndpoint (UINT32 pid, EDataFlow flow, ERole role, HSTRING device) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPersistedDefaultAudioEndpoint (UINT32 pid, EDataFlow flow, ERole role, HSTRING* device) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearAllPersistedApplicationDefaultEndpoints() = 0;
    };
    static const GUID iid21H2 = { 0xab3d4648, 0xe242, 0x459f, { 0xb0, 0x2f, 0x54, 0x1c, 0x70, 0x30, 0x63, 0x24 } };
    static const GUID iidDownlevel = { 0x2a59116d, 0x6c4f, 0x45e0, { 0xa7, 0x4f, 0x70, 0x7e, 0x3f, 0xef, 0x92, 0x58 } };

    const wchar_t className[] = L"Windows.Media.Internal.AudioPolicyConfig";
    HSTRING name = nullptr;
    HRESULT h = WindowsCreateString (className, (UINT32) (sizeof (className) / sizeof (wchar_t) - 1), &name);
    if (FAILED (h))
        return hrText ("Preparing the per-app device setting", h);
    IPolicyFactory* factory = nullptr;
    h = RoGetActivationFactory (name, iid21H2, (void**) &factory);
    if (FAILED (h))
        h = RoGetActivationFactory (name, iidDownlevel, (void**) &factory);
    WindowsDeleteString (name);
    if (FAILED (h) || factory == nullptr)
        return hrText ("Windows' per-app output device setting isn't available here:", h);

    HSTRING device = nullptr;
    if (interfacePath.isNotEmpty())
        WindowsCreateString (interfacePath.toWideCharPointer(), (UINT32) interfacePath.length(), &device);
    HRESULT r1 = factory->SetPersistedDefaultAudioEndpoint ((UINT32) pid, eRender, eMultimedia, device);
    HRESULT r2 = factory->SetPersistedDefaultAudioEndpoint ((UINT32) pid, eRender, eConsole, device);
    if (device != nullptr)
        WindowsDeleteString (device);
    factory->Release();
    if (FAILED (r1) || FAILED (r2))
        return hrText ("Setting the app's output device", FAILED (r1) ? r1 : r2);
    return {};
}

//==============================================================================
struct ProcessCapture::Impl
{
    std::thread thread;
    std::atomic<bool> quit { false }, running { false };
    std::atomic<bool> boost { false }, loud { false };
    std::atomic<std::uint32_t> packets { 0 };
    mutable std::mutex errorLock;
    juce::String error;

    void setError (const juce::String& e)
    {
        const std::lock_guard<std::mutex> l (errorLock);
        error = e;
    }

    void run (DWORD pid, double rate, Sink sink, HANDLE started)
    {
        ComScope com;
        auto fail = [&] (const juce::String& e)
        {
            setError (e);
            running.store (false);
            if (started != nullptr)
                SetEvent (started);
        };

        ActivationParams params {};
        params.activationType = 1;
        params.loopback.targetProcessId = pid;
        params.loopback.mode = 0;
        PROPVARIANT pv;
        PropVariantInit (&pv);
        pv.vt = VT_BLOB;
        pv.blob.cbSize = sizeof (params);
        pv.blob.pBlobData = reinterpret_cast<BYTE*> (&params);

        auto* handler = new ActivationHandler();
        Com<IActivateAudioInterfaceAsyncOperation> op;
        HRESULT h = ActivateAudioInterfaceAsync (kProcessLoopbackDevice, __uuidof (IAudioClient), &pv, handler, op.put());
        if (FAILED (h))
        {
            handler->Release();
            return fail (hrText ("Starting the app capture", h));
        }
        if (WaitForSingleObject (handler->done, 5000) != WAIT_OBJECT_0 || FAILED (handler->result) || handler->client == nullptr)
        {
            const auto result = handler->result;
            if (handler->client != nullptr)
                handler->client->Release();
            handler->Release();
            return fail (hrText ("Starting the app capture", result));
        }
        Com<IAudioClient> client;
        client.p = handler->client;
        handler->Release();

        WAVEFORMATEX format {};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 2;
        format.nSamplesPerSec = (DWORD) rate;
        format.wBitsPerSample = 32;
        format.nBlockAlign = (WORD) (format.nChannels * format.wBitsPerSample / 8);
        format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
        h = client->Initialize (AUDCLNT_SHAREMODE_SHARED, flags, 200000 /* 20 ms */, 0, &format, nullptr);
        if (FAILED (h))
            return fail (hrText ("Opening the app capture", h));
        HANDLE ready = CreateEventW (nullptr, FALSE, FALSE, nullptr);
        Com<IAudioCaptureClient> capture;
        if (FAILED (h = client->SetEventHandle (ready))
            || FAILED (h = client->GetService (__uuidof (IAudioCaptureClient), (void**) capture.put()))
            || FAILED (h = client->Start()))
        {
            CloseHandle (ready);
            return fail (hrText ("Starting the app capture", h));
        }
        running.store (true);
        if (started != nullptr)
            SetEvent (started);

        std::vector<float> l (96000), r (96000);
        float* ch[2] { l.data(), r.data() };
        AppBoost booster;
        while (! quit.load (std::memory_order_acquire))
        {
            WaitForSingleObject (ready, 100);
            UINT32 frames = 0;
            while (SUCCEEDED (capture->GetNextPacketSize (&frames)) && frames > 0)
            {
                BYTE* data = nullptr;
                DWORD bufferFlags = 0;
                if (FAILED (h = capture->GetBuffer (&data, &frames, &bufferFlags, nullptr, nullptr)))
                    break;
                const int n = (int) std::min<UINT32> (frames, (UINT32) l.size());
                const auto* x = reinterpret_cast<const float*> (data);
                for (int i = 0; i < n; ++i)
                {
                    const bool silent = (bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || x == nullptr;
                    l[(size_t) i] = silent ? 0.0f : x[2 * i];
                    r[(size_t) i] = silent ? 0.0f : x[2 * i + 1];
                }
                capture->ReleaseBuffer (frames);
                booster.setEnabled (boost.load (std::memory_order_relaxed));
                booster.process (l.data(), r.data(), n, rate);
                if (booster.sawLoud())
                    loud.store (true, std::memory_order_relaxed);
                packets.fetch_add (1, std::memory_order_relaxed);
                if (sink)
                    sink (ch, 2, n);
            }
            if (FAILED (h) && h != AUDCLNT_S_BUFFER_EMPTY)
            {
                setError (hrText ("Recording the app", h));
                break;
            }
        }
        client->Stop();
        CloseHandle (ready);
        running.store (false);
    }
};

ProcessCapture::ProcessCapture() : impl (std::make_unique<Impl>()) {}
ProcessCapture::~ProcessCapture() { stop(); }

juce::String ProcessCapture::start (const juce::String& exe, double sampleRate, Sink sink)
{
    stop();
    if (isTestApp (exe))
        return startTone (sampleRate, std::move (sink));
    if (! isCaptureSupported())
        return "Capturing an app needs Windows 10 version 2004 or later.";
    const DWORD pid = rootProcessOf (exe);
    if (pid == 0)
        return displayName (exe) + " isn't running. It is picked up as soon as it starts.";
    impl->setError ({});
    impl->quit.store (false);
    HANDLE started = CreateEventW (nullptr, TRUE, FALSE, nullptr);
    impl->thread = std::thread ([this, pid, sampleRate, sink = std::move (sink), started]
                                { impl->run (pid, sampleRate > 0.0 ? sampleRate : 48000.0, sink, started); });
    WaitForSingleObject (started, 6000);
    CloseHandle (started);
    if (! impl->running.load())
    {
        const auto e = getError();
        stop();
        return e.isNotEmpty() ? e : juce::String ("The app capture didn't start.");
    }
    return {};
}

void ProcessCapture::stop()
{
    stopTone();
    impl->quit.store (true, std::memory_order_release);
    if (impl->thread.joinable())
        impl->thread.join();
    impl->running.store (false);
}

bool ProcessCapture::isRunning() const noexcept { return toneRunning() || impl->running.load(); }
void ProcessCapture::setBoost (bool on) noexcept { impl->boost.store (on, std::memory_order_relaxed); }
bool ProcessCapture::takeLoud() noexcept { return impl->loud.exchange (false, std::memory_order_relaxed); }
std::uint32_t ProcessCapture::getPackets() const noexcept { return tonePackets() + impl->packets.load (std::memory_order_relaxed); }
juce::String ProcessCapture::getError() const
{
    const std::lock_guard<std::mutex> l (impl->errorLock);
    return impl->error;
}

} // namespace vc::apps

#else // ---------------------------------------------------------------------

namespace vc::apps {

bool isCaptureSupported() { return false; }
std::vector<AudioApp> listPlatform() { return {}; }
juce::String setAppTurnedDownPlatform (const juce::String&, bool) { return "Only available on Windows."; }
juce::String setAppOutputDevice (const juce::String&, const juce::String&) { return "Only available on Windows."; }

struct ProcessCapture::Impl {};
ProcessCapture::ProcessCapture() : impl (std::make_unique<Impl>()) {}
ProcessCapture::~ProcessCapture() { stop(); }
juce::String ProcessCapture::start (const juce::String& exe, double sampleRate, Sink sink)
{
    stop();
    if (isTestApp (exe))
        return startTone (sampleRate, std::move (sink));
    return "Capturing an app's sound is only available on Windows.";
}
void ProcessCapture::stop() { stopTone(); }
bool ProcessCapture::isRunning() const noexcept { return toneRunning(); }
void ProcessCapture::setBoost (bool) noexcept {}
bool ProcessCapture::takeLoud() noexcept { return false; }
std::uint32_t ProcessCapture::getPackets() const noexcept { return tonePackets(); }
juce::String ProcessCapture::getError() const { return {}; }

} // namespace vc::apps

#endif
