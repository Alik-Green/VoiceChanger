#include "SettingsStore.h"

#include "DeviceModePolicy.h"

namespace vc {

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

VersionedJsonFile SettingsStore::makeFile() const
{
    std::vector<Migration> migrations {
        // v1 -> v2: UI preferences were added. Phase 1 had none: use defaults.
        { 1, [] (juce::DynamicObject& o)
          {
              if (! o.hasProperty ("ui"))
                  o.setProperty ("ui", toVar (AppSettings {}).getProperty ("ui", {}));
          } },
        // v2 -> v3: the "simple" workspace became "mixer"; windowState added (default: centred).
        { 2, [] (juce::DynamicObject& o)
          {
              if (auto* ui = o.getProperty ("ui").getDynamicObject())
                  if (ui->getProperty ("workspace").toString() == "simple")
                      ui->setProperty ("workspace", "mixer");
          } },
        // v3 -> v4: the default device mode became "fast shared" (Low Latency
        // Mode). Plain shared / Exclusive were mostly picked automatically by
        // the old Exclusive-first policy, so switch them once; if Low Latency
        // can't open the devices, the engine falls back to plain shared and
        // remembers that. The "eq" workspace became the Voice view (the
        // Equalizer is now a voice effect).
        { 3, [] (juce::DynamicObject& o)
          {
              if (auto* device = o.getProperty ("device").getDynamicObject())
              {
                  const auto type = device->getProperty ("type").toString();
                  if (type == DeviceModePolicy::shared || type == DeviceModePolicy::exclusive)
                      device->setProperty ("type", juce::String (DeviceModePolicy::lowLatency));
              }
              if (auto* ui = o.getProperty ("ui").getDynamicObject())
                  if (ui->getProperty ("workspace").toString() == "eq")
                      ui->setProperty ("workspace", "voice");
          } },
    };
    return VersionedJsonFile (file, schemaVersion, std::move (migrations));
}

juce::var SettingsStore::toVar (const AppSettings& a)
{
    const auto& s = a.device;
    auto* device = new juce::DynamicObject();
    device->setProperty ("type", s.deviceType);
    device->setProperty ("input", s.inputDevice);
    device->setProperty ("output", s.outputDevice);
    device->setProperty ("sampleRate", s.sampleRate);
    device->setProperty ("bufferSize", s.bufferSize);
    device->setProperty ("autoBufferSize", s.autoBufferSize);
    device->setProperty ("muted", s.muted);

    auto* ui = new juce::DynamicObject();
    ui->setProperty ("theme", a.ui.themeMode);
    ui->setProperty ("accent", a.ui.accent);
    ui->setProperty ("customAccent", a.ui.customAccent);
    ui->setProperty ("workspace", a.ui.workspace);
    juce::Array<juce::var> toolbar;
    for (const auto& t : a.ui.toolbar)
        toolbar.add (t);
    ui->setProperty ("toolbar", toolbar);
    ui->setProperty ("uiScale", a.ui.uiScale);
    ui->setProperty ("windowState", a.ui.windowState);

    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", schemaVersion);
    root->setProperty ("device", juce::var (device));
    root->setProperty ("ui", juce::var (ui));
    return juce::var (root);
}

AppSettings SettingsStore::fromVar (const juce::var& v)
{
    AppSettings a;
    auto& s = a.device;

    if (const auto device = v.getProperty ("device", {}); device.isObject())
    {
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
    }

    if (const auto ui = v.getProperty ("ui", {}); ui.isObject())
    {
        auto& u = a.ui;
        u.themeMode    = ui.getProperty ("theme", u.themeMode).toString();
        u.accent       = ui.getProperty ("accent", u.accent).toString();
        u.customAccent = ui.getProperty ("customAccent", u.customAccent).toString();
        u.workspace    = ui.getProperty ("workspace", u.workspace).toString();
        u.uiScale      = (double) ui.getProperty ("uiScale", u.uiScale);
        u.windowState  = ui.getProperty ("windowState", u.windowState).toString();
        if (! juce::StringArray { "mixer", "voice", "soundboard", "graph" }.contains (u.workspace))
            u.workspace = "mixer";
        if (auto* arr = ui.getProperty ("toolbar", {}).getArray())
            for (const auto& t : *arr)
                u.toolbar.add (t.toString());
        if (! (u.uiScale >= 0.75 && u.uiScale <= 2.0))
            u.uiScale = 1.0;
    }
    return a;
}

AppSettings SettingsStore::load() const
{
    const auto loaded = makeFile().load();
    return loaded.valid ? fromVar (loaded.data) : AppSettings {};
}

bool SettingsStore::save (const AppSettings& settings) const
{
    return makeFile().save (toVar (settings));
}

bool SettingsStore::saveDeviceSettings (const DeviceSettings& settings) const
{
    auto all = load();
    all.device = settings;
    return save (all);
}

bool SettingsStore::saveUiSettings (const UiSettings& settings) const
{
    auto all = load();
    all.ui = settings;
    return save (all);
}

} // namespace vc
