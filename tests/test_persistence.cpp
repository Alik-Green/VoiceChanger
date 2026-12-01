// Schema versions + migrations for persisted JSON, and theme token rules.

#include "TestHarness.h"

#include "core/SettingsStore.h"
#include "core/VersionedJson.h"
#include "graph/GraphPersistence.h"
#include "graph/VoiceChain.h"
#include "graph/GraphRuntime.h"
#include "ui/theme/ThemeTokens.h"

using namespace vc;

namespace {
juce::File fixture (const char* name)
{
    return juce::File (VC_TEST_FIXTURES_DIR).getChildFile (name);
}

/** Copies a fixture into a fresh temp dir so tests never modify the original. */
struct TempCopy
{
    juce::TemporaryFile dir;
    juce::File file;
    explicit TempCopy (const char* name, const char* as)
    {
        dir.getFile().createDirectory();
        file = dir.getFile().getChildFile (as);
        fixture (name).copyFileTo (file);
    }
    ~TempCopy() { dir.getFile().deleteRecursively(); }
};
} // namespace

TEST (settings_v1_file_from_phase1_migrates_to_current)
{
    TempCopy t ("settings_v1.json", "settings.json");
    CHECK (t.file.existsAsFile());
    SettingsStore store (t.file);

    const auto loaded = store.makeFile().load();
    CHECK (loaded.valid);
    CHECK (loaded.migrated);
    CHECK_EQ (loaded.fileVersion, 1);
    CHECK_EQ (VersionedJsonFile::readVersion (loaded.data), SettingsStore::schemaVersion);

    const auto s = store.load();
    CHECK (s.device.isAutoMode());                 // v4 -> v5: preference restarts at Auto
    CHECK (s.device.isAutoRate());
    CHECK (s.device.inputDevice == juce::String::fromUTF8 ("Microphone (Röde NT-USB)"));
    CHECK (s.device.outputDevice == "CABLE Input (VB-Audio Virtual Cable)");
    CHECK_EQ (s.device.bufferSize, 128);
    CHECK (! s.device.autoBufferSize);
    CHECK (s.device.muted);
    CHECK (s.ui == UiSettings {}); // defaults added by the migration

    // First save upgrades the file and keeps a one-time backup of the v1 file.
    auto ui = s.ui;
    ui.themeMode = "light";
    CHECK (store.saveUiSettings (ui));
    const auto backup = t.file.getSiblingFile ("settings.json.v1.bak");
    CHECK (backup.existsAsFile());
    CHECK (backup.loadFileAsString() == fixture ("settings_v1.json").loadFileAsString());

    juce::var raw;
    CHECK (juce::JSON::parse (t.file.loadFileAsString(), raw).wasOk());
    CHECK_EQ ((int) raw.getProperty ("schemaVersion", 0), SettingsStore::schemaVersion);
    CHECK (! raw.hasProperty ("version"));
    const auto again = store.load();
    CHECK (again.ui.themeMode == "light");
    CHECK (again.device == s.device); // the device section survived a UI-only save
}

TEST (settings_v2_file_from_phase3_migrates_to_current)
{
    // Written by the v0.1.0-alpha.2 code (schema 2) - never regenerate.
    TempCopy t ("settings_v2.json", "settings.json");
    SettingsStore store (t.file);
    const auto loaded = store.makeFile().load();
    CHECK (loaded.valid && loaded.migrated);
    CHECK_EQ (loaded.fileVersion, 2);

    const auto s = store.load();
    CHECK (s.ui.workspace == "mixer");          // renamed by the v2 -> v3 migration
    CHECK (s.ui.accent == "teal");
    CHECK (s.ui.windowState.isEmpty());
    CHECK (s.ui.toolbar.contains ("latency"));
    CHECK (s.device.inputDevice == "Microphone (Realtek(R) Audio)");
    CHECK (s.device.muted);
    CHECK (s.device.isAutoMode());

    auto ui = s.ui;
    ui.windowState = "100 100 1180 760";
    CHECK (store.saveUiSettings (ui));
    CHECK (t.file.getSiblingFile ("settings.json.v2.bak").existsAsFile());
    CHECK (store.load().ui.windowState == "100 100 1180 760");
}

TEST (settings_v3_file_from_alpha4_resets_the_mode_preference_to_auto)
{
    // v3 layout as written by v0.1.0-alpha.3/.4 (plain shared, EQ workspace).
    TempCopy t ("settings_v3.json", "settings.json");
    SettingsStore store (t.file);
    const auto loaded = store.makeFile().load();
    CHECK (loaded.valid && loaded.migrated);
    CHECK_EQ (loaded.fileVersion, 3);

    const auto s = store.load();
    CHECK (s.device.isAutoMode());                // the stored plain-shared mode was a sticky fallback
    CHECK (s.device.isAutoRate());
    CHECK_NEAR (s.device.maxAutoRate, 96000.0, 0.0);
    CHECK (s.device.inputDevice == "Headset Microphone (CORSAIR HS80 RGB Wireless Gaming Headset)");
    CHECK (s.device.outputDevice.startsWith ("SteelSeries Sonar - Gaming"));
    CHECK (s.ui.workspace == "mixer");            // EQ view -> Voice (v3 migration) -> gone in v0.6: Mixer
    CHECK (s.ui.windowState == "220 120 1280 800");
    CHECK (! s.device.muted);

    CHECK (store.saveDeviceSettings (s.device));
    CHECK (t.file.getSiblingFile ("settings.json.v3.bak").existsAsFile());
    CHECK (store.load() == s);

    // An explicit mode the user picks is kept.
    auto d = s.device;
    d.mode = "Windows Audio";
    d.sampleRate = 44100.0;
    CHECK (store.saveDeviceSettings (d));
    CHECK (store.load().device.mode == "Windows Audio");
    CHECK_NEAR (store.load().device.sampleRate, 44100.0, 0.0);
}

TEST (settings_v2_round_trip_and_sanitising)
{
    juce::TemporaryFile tmp (".json");
    SettingsStore store (tmp.getFile());
    AppSettings a;
    a.device.mode = "Windows Audio";
    a.device.bufferSize = 256;
    a.device.maxAutoRate = 192000.0;
    a.lastOpened = { "Windows Audio", "Mic", "Out", "12:00", 48000.0, 960, true, "Low Latency Mode failed" };
    a.ui.themeMode = "high_contrast";
    a.ui.accent = "custom";
    a.ui.customAccent = "#FF00AA";
    a.ui.workspace = "soundboard";
    a.ui.toolbar = juce::StringArray { "bypass", "mute", "latency" };
    a.ui.uiScale = 1.25;
    a.ui.windowState = "fs 0 0 1920 1080";
    a.monitor = { true, "Headphones (USB)", -12.0f };
    CHECK (store.save (a));
    CHECK (store.load() == a);
    CHECK (store.saveMonitorSettings ({ false, "Speakers", 3.0f }));
    CHECK (store.load().monitor == (MonitorSettings { false, "Speakers", 3.0f }));
    CHECK (store.load().ui == a.ui);

    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":5,"device":{"maxAutoRate":12345,"sampleRate":-3,"mode":""},"ui":{"uiScale":99,"workspace":"bogus"}})"));
    CHECK_NEAR (store.load().ui.uiScale, 1.0, 0.0);
    CHECK_NEAR (store.load().device.maxAutoRate, 96000.0, 0.0);
    CHECK (store.load().device.isAutoRate());
    CHECK (store.load().device.isAutoMode());
    CHECK (store.load().ui.workspace == "mixer");
    CHECK (! store.load().monitor.enabled);   // v5 file: monitoring off

    // v0.6 restyle: a file without "style" moves the old default accent (blue) to studio red once.
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":7,"ui":{"accent":"blue"}})"));
    CHECK (store.load().ui.accent == "red" && store.load().ui.style == 1);
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":7,"ui":{"accent":"blue","style":1}})"));
    CHECK (store.load().ui.accent == "blue");
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":7,"ui":{"accent":"teal","workspace":"voice"}})"));
    CHECK (store.load().ui.accent == "teal" && store.load().ui.workspace == "mixer");

    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":6,"monitor":{"enabled":true,"levelDb":1e9,"device":7}})"));
    CHECK (store.load().monitor.enabled);
    CHECK_NEAR (store.load().monitor.levelDb, 6.0f, 0.0f);
    CHECK (store.load().monitor.device == "7");
    CHECK (store.load().hotkeys.enabled && store.load().hotkeys.bindings.empty());   // v6 file: no hotkeys

    // v7 global hotkeys: keys stored as text, round trip and sanitising.
    hotkeys::Settings hk;
    hk.enabled = false;
    hk.bindings = { { "mute", "", { hotkeys::ctrl | hotkeys::shift, hotkeys::vk::f9 }, false },
                    { "push_to_talk", "", { 0, hotkeys::vk::xbutton1 }, true },
                    { "voice", "user-3", {}, false } };
    CHECK (store.saveHotkeySettings (hk));
    CHECK (store.load().hotkeys == hk);
    CHECK (store.load().monitor.device == "7");   // the other sections are kept
    CHECK (tmp.getFile().loadFileAsString().contains ("\"keys\": \"Ctrl+Shift+F9\""));

    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":7,"hotkeys":{"bindings":[
        {"action":"push_to_mute","keys":"mouse 5"},
        {"action":"mute","keys":"Ctrl+Banana","passThrough":true},
        {"action":"","keys":"F9"}, 7, [1], {"action":"future_thing","keys":"Ctrl+F2"}]}})"));
    const auto loaded = store.load().hotkeys;
    CHECK (loaded.enabled);
    CHECK_EQ ((int) loaded.bindings.size(), 3);
    if (loaded.bindings.size() == 3)
    {
        CHECK (loaded.bindings[0].chord == (hotkeys::KeyChord { 0, hotkeys::vk::xbutton2 }));
        CHECK (loaded.bindings[0].passThrough);              // the action's default
        CHECK (loaded.bindings[1].chord.isEmpty() && loaded.bindings[1].passThrough);
        CHECK (loaded.bindings[2].action == "future_thing");   // kept; the rules disable it
    }
    juce::String big = R"({"schemaVersion":7,"hotkeys":{"bindings":[)";
    for (int i = 0; i < 100; ++i)
        big << (i > 0 ? "," : "") << R"({"action":"mute","keys":"Ctrl+F)" << (1 + i % 12) << "\"}";
    CHECK (tmp.getFile().replaceWithText (big + "]}}"));
    CHECK_EQ ((int) store.load().hotkeys.bindings.size(), hotkeys::Settings::maxBindings);
}

TEST (versioned_json_runs_migration_chain_and_handles_newer_files)
{
    juce::TemporaryFile tmp (".json");
    std::vector<Migration> m {
        { 1, [] (juce::DynamicObject& o) { o.setProperty ("b", (int) o.getProperty ("a") * 2); } },
        { 2, [] (juce::DynamicObject& o) { o.setProperty ("c", (int) o.getProperty ("b") + 1); o.removeProperty ("a"); } },
    };
    VersionedJsonFile f (tmp.getFile(), 3, m);

    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":1,"a":5})"));
    auto r = f.load();
    CHECK (r.valid && r.migrated);
    CHECK_EQ ((int) r.data.getProperty ("b", 0), 10);
    CHECK_EQ ((int) r.data.getProperty ("c", 0), 11);
    CHECK (! r.data.hasProperty ("a"));
    CHECK_EQ ((int) r.data.getProperty ("schemaVersion", 0), 3);

    // Missing migration step -> invalid, not a crash.
    VersionedJsonFile gap (tmp.getFile(), 4, m);
    CHECK (! gap.load().valid);

    // Newer file: loaded best-effort, flagged, backed up before overwrite.
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":9,"c":1,"future":true})"));
    r = f.load();
    CHECK (r.valid && r.newerThanApp && ! r.migrated);
    CHECK (f.save (r.data));
    CHECK (tmp.getFile().getSiblingFile (tmp.getFile().getFileName() + ".v9.bak").existsAsFile());
    tmp.getFile().getSiblingFile (tmp.getFile().getFileName() + ".v9.bak").deleteFile();

    // Garbage and missing files.
    CHECK (tmp.getFile().replaceWithText ("[1,2"));
    CHECK (! f.load().valid);
    tmp.getFile().deleteFile();
    CHECK (! f.load().exists);
}

TEST (graph_file_round_trips_and_merges_into_current_chain)
{
    juce::TemporaryFile tmp (".json");
    NodeSpec eq { "eq_1", "eq", { { "p1_on", 1 }, { "p1_gain", -4 } } };
    NodeSpec eq2 { "eq_2", "eq", {} };
    eq2.bypassed = true;
    auto g = voice::buildGraph ({ eq, eq2 });
    g.findNode (chain::mixer)->params = { { "master_db", -3 } };
    CHECK (GraphPersistence::save (tmp.getFile(), g));

    const auto loaded = GraphPersistence::loadStageOne (tmp.getFile());
    CHECK (loaded == g);
    CHECK_EQ (voice::effects (loaded).size(), (size_t) 2);

    // Unknown effect types are dropped; fixed nodes with the wrong type keep defaults.
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":2,
        "nodes":[{"id":"mic","type":"input"},{"id":"ghost_1","type":"ghost"},{"id":"eq_1","type":"eq","params":{"hpf_on":1}},
                 {"id":"mixer","type":"mixer"},{"id":"limiter","type":"mixer","params":{"mic_db":-9}}],
        "connections":[{"from":"mic:out0","to":"ghost_1:in0"},{"from":"ghost_1:out0","to":"eq_1:in0"},
                       {"from":"eq_1:out0","to":"mixer:in0"}]})"));
    const auto merged = GraphPersistence::loadStageOne (tmp.getFile());
    CHECK (merged.findNode ("ghost_1") == nullptr);
    CHECK_NEAR (merged.findNode ("eq_1")->params.at ("hpf_on"), 1.0, 0.0);
    CHECK (merged.findNode (chain::limiter)->params.empty());

    // Corrupt / missing -> defaults (an empty voice).
    CHECK (tmp.getFile().replaceWithText ("nope"));
    CHECK (GraphPersistence::loadStageOne (tmp.getFile()) == buildStageOneGraph());
    CHECK (voice::effects (buildStageOneGraph()).empty());
}

TEST (graph_v1_file_from_phase2_migrates_eq_into_voice_effects)
{
    // Written by the Phase 2 code (fixed in_eq/out_eq nodes) - never regenerate.
    TempCopy t ("graph_v1.json", "graph.json");
    const auto g = GraphPersistence::loadStageOne (t.file);
    const auto fx = voice::effects (g);
    CHECK_EQ (fx.size(), (size_t) 1);                  // in_eq had bands on; out_eq was flat -> dropped
    CHECK (fx[0].id == "eq_1" && fx[0].type == "eq");
    CHECK_NEAR (fx[0].params.at ("p2_gain"), 3.5, 1e-6);
    CHECK_NEAR (fx[0].params.at ("hpf_on"), 1.0, 0.0);
    CHECK (g.findNode ("in_eq") == nullptr && g.findNode ("out_eq") == nullptr);
    CHECK_NEAR (g.findNode (chain::mixer)->params.at ("mic_db"), -2.0, 1e-6);

    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (g).empty());
    CHECK_EQ (rt.getLatencySamples(), 0);

    // Saving upgrades the file once, keeping a backup of the v1 file.
    CHECK (GraphPersistence::save (t.file, g));
    CHECK (t.file.getSiblingFile ("graph.json.v1.bak").existsAsFile());
    juce::var raw;
    CHECK (juce::JSON::parse (t.file.loadFileAsString(), raw).wasOk());
    CHECK_EQ ((int) raw.getProperty ("schemaVersion", 0), NodeGraph::schemaVersion);
    CHECK (GraphPersistence::loadStageOne (t.file) == g);
}

TEST (voice_effects_add_remove_reorder_preserve_state_and_zero_latency)
{
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    std::vector<NodeSpec> fx { { "eq_1", "eq", { { "p1_on", 1 } } } };
    fx.push_back ({ voice::newEffectId (fx, "eq"), "eq", {} });
    CHECK (fx[1].id == "eq_2");
    CHECK (rt.setGraph (voice::buildGraph (fx)).empty());
    const auto first = rt.getNode ("eq_1");
    CHECK (first != nullptr);
    CHECK (first->setParameter ("p1_gain", 6.0f));

    // Reorder: the existing instance (and its live parameters) is kept.
    auto snap = voice::effects (rt.snapshotGraph());
    std::swap (snap[0], snap[1]);
    CHECK (rt.setGraph (voice::buildGraph (snap)).empty());
    CHECK (rt.getNode ("eq_1") == first);
    CHECK_NEAR (rt.getNode ("eq_1")->getParameter ("p1_gain"), 6.0, 1e-6);
    CHECK (voice::effects (rt.getGraph())[0].id == "eq_2");
    CHECK_EQ (rt.getLatencySamples(), 0);   // EQ is minimum-phase IIR: Tier A

    // Remove.
    snap.erase (snap.begin());
    CHECK (rt.setGraph (voice::buildGraph (snap)).empty());
    CHECK (rt.getNode ("eq_2") == nullptr);
    CHECK_EQ (voice::effects (rt.getGraph()).size(), (size_t) 1);

    // The Equalizer is in the effect catalogue (and usable in graphs).
    const auto* info = builtinNodeRegistry().find ("eq");
    CHECK (info != nullptr && voice::isCatalogueType (*info) && info->available);
}

TEST (live_parameter_edits_survive_save_and_reload)
{
    // The app path: UI edits node atomics -> snapshotGraph -> save -> next launch loads.
    juce::TemporaryFile tmp (".json");
    {
        GraphRuntime rt;
        rt.prepare (48000.0, 128);
        CHECK (rt.setGraph (voice::buildGraph ({ { "eq_1", "eq", {} } })).empty());
        auto eq = rt.getNode ("eq_1");
        CHECK (eq != nullptr);
        CHECK (eq->setParameter ("p2_on", 1.0f));
        CHECK (eq->setParameter ("p2_gain", 5.5f));
        CHECK (eq->setParameter ("p2_freq", 2500.0f));
        eq->setBypassed (true);
        rt.getNode (chain::mixer)->setParameter ("sb_db", -6.0f);
        CHECK (GraphPersistence::save (tmp.getFile(), rt.snapshotGraph()));
    }
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (GraphPersistence::loadStageOne (tmp.getFile())).empty());
    CHECK_NEAR (rt.getNode ("eq_1")->getParameter ("p2_on"), 1.0, 0.0);
    CHECK_NEAR (rt.getNode ("eq_1")->getParameter ("p2_gain"), 5.5, 1e-6);
    CHECK_NEAR (rt.getNode ("eq_1")->getParameter ("p2_freq"), 2500.0, 1e-3);
    CHECK (rt.getNode ("eq_1")->isBypassed());
    CHECK_NEAR (rt.getNode (chain::mixer)->getParameter ("sb_db"), -6.0, 1e-6);
    CHECK_NEAR (rt.getNode (chain::mixer)->getParameter ("mic_db"), 0.0, 0.0);   // untouched = default
}

TEST (theme_tokens_meet_contrast_rules)
{
    using namespace vc::theme;
    for (auto mode : { Mode::dark, Mode::light, Mode::highContrast })
    {
        for (const auto& accent : accentPresets())
        {
            const auto t = makeTokens (mode, accent.id);
            // WCAG 2.x AA: 4.5:1 for normal text (7:1 = AAA in high contrast),
            // 3:1 for non-text UI parts (accent fills, focus rings, meters).
            const double minText = mode == Mode::highContrast ? 7.0 : 4.5;
            const auto& c = t.colours;
            for (auto surface : { c.window, c.panel, c.raised })
            {
                CHECK (contrastRatio (c.text, surface) >= minText);
                CHECK (contrastRatio (c.textSecondary, surface) >= minText);
                // Status colours are used as text (tier chip, dropouts, banners).
                CHECK (contrastRatio (c.success, surface) >= 4.5);
                CHECK (contrastRatio (c.warning, surface) >= 4.5);
                CHECK (contrastRatio (c.danger, surface) >= 4.5);
                CHECK (contrastRatio (c.accent, surface) >= 3.0);
                CHECK (contrastRatio (c.focusRing, surface) >= 3.0);
            }
            CHECK (contrastRatio (c.accent, c.panel) >= (mode == Mode::highContrast ? 7.0 : 3.0));
            // Text on accent-filled buttons is normal-size bold text: AA 4.5:1.
            CHECK (contrastRatio (c.accentText, c.accent) >= 4.5);
            CHECK (contrastRatio (readableOn (c.warning), c.warning) >= 4.5);   // Bypass chip
            CHECK (contrastRatio (readableOn (c.danger), c.danger) >= 4.5);     // Mute chip
            CHECK (t.accentId == accent.id);
        }
        // A custom accent that matches the background is nudged until visible.
        const auto bg = makeTokens (mode, "blue").colours.panel;
        const auto c = makeTokens (mode, "custom", bg);
        CHECK (c.accentId == "custom");
        CHECK (contrastRatio (c.colours.accent, c.colours.panel) >= 2.5);
        // Text on ANY custom accent stays AA-readable.
        for (Argb probe = 0xFF000000u; probe < 0xFFFFFFFFu - 0x0F0F0Fu; probe += 0x0F0F0Fu + 0x10305u)
            CHECK (contrastRatio (readableOn (probe | 0xFF000000u), probe | 0xFF000000u) >= 4.5);
    }

    // The specified dark palette.
    const auto d = makeTokens (Mode::dark, "red");
    CHECK_EQ (d.colours.window, 0xFF141416u);
    CHECK_EQ (d.colours.panel, 0xFF1C1C1Fu);
    CHECK_EQ (d.colours.raised, 0xFF252529u);
    CHECK_EQ (d.colours.hover, 0xFF2E2E33u);
    CHECK_EQ (d.colours.divider, 0xFF2F2F35u);
    CHECK_EQ (d.colours.text, 0xFFEDEDEFu);
    CHECK_EQ (d.colours.textSecondary, 0xFF9C9CA4u);
    CHECK_EQ (d.colours.accent, 0xFFE5484Du);
    CHECK_EQ (d.colours.success, 0xFF34C759u);
    CHECK_EQ (d.colours.warning, 0xFFF5B800u);
    CHECK_EQ (d.colours.danger, 0xFFFF5A52u);
    CHECK_EQ (makeTokens (Mode::dark, "blue").colours.accent, 0xFF5B8CFFu);
    CHECK_NEAR (d.metrics.radiusControl, 6.0, 0.0);
    CHECK_NEAR (d.metrics.radiusCard, 10.0, 0.0);

    Argb x = 0;
    CHECK (parseHex ("#5b8cff", x) && x == 0xFF5B8CFFu);
    CHECK (toHex (x) == "#5B8CFF");
    CHECK (! parseHex ("#12345", x));
    CHECK (! parseHex ("zzzzzz", x));
    CHECK (modeFromId ("high_contrast") == Mode::highContrast);
    CHECK (modeFromId ("bogus") == Mode::dark);
    CHECK (makeTokens (Mode::dark, "nonexistent").accentId == "red");
    CHECK (nodeHueFor ("Space") == NodeHue::space);
    CHECK (nodeHueFor ("Cleanup") == NodeHue::cleanup);
    CHECK (nodeHueFor ("Internal") == NodeHue::io);
    CHECK (nodeHueFor ("Trigger") == NodeHue::trigger);
    CHECK (nodeHueFor ("Action") == NodeHue::action);
    CHECK (nodeHueFor ("Subgraph") == NodeHue::subgraph);

    // Content colours exist in every mode; track hues stay visible on the panel;
    // scrim/shadow are translucent; layout tokens are on the spacing grid.
    for (auto mode : { Mode::dark, Mode::light, Mode::highContrast })
    {
        const auto t = makeTokens (mode, "blue");
        for (auto c : { t.colours.trackMic, t.colours.trackSoundboard, t.colours.trackOutput })
            CHECK (contrastRatio (c, t.colours.panel) >= 2.0);
        // Node category hues (graph outlines): readable on the panel, all distinct.
        for (size_t i = 0; i < t.colours.nodeHues.size(); ++i)
        {
            CHECK (contrastRatio (t.colours.nodeHues[i], t.colours.panel) >= (mode == Mode::highContrast ? 4.5 : 3.0));
            for (size_t j = 0; j < i; ++j)
                CHECK (t.colours.nodeHues[i] != t.colours.nodeHues[j]);
        }
        CHECK ((t.colours.scrim >> 24) > 0 && (t.colours.scrim >> 24) < 255);
        CHECK ((t.colours.shadow >> 24) > 0 && (t.colours.shadow >> 24) < 255);
        CHECK (t.metrics.trackRowMin <= t.metrics.trackRowMax);
        CHECK (t.metrics.space1 < t.metrics.space2 && t.metrics.space5 < t.metrics.space6);
        CHECK (t.metrics.fontTiny < t.metrics.fontSmall && t.metrics.fontSmall < t.metrics.fontBody);
    }
}
