// Read-only audio endpoint probe. Windows: MMDevice API + IAudioClient /
// IAudioClient3 queries from the standard Windows SDK headers. No stream is
// opened (IAudioClient::Initialize is never called), nothing is changed, and no
// undocumented interfaces (e.g. PolicyConfig) are used.

#include "core/DeviceProbe.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <propidl.h>
#include <propsys.h>

#include <cstdio>

#pragma comment(lib, "ole32.lib")

namespace vc {

namespace {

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

struct CoTaskString
{
    LPWSTR p = nullptr;
    ~CoTaskString() { if (p != nullptr) CoTaskMemFree (p); }
};

struct CoTaskFormat
{
    WAVEFORMATEX* p = nullptr;
    ~CoTaskFormat() { if (p != nullptr) CoTaskMemFree (p); }
};

std::string hr (const char* what, HRESULT h)
{
    char buf[160];
    std::snprintf (buf, sizeof (buf), "%s failed (HRESULT 0x%08lX)", what, (unsigned long) h);
    return buf;
}

std::string utf8 (const wchar_t* w)
{
    if (w == nullptr || *w == 0)
        return {};
    const int n = WideCharToMultiByte (CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s ((size_t) (n > 0 ? n - 1 : 0), '\0');
    if (n > 1)
        WideCharToMultiByte (CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string stringProperty (IPropertyStore* store, const PROPERTYKEY& key)
{
    PROPVARIANT v;
    PropVariantInit (&v);
    std::string result;
    if (SUCCEEDED (store->GetValue (key, &v)) && v.vt == VT_LPWSTR)
        result = utf8 (v.pwszVal);
    PropVariantClear (&v);
    return result;
}

// Documented property keys (functiondiscoverykeys_devpkey.h), defined locally
// so no INITGUID / extra import library is needed.
constexpr PROPERTYKEY keyDeviceFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
constexpr PROPERTYKEY keyInterfaceFriendlyName = { { 0x026e516e, 0xb814, 0x414b, { 0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22 } }, 2 };

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT / _PCM (defined here to avoid INITGUID / ksmedia.h)
constexpr GUID subtypeFloat = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID subtypePcm   = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

WAVEFORMATEXTENSIBLE makeFormat (double rate, int channels, int bits, int validBits, bool isFloat)
{
    WAVEFORMATEXTENSIBLE f {};
    f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f.Format.nChannels = (WORD) channels;
    f.Format.nSamplesPerSec = (DWORD) rate;
    f.Format.wBitsPerSample = (WORD) bits;
    f.Format.nBlockAlign = (WORD) (channels * bits / 8);
    f.Format.nAvgBytesPerSec = f.Format.nSamplesPerSec * f.Format.nBlockAlign;
    f.Format.cbSize = sizeof (WAVEFORMATEXTENSIBLE) - sizeof (WAVEFORMATEX);
    f.Samples.wValidBitsPerSample = (WORD) validBits;
    f.dwChannelMask = channels == 1 ? SPEAKER_FRONT_CENTER : channels == 2 ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT) : 0;
    f.SubFormat = isFloat ? subtypeFloat : subtypePcm;
    return f;
}

void probeClient (IMMDevice* device, ProbedDevice& d)
{
    Com<IAudioClient> client;
    const HRESULT ha = device->Activate (__uuidof (IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**> (client.put()));
    if (FAILED (ha))
    {
        d.mix.error = d.shared.error = d.exclusive.periodsError = hr ("IMMDevice::Activate(IAudioClient)", ha);
        d.exclusive.permittedDetail = "not checked (no audio client)";
        return;
    }

    // Mix format = the format Windows' shared-mode engine runs this endpoint at
    // (Sound settings > device > Format).
    CoTaskFormat mix;
    if (const HRESULT h = client->GetMixFormat (&mix.p); FAILED (h) || mix.p == nullptr)
    {
        d.mix.error = hr ("IAudioClient::GetMixFormat", h);
    }
    else
    {
        d.mix.valid = true;
        d.mix.sampleRate = (double) mix.p->nSamplesPerSec;
        d.mix.channels = mix.p->nChannels;
        d.mix.bitsPerSample = mix.p->wBitsPerSample;
        d.mix.validBits = mix.p->wBitsPerSample;
        d.mix.isFloat = mix.p->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        if (mix.p->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix.p->cbSize >= sizeof (WAVEFORMATEXTENSIBLE) - sizeof (WAVEFORMATEX))
        {
            const auto* x = reinterpret_cast<const WAVEFORMATEXTENSIBLE*> (mix.p);
            d.mix.validBits = x->Samples.wValidBitsPerSample;
            d.mix.isFloat = IsEqualGUID (x->SubFormat, subtypeFloat) != 0;
        }
    }

    REFERENCE_TIME defPeriod = 0, minPeriod = 0;
    if (const HRESULT h = client->GetDevicePeriod (&defPeriod, &minPeriod); FAILED (h))
    {
        d.exclusive.periodsError = hr ("IAudioClient::GetDevicePeriod", h);
    }
    else
    {
        d.exclusive.periodsValid = true;
        d.exclusive.defaultPeriodMs = (double) defPeriod / 10000.0;
        d.exclusive.minimumPeriodMs = (double) minPeriod / 10000.0;
    }

    // Shared-mode engine periods (what Low Latency Mode can use), at the mix format.
    Com<IAudioClient3> client3;
    if (const HRESULT h = device->Activate (__uuidof (IAudioClient3), CLSCTX_ALL, nullptr, reinterpret_cast<void**> (client3.put()));
        FAILED (h))
    {
        d.shared.error = hr ("IAudioClient3 (Windows 10+) activation", h);
    }
    else if (mix.p == nullptr)
    {
        d.shared.error = "not queried: mix format unavailable";
    }
    else
    {
        UINT32 def = 0, fund = 0, mn = 0, mx = 0;
        if (const HRESULT h2 = client3->GetSharedModeEnginePeriod (mix.p, &def, &fund, &mn, &mx); FAILED (h2))
        {
            d.shared.error = hr ("IAudioClient3::GetSharedModeEnginePeriod", h2);
        }
        else
        {
            d.shared.valid = true;
            d.shared.defaultFrames = def;
            d.shared.fundamentalFrames = fund;
            d.shared.minFrames = mn;
            d.shared.maxFrames = mx;
        }
    }

    // Exclusive-mode formats the driver accepts (IsFormatSupported only: no stream).
    const int channels = d.mix.valid ? d.mix.channels : (d.isInput ? 1 : 2);
    struct Variant { int bits, valid; bool isFloat; };
    // Kept short: every query goes to the driver, and the probe runs before each open.
    const Variant variants[] = { { 32, 32, true }, { 32, 24, false }, { 16, 16, false } };
    bool notAllowed = false, anyOk = false;
    HRESULT lastFail = S_OK;
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        bool ok = false;
        for (const auto& v : variants)
        {
            auto f = makeFormat (rate, channels, v.bits, v.valid, v.isFloat);
            const HRESULT h = client->IsFormatSupported (AUDCLNT_SHAREMODE_EXCLUSIVE, &f.Format, nullptr);
            if (h == S_OK)
            {
                ok = true;
                break;
            }
            if (h == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED)
                notAllowed = true;
            lastFail = h;
        }
        if (ok)
        {
            anyOk = true;
            d.exclusive.supportedRates.push_back (rate);
        }
    }
    if (notAllowed)
    {
        d.exclusive.permitted = Tri::no;
        d.exclusive.permittedDetail = "Windows reports exclusive mode is not allowed for this device "
                                      "(Sound settings > device > Advanced > \"Allow applications to take exclusive control\")";
    }
    else if (anyOk)
    {
        d.exclusive.permitted = Tri::unknown;
        d.exclusive.permittedDetail = "the driver accepts exclusive-mode formats; whether Windows allows exclusive control "
                                      "is only known when a stream opens";
    }
    else
    {
        d.exclusive.permitted = Tri::unknown;
        d.exclusive.permittedDetail = hr ("IsFormatSupported(EXCLUSIVE) accepted no tested format; last", lastFail);
    }
}

class WasapiDeviceProbe final : public IDeviceProbe
{
public:
    ProbeReport probe() override
    {
        ProbeReport r;
        r.platform = "Windows (MMDevice API / WASAPI, read-only)";

        const HRESULT init = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
        const bool mustUninit = SUCCEEDED (init);   // RPC_E_CHANGED_MODE: COM already up on this thread (fine)
        probeAll (r);
        if (mustUninit)
            CoUninitialize();
        return r;
    }

private:
    static void probeAll (ProbeReport& r)
    {
        Com<IMMDeviceEnumerator> enumerator;
        if (const HRESULT h = CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof (IMMDeviceEnumerator),
                                                reinterpret_cast<void**> (enumerator.put()));
            FAILED (h))
        {
            r.error = hr ("CoCreateInstance(MMDeviceEnumerator)", h);
            return;
        }

        Com<IMMDeviceCollection> collection;
        UINT count = 0;
        if (const HRESULT h = enumerator->EnumAudioEndpoints (eAll, DEVICE_STATE_ACTIVE, collection.put()); FAILED (h))
        {
            r.error = hr ("IMMDeviceEnumerator::EnumAudioEndpoints", h);
            return;
        }
        collection->GetCount (&count);
        r.ok = true;

        for (UINT i = 0; i < count; ++i)
        {
            Com<IMMDevice> device;
            if (FAILED (collection->Item (i, device.put())))
                continue;

            ProbedDevice d;
            {
                Com<IMMEndpoint> endpoint;
                EDataFlow flow = eRender;
                if (SUCCEEDED (device->QueryInterface (__uuidof (IMMEndpoint), reinterpret_cast<void**> (endpoint.put()))))
                    endpoint->GetDataFlow (&flow);
                d.isInput = flow == eCapture;
            }
            {
                CoTaskString id;
                if (SUCCEEDED (device->GetId (&id.p)))
                    d.endpointId = utf8 (id.p);
            }
            {
                Com<IPropertyStore> props;
                if (SUCCEEDED (device->OpenPropertyStore (STGM_READ, props.put())))
                {
                    d.name = stringProperty (props.p, keyDeviceFriendlyName);
                    d.adapterName = stringProperty (props.p, keyInterfaceFriendlyName);
                }
            }
            probeClient (device.p, d);
            classifyVirtual (d);
            r.devices.push_back (std::move (d));
        }
    }
};

} // namespace

std::unique_ptr<IDeviceProbe> createPlatformDeviceProbe() { return std::make_unique<WasapiDeviceProbe>(); }

} // namespace vc

#else

namespace vc {

namespace {
class UnavailableDeviceProbe final : public IDeviceProbe
{
public:
    ProbeReport probe() override
    {
        ProbeReport r;
        r.platform = "unsupported platform";
        r.error = "the device probe is only implemented for Windows (WASAPI)";
        return r;
    }
};
} // namespace

std::unique_ptr<IDeviceProbe> createPlatformDeviceProbe() { return std::make_unique<UnavailableDeviceProbe>(); }

} // namespace vc

#endif
