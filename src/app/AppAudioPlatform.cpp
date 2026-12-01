// Apps -> channels (D32): audio sessions, process loopback capture, per-app
// mute and per-app output device. See AppAudio.h.

#include "AppAudio.h"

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
juce::String setAppMutedPlatform (const juce::String& exe, bool mute);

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

juce::String setAppMuted (const juce::String& exe, bool mute)
{
    {
        const std::lock_guard<std::mutex> l (previewLock);
        if (previewApps || isTestApp (exe))
            return {};   // previews / the test app: nothing to mute in Windows
    }
    return setAppMutedPlatform (exe, mute);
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

#include <map>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mmdevapi.lib")
#pragma comment(lib, "runtimeobject.lib")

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

juce::String exeOfProcess (DWORD pid)
{
    juce::String exe;
    if (HANDLE h = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
    {
        wchar_t path[MAX_PATH * 2] {};
        DWORD size = (DWORD) (sizeof (path) / sizeof (path[0]));
        if (QueryFullProcessImageNameW (h, 0, path, &size))
            exe = juce::File (juce::String (path)).getFileName();
        CloseHandle (h);
    }
    return exe;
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

/** The root process of `exe` (its parent is another program), so capturing
    "the process tree" includes the helper processes browsers and chat apps
    play audio from. 0 if it isn't running. */
DWORD rootProcessOf (const juce::String& exe)
{
    const auto list = processes();
    std::map<DWORD, const ProcessEntry*> byPid;
    for (const auto& p : list)
        byPid[p.pid] = &p;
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
    std::map<DWORD, juce::String> exeCache;
    forEachSession ([&] (IAudioSessionControl2& session, DWORD pid)
    {
        if (pid == self)
            return;
        auto it = exeCache.find (pid);
        if (it == exeCache.end())
            it = exeCache.emplace (pid, exeOfProcess (pid)).first;
        const auto exe = it->second;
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
        out.push_back ({ exe, displayName (exe), (std::uint32_t) pid, state == AudioSessionStateActive });
    });
    std::sort (out.begin(), out.end(), [] (const AudioApp& a, const AudioApp& b)
               { return a.playing != b.playing ? a.playing : a.name.compareIgnoreCase (b.name) < 0; });
    return out;
}

juce::String setAppMutedPlatform (const juce::String& exe, bool mute)
{
    ComScope com;
    std::map<DWORD, juce::String> exeCache;
    int changed = 0;
    const HRESULT h = forEachSession ([&] (IAudioSessionControl2& session, DWORD pid)
    {
        auto it = exeCache.find (pid);
        if (it == exeCache.end())
            it = exeCache.emplace (pid, exeOfProcess (pid)).first;
        if (! it->second.equalsIgnoreCase (exe))
            return;
        Com<ISimpleAudioVolume> volume;
        if (SUCCEEDED (session.QueryInterface (__uuidof (ISimpleAudioVolume), (void**) volume.put())))
        {
            BOOL now = FALSE;
            volume->GetMute (&now);
            if ((now != FALSE) != mute)
                volume->SetMute (mute ? TRUE : FALSE, nullptr);
            ++changed;
        }
    });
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
juce::String setAppMutedPlatform (const juce::String&, bool) { return "Only available on Windows."; }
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
std::uint32_t ProcessCapture::getPackets() const noexcept { return tonePackets(); }
juce::String ProcessCapture::getError() const { return {}; }

} // namespace vc::apps

#endif
