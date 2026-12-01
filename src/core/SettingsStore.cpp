#include "SettingsStore.h"

#include <cmath>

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
        // v3 -> v4: the "eq" workspace became the Voice view.
        { 3, [] (juce::DynamicObject& o)
          {
              if (auto* ui = o.getProperty ("ui").getDynamicObject())
                  if (ui->getProperty ("workspace").toString() == "eq")
                      ui->setProperty ("workspace", "voice");
          } },
        // v4 -> v5: preference vs actual. Old files stored whatever opened last
        // (a sticky fallback mode and rate), so the preference restarts at Auto.
        { 4, [] (juce::DynamicObject& o)
          {
              if (auto* device = o.getProperty ("device").getDynamicObject())
              {
                  device->removeProperty ("type");
                  device->setProperty ("mode", juce::String (DeviceSettings::autoMode));
                  device->setProperty ("sampleRate", 0.0);
              }
          } },
        // v5 -> v6: optional monitor output, off by default (fromVar fills the defaults).
        { 5, [] (juce::DynamicObject&) {} },
        // v6 -> v7: global hotkeys, none bound by default (fromVar fills the defaults).
        { 6, [] (juce::DynamicObject&) {} },
    };
    return VersionedJsonFile (file, schemaVersion, std::move (migrations));
}

juce::var SettingsStore::toVar (const AppSettings& a)
{
    const auto& s = a.device;
    auto* device = new juce::DynamicObject();
    device->setProperty ("mode", s.mode);
    device->setProperty ("input", s.inputDevice);
    device->setProperty ("output", s.outputDevice);
    device->setProperty ("sampleRate", s.sampleRate);
    device->setProperty ("maxAutoRate", s.maxAutoRate);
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
    ui->setProperty ("closeToTray", a.ui.closeToTray);
    ui->setProperty ("trayHintShown", a.ui.trayHintShown);
    ui->setProperty ("style", a.ui.style);

    const auto& l = a.lastOpened;
    auto* last = new juce::DynamicObject();
    last->setProperty ("note", "informational only: what opened last time, never used as a preference");
    last->setProperty ("mode", l.mode);
    last->setProperty ("input", l.inputDevice);
    last->setProperty ("output", l.outputDevice);
    last->setProperty ("sampleRate", l.sampleRate);
    last->setProperty ("bufferSize", l.bufferSize);
    last->setProperty ("fallback", l.fallback);
    last->setProperty ("reason", l.reason);
    last->setProperty ("time", l.time);

    auto* monitor = new juce::DynamicObject();
    monitor->setProperty ("enabled", a.monitor.enabled);
    monitor->setProperty ("device", a.monitor.device);
    monitor->setProperty ("levelDb", a.monitor.levelDb);

    auto* hk = new juce::DynamicObject();
    hk->setProperty ("enabled", a.hotkeys.enabled);
    juce::Array<juce::var> bindings;
    for (const auto& b : a.hotkeys.bindings)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("action", juce::String (b.action));
        if (! b.target.empty())
            o->setProperty ("target", juce::String (b.target));
        o->setProperty ("keys", juce::String (hotkeys::toString (b.chord)));
        o->setProperty ("passThrough", b.passThrough);
        bindings.add (juce::var (o));
    }
    hk->setProperty ("bindings", bindings);

    auto* root = new juce::DynamicObject();
    root->setProperty ("schemaVersion", schemaVersion);
    root->setProperty ("monitor", juce::var (monitor));
    root->setProperty ("hotkeys", juce::var (hk));
    root->setProperty ("device", juce::var (device));
    root->setProperty ("lastOpened", juce::var (last));
    root->setProperty ("ui", juce::var (ui));
    return juce::var (root);
}

AppSettings SettingsStore::fromVar (const juce::var& v)
{
    AppSettings a;
    auto& s = a.device;

    if (const auto device = v.getProperty ("device", {}); device.isObject())
    {
        s.mode           = device.getProperty ("mode", s.mode).toString();
        s.inputDevice    = device.getProperty ("input", s.inputDevice).toString();
        s.outputDevice   = device.getProperty ("output", s.outputDevice).toString();
        s.sampleRate     = (double) device.getProperty ("sampleRate", s.sampleRate);
        s.maxAutoRate    = (double) device.getProperty ("maxAutoRate", s.maxAutoRate);
        s.bufferSize     = (int) device.getProperty ("bufferSize", s.bufferSize);
        s.autoBufferSize = (bool) device.getProperty ("autoBufferSize", s.autoBufferSize);
        s.muted          = (bool) device.getProperty ("muted", s.muted);

        if (s.mode.isEmpty())
            s.mode = DeviceSettings::autoMode;
        if (! (s.sampleRate >= 0.0 && s.sampleRate <= 768000.0))
            s.sampleRate = 0.0;
        if (s.maxAutoRate != 48000.0 && s.maxAutoRate != 96000.0 && s.maxAutoRate != 192000.0)
            s.maxAutoRate = 96000.0;
        if (s.bufferSize < 0 || s.bufferSize > 8192)
            s.bufferSize = 0;
    }

    if (const auto m = v.getProperty ("monitor", {}); m.isObject())
    {
        a.monitor.enabled = (bool) m.getProperty ("enabled", false);
        a.monitor.device = m.getProperty ("device", {}).toString().substring (0, 256);
        const double db = (double) m.getProperty ("levelDb", -6.0);
        a.monitor.levelDb = std::isfinite (db) ? (float) juce::jlimit (-60.0, 6.0, db) : -6.0f;
    }

    if (const auto hk = v.getProperty ("hotkeys", {}); hk.isObject())
    {
        a.hotkeys.enabled = (bool) hk.getProperty ("enabled", true);
        if (const auto* arr = hk.getProperty ("bindings", {}).getArray())
            for (const auto& item : *arr)
            {
                if (! item.isObject() || item.isArray() || (int) a.hotkeys.bindings.size() >= hotkeys::Settings::maxBindings)
                    continue;
                hotkeys::Binding b;
                b.action = item.getProperty ("action", {}).toString().substring (0, 64).toStdString();
                b.target = item.getProperty ("target", {}).toString().substring (0, 128).toStdString();
                // Unknown key text (hand-edited / newer version): kept as "no key set".
                b.chord = hotkeys::parse (item.getProperty ("keys", {}).toString().substring (0, 64).toStdString())
                              .value_or (hotkeys::KeyChord {});
                const auto* info = hotkeys::findAction (b.action);
                b.passThrough = (bool) item.getProperty ("passThrough", info != nullptr && info->defaultPassThrough);
                if (! b.action.empty())
                    a.hotkeys.bindings.push_back (std::move (b));
            }
    }

    if (const auto last = v.getProperty ("lastOpened", {}); last.isObject())
    {
        auto& l = a.lastOpened;
        l.mode         = last.getProperty ("mode", {}).toString();
        l.inputDevice  = last.getProperty ("input", {}).toString();
        l.outputDevice = last.getProperty ("output", {}).toString();
        l.sampleRate   = (double) last.getProperty ("sampleRate", 0.0);
        l.bufferSize   = (int) last.getProperty ("bufferSize", 0);
        l.fallback     = (bool) last.getProperty ("fallback", false);
        l.reason       = last.getProperty ("reason", {}).toString();
        l.time         = last.getProperty ("time", {}).toString();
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
        u.closeToTray  = (bool) ui.getProperty ("closeToTray", u.closeToTray);
        u.trayHintShown = (bool) ui.getProperty ("trayHintShown", u.trayHintShown);
        u.style        = (int) ui.getProperty ("style", 0);
        if (u.style < 1)
        {
            // v0.6 restyle: the old default accent (blue) becomes the new default (studio red), once.
            if (u.accent == "blue")
                u.accent = "red";
            u.style = 1;
        }
        if (! juce::StringArray { "mixer", "soundboard", "graph" }.contains (u.workspace))
            u.workspace = "mixer";   // the Voice workspace is gone (v0.6)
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

bool SettingsStore::saveLastOpened (const LastOpened& lastOpened) const
{
    auto all = load();
    all.lastOpened = lastOpened;
    return save (all);
}

bool SettingsStore::saveMonitorSettings (const MonitorSettings& settings) const
{
    auto all = load();
    all.monitor = settings;
    return save (all);
}

bool SettingsStore::saveHotkeySettings (const hotkeys::Settings& settings) const
{
    auto all = load();
    all.hotkeys = settings;
    return save (all);
}

bool SettingsStore::saveUiSettings (const UiSettings& settings) const
{
    auto all = load();
    all.ui = settings;
    return save (all);
}

} // namespace vc
