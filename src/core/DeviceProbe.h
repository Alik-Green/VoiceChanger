#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vc {

/**
    Read-only description of the machine's audio endpoints, as Windows reports
    them. Collected WITHOUT opening any stream (IMMDevice / IAudioClient
    activation + queries only). Every field that could not be read carries the
    reason instead of a guess.
*/
enum class Tri { unknown, no, yes };

inline const char* triName (Tri t) noexcept
{
    return t == Tri::yes ? "yes" : t == Tri::no ? "no" : "unknown";
}

struct ProbedMixFormat
{
    bool valid = false;
    double sampleRate = 0.0;
    int channels = 0;
    int bitsPerSample = 0;     // container bits
    int validBits = 0;         // valid bits (WAVEFORMATEXTENSIBLE), else = bitsPerSample
    bool isFloat = false;
    std::string error;         // why it couldn't be read
};

/** IAudioClient3::GetSharedModeEnginePeriod at the current mix format (frames). */
struct ProbedSharedPeriods
{
    bool valid = false;
    std::uint32_t defaultFrames = 0, fundamentalFrames = 0, minFrames = 0, maxFrames = 0;
    std::string error;         // e.g. "IAudioClient3 not available (Windows older than 10)"
};

/** IAudioClient::GetDevicePeriod (100 ns units -> ms) and exclusive-mode policy. */
struct ProbedExclusive
{
    bool periodsValid = false;
    double defaultPeriodMs = 0.0;   // the shared-mode engine period
    double minimumPeriodMs = 0.0;   // smallest exclusive-mode period
    std::string periodsError;
    Tri permitted = Tri::unknown;   // "Allow applications to take exclusive control"
    std::string permittedDetail;
    std::vector<double> supportedRates;   // rates the driver accepts in exclusive mode (IsFormatSupported)
};

struct ProbedDevice
{
    bool isInput = false;
    std::string name;          // friendly name (what JUCE shows)
    std::string endpointId;    // IMMDevice::GetId
    std::string adapterName;   // PKEY_DeviceInterface_FriendlyName (driver / adapter)
    ProbedMixFormat mix;
    ProbedSharedPeriods shared;
    ProbedExclusive exclusive;
    Tri looksVirtual = Tri::unknown;
    std::string virtualReason; // e.g. "software-enumerated (ROOT\\...)" or "name contains \"Sonar\""
};

struct ProbeReport
{
    bool ok = false;           // the enumeration itself worked
    std::string error;         // why not (platform, COM failure, ...)
    std::string platform;      // "Windows (WASAPI / MMDevice API)" or "unsupported platform"
    std::vector<ProbedDevice> devices;
    double durationMs = -1.0;  // wall time of the probe (measured by the caller), -1 = not measured

    /** Exact friendly-name match, then the name without a trailing " (N)"
        suffix (JUCE de-duplicates identical names that way). */
    const ProbedDevice* find (const std::string& name, bool isInput) const
    {
        if (name.empty())
            return nullptr;
        for (const auto& d : devices)
            if (d.isInput == isInput && d.name == name)
                return &d;
        auto stripped = name;
        if (const auto open = stripped.rfind (" ("); open != std::string::npos && stripped.back() == ')')
            stripped = stripped.substr (0, open);
        for (const auto& d : devices)
            if (d.isInput == isInput && d.name == stripped)
                return &d;
        return nullptr;
    }
};

/**
    Virtual-device detection from what Windows exposes without undocumented
    APIs: the endpoint and adapter names. A match -> yes + the reason. No match
    -> unknown (not "no"): Windows has no documented "is virtual" flag.
*/
inline void classifyVirtual (ProbedDevice& d)
{
    for (const char* key : { "Sonar", "VB-Audio", "CABLE Input", "CABLE Output", "Voicemeeter", "VoiceMeeter", "Virtual",
                             "NVIDIA Broadcast", "Krisp", "Wave Link", "Steam Streaming" })
        for (const auto* field : { &d.name, &d.adapterName })
            if (field->find (key) != std::string::npos)
            {
                d.looksVirtual = Tri::yes;
                d.virtualReason = std::string (field == &d.name ? "name" : "adapter") + " contains \"" + key + "\"";
                return;
            }
    d.looksVirtual = Tri::unknown;
    d.virtualReason = "no virtual-device marker in the name; Windows has no documented flag for this";
}

/** Mockable probe (tests use a fake; the app uses the Windows implementation). */
class IDeviceProbe
{
public:
    virtual ~IDeviceProbe() = default;
    /** Message thread / any non-audio thread. Opens no audio stream. */
    virtual ProbeReport probe() = 0;
};

/** Platform probe: WASAPI on Windows, a "not available" report elsewhere. */
std::unique_ptr<IDeviceProbe> createPlatformDeviceProbe();

} // namespace vc
