#include "SettingsStore.h"

namespace vc {

namespace {
constexpr int settingsVersion = 1;
}

SettingsStore::SettingsStore()
    : file (getAppDataDirectory().getChildFile ("settings.json"))
{
}

SettingsStore::SettingsStore (juce::File settingsFile)
    : file (std::move (settingsFile))
{
}

juce::File SettingsStore::getAppDataDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("VoiceChanger");
}

juce::var SettingsStore::toVar (const DeviceSettings& s)
{
    auto* device = new juce::DynamicObject();
    device->setProperty ("type", s.deviceType);
    device->setProperty ("input", s.inputDevice);
    device->setProperty ("output", s.outputDevice);
    device->setProperty ("sampleRate", s.sampleRate);
    device->setProperty ("bufferSize", s.bufferSize);
    device->setProperty ("autoBufferSize", s.autoBufferSize);
    device->setProperty ("muted", s.muted);

    auto* root = new juce::DynamicObject();
    root->setProperty ("version", settingsVersion);
    root->setProperty ("device", juce::var (device));
    return juce::var (root);
}

DeviceSettings SettingsStore::fromVar (const juce::var& v)
{
    DeviceSettings s;
    const auto device = v.getProperty ("device", {});

    if (! device.isObject())
        return s;

    s.deviceType     = device.getProperty ("type", s.deviceType).toString();
    s.inputDevice    = device.getProperty ("input", s.inputDevice).toString();
    s.outputDevice   = device.getProperty ("output", s.outputDevice).toString();
    s.sampleRate     = (double) device.getProperty ("sampleRate", s.sampleRate);
    s.bufferSize     = (int) device.getProperty ("bufferSize", s.bufferSize);
    s.autoBufferSize = (bool) device.getProperty ("autoBufferSize", s.autoBufferSize);
    s.muted          = (bool) device.getProperty ("muted", s.muted);

    if (! (s.sampleRate > 0.0 && s.sampleRate <= 768000.0))
        s.sampleRate = 48000.0;
    if (s.bufferSize < 0 || s.bufferSize > 8192)
        s.bufferSize = 0;

    return s;
}

DeviceSettings SettingsStore::loadDeviceSettings() const
{
    if (! file.existsAsFile())
        return {};

    juce::var parsed;
    if (juce::JSON::parse (file.loadFileAsString(), parsed).failed())
        return {};

    return fromVar (parsed);
}

bool SettingsStore::saveDeviceSettings (const DeviceSettings& settings) const
{
    if (! file.getParentDirectory().createDirectory())
        return false;

    juce::TemporaryFile temp (file);
    if (! temp.getFile().replaceWithText (juce::JSON::toString (toVar (settings))))
        return false;

    return temp.overwriteTargetFileWithTemporary();
}

} // namespace vc
