// The virtual microphone's name (D33). See VirtualMic.h.

#include "VirtualMic.h"

#include "core/SettingsStore.h"

#include <juce_events/juce_events.h>

#include <mutex>
#include <thread>

namespace vc::vmic {

namespace {
std::mutex previewLock;
std::optional<Cable>& previewStorage()
{
    static std::optional<Cable> p;
    return p;
}

/** Original names of the endpoints we renamed (to restore them). */
juce::File namesFile() { return SettingsStore::getAppDataDirectory().getChildFile ("virtual-mic.json"); }

juce::String originalNameOf (const juce::String& id)
{
    const auto v = juce::JSON::parse (namesFile().loadFileAsString());
    return v.getProperty (juce::Identifier (id.isNotEmpty() ? id : juce::String ("none")), {}).toString();
}

void rememberOriginal (const juce::String& id, const juce::String& desc)
{
    if (id.isEmpty() || originalNameOf (id).isNotEmpty())
        return;
    auto v = juce::JSON::parse (namesFile().loadFileAsString());
    auto* o = v.getDynamicObject();
    juce::DynamicObject::Ptr fresh;
    if (o == nullptr)
    {
        fresh = new juce::DynamicObject();
        o = fresh.get();
        v = juce::var (fresh.get());
    }
    o->setProperty (juce::Identifier (id), desc);
    namesFile().replaceWithText (juce::JSON::toString (v));
}
} // namespace

void setPreview (std::optional<Cable> cable)
{
    const std::lock_guard<std::mutex> l (previewLock);
    previewStorage() = std::move (cable);
}

} // namespace vc::vmic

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
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <propsys.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace vc::vmic {

namespace {

// Documented property keys (functiondiscoverykeys_devpkey.h), defined locally
// so no INITGUID is needed (the SDK only declares them).
constexpr PROPERTYKEY keyFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
constexpr PROPERTYKEY keyDeviceDesc = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 2 };
constexpr PROPERTYKEY keyInterfaceFriendlyName = { { 0x026e516e, 0xb814, 0x414b, { 0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22 } }, 2 };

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

struct ComScope
{
    HRESULT hr;
    ComScope() : hr (CoInitializeEx (nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() { if (SUCCEEDED (hr)) CoUninitialize(); }
};

juce::String readString (IPropertyStore& props, const PROPERTYKEY& key)
{
    juce::String out;
    PROPVARIANT v;
    PropVariantInit (&v);
    if (SUCCEEDED (props.GetValue (key, &v)) && v.vt == VT_LPWSTR && v.pwszVal != nullptr)
        out = juce::String (v.pwszVal);
    PropVariantClear (&v);
    return out;
}

struct Endpoint { juce::String id, friendly, desc, iface; };

std::vector<Endpoint> endpoints (EDataFlow flow)
{
    std::vector<Endpoint> out;
    Com<IMMDeviceEnumerator> en;
    if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator), (void**) en.put())))
        return out;
    Com<IMMDeviceCollection> devices;
    if (FAILED (en->EnumAudioEndpoints (flow, DEVICE_STATE_ACTIVE, devices.put())))
        return out;
    UINT count = 0;
    devices->GetCount (&count);
    for (UINT i = 0; i < count; ++i)
    {
        Com<IMMDevice> dev;
        Com<IPropertyStore> props;
        if (FAILED (devices->Item (i, dev.put())) || FAILED (dev->OpenPropertyStore (STGM_READ, props.put())))
            continue;
        Endpoint e;
        LPWSTR id = nullptr;
        if (SUCCEEDED (dev->GetId (&id)) && id != nullptr)
        {
            e.id = juce::String (id);
            CoTaskMemFree (id);
        }
        e.friendly = readString (*props.p, keyFriendlyName);
        e.desc = readString (*props.p, keyDeviceDesc);
        e.iface = readString (*props.p, keyInterfaceFriendlyName);
        out.push_back (std::move (e));
    }
    return out;
}

} // namespace

Cable find (const juce::String& playbackDevice)
{
    {
        const std::lock_guard<std::mutex> l (previewLock);
        if (previewStorage())
            return *previewStorage();
    }
    Cable c;
    if (playbackDevice.isEmpty())
        return c;
    ComScope com;
    juce::String iface;
    for (const auto& e : endpoints (eRender))
        if (e.friendly == playbackDevice)
            iface = e.iface;
    if (iface.isEmpty())
        return c;
    int matches = 0;
    for (const auto& e : endpoints (eCapture))
        if (e.iface == iface)
        {
            ++matches;
            c.recordingName = e.friendly;
            c.recordingId = e.id;
            c.recordingDesc = e.desc;
        }
    if (matches != 1)
        return {};   // not a cable (or an interface with several recording sides): don't guess
    c.found = true;
    c.playbackName = playbackDevice;
    c.interfaceName = iface;
    c.originalDesc = originalNameOf (c.recordingId);
    return c;
}

void rename (const Cable& cable, const juce::String& newName, std::function<void (juce::String)> done)
{
    const auto name = newName.isNotEmpty() ? newName.trim().substring (0, 60)
                                           : (cable.originalDesc.isNotEmpty() ? cable.originalDesc : juce::String ("CABLE Output"));
    rememberOriginal (cable.recordingId, cable.recordingDesc);
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
    const auto params = "--rename-endpoint \"" + cable.recordingId + "\" \"" + name.replace ("\"", "'") + "\"";
    std::thread ([exe, params, done = std::move (done)]
    {
        juce::String result;
        SHELLEXECUTEINFOW info {};
        info.cbSize = sizeof (info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        info.lpVerb = L"runas";
        info.lpFile = exe.toWideCharPointer();
        info.lpParameters = params.toWideCharPointer();
        info.nShow = SW_HIDE;
        if (! ShellExecuteExW (&info) || info.hProcess == nullptr)
        {
            result = GetLastError() == ERROR_CANCELLED ? juce::String ("The administrator prompt was cancelled: the name wasn't changed.")
                                                       : juce::String ("Couldn't start the administrator helper.");
        }
        else
        {
            WaitForSingleObject (info.hProcess, 30000);
            DWORD code = 1;
            GetExitCodeProcess (info.hProcess, &code);
            CloseHandle (info.hProcess);
            if (code != 0)
                result = "Windows refused the new name (error " + juce::String ((int) code) + ").";
        }
        juce::MessageManager::callAsync ([done, result] { if (done) done (result); });
    }).detach();
}

int runRenameCommand (const juce::String& endpointId, const juce::String& newName)
{
    ComScope com;
    Com<IMMDeviceEnumerator> en;
    if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator), (void**) en.put())))
        return 2;
    Com<IMMDevice> dev;
    if (FAILED (en->GetDevice (endpointId.toWideCharPointer(), dev.put())))
        return 3;
    Com<IPropertyStore> props;
    if (FAILED (dev->OpenPropertyStore (STGM_READWRITE, props.put())))
        return 5;   // ERROR_ACCESS_DENIED: not elevated
    PROPVARIANT v;
    PropVariantInit (&v);
    v.vt = VT_LPWSTR;
    const auto wide = newName.toWideCharPointer();
    const size_t bytes = (wcslen (wide) + 1) * sizeof (wchar_t);
    v.pwszVal = static_cast<LPWSTR> (CoTaskMemAlloc (bytes));
    if (v.pwszVal == nullptr)
        return 8;
    memcpy (v.pwszVal, wide, bytes);
    HRESULT h = props->SetValue (keyDeviceDesc, v);
    if (SUCCEEDED (h))
        h = props->Commit();
    PropVariantClear (&v);
    return SUCCEEDED (h) ? 0 : 6;
}

} // namespace vc::vmic

#else // ---------------------------------------------------------------------

namespace vc::vmic {

Cable find (const juce::String&)
{
    const std::lock_guard<std::mutex> l (previewLock);
    return previewStorage().value_or (Cable {});
}

void rename (const Cable&, const juce::String&, std::function<void (juce::String)> done)
{
    juce::MessageManager::callAsync ([done] { if (done) done ("Renaming the virtual microphone is only available on Windows."); });
}

int runRenameCommand (const juce::String&, const juce::String&) { return 1; }

} // namespace vc::vmic

#endif
