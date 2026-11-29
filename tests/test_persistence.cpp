// Schema versions + migrations for persisted JSON, and theme token rules.

#include "TestHarness.h"

#include "core/SettingsStore.h"
#include "core/VersionedJson.h"
#include "graph/GraphPersistence.h"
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
    CHECK (s.device.deviceType == "Windows Audio (Low Latency Mode)");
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

    auto ui = s.ui;
    ui.windowState = "100 100 1180 760";
    CHECK (store.saveUiSettings (ui));
    CHECK (t.file.getSiblingFile ("settings.json.v2.bak").existsAsFile());
    CHECK (store.load().ui.windowState == "100 100 1180 760");
}

TEST (settings_v2_round_trip_and_sanitising)
{
    juce::TemporaryFile tmp (".json");
    SettingsStore store (tmp.getFile());
    AppSettings a;
    a.device.deviceType = "Windows Audio";
    a.device.bufferSize = 256;
    a.ui.themeMode = "high_contrast";
    a.ui.accent = "custom";
    a.ui.customAccent = "#FF00AA";
    a.ui.workspace = "soundboard";
    a.ui.toolbar = juce::StringArray { "bypass", "mute", "latency" };
    a.ui.uiScale = 1.25;
    a.ui.windowState = "fs 0 0 1920 1080";
    CHECK (store.save (a));
    CHECK (store.load() == a);

    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":3,"ui":{"uiScale":99,"workspace":"bogus"}})"));
    CHECK_NEAR (store.load().ui.uiScale, 1.0, 0.0);
    CHECK (store.load().ui.workspace == "mixer");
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
    auto g = buildStageOneGraph();
    g.findNode (chain::inEq)->params = { { "p1_on", 1 }, { "p1_gain", -4 } };
    g.findNode (chain::outEq)->bypassed = true;
    g.findNode (chain::mixer)->params = { { "master_db", -3 } };
    CHECK (GraphPersistence::save (tmp.getFile(), g));

    const auto loaded = GraphPersistence::loadStageOne (tmp.getFile());
    CHECK (loaded == g);

    // An older file that lacks some nodes and has an unknown one still loads.
    CHECK (tmp.getFile().replaceWithText (R"({"schemaVersion":1,
        "nodes":[{"id":"in_eq","type":"eq","params":{"hpf_on":1}},
                 {"id":"ghost","type":"eq","params":{}},
                 {"id":"limiter","type":"mixer","params":{"mic_db":-9}}],
        "connections":[]})"));
    const auto merged = GraphPersistence::loadStageOne (tmp.getFile());
    CHECK (merged.findNode ("ghost") == nullptr);
    CHECK_NEAR (merged.findNode (chain::inEq)->params.at ("hpf_on"), 1.0, 0.0);
    CHECK (merged.findNode (chain::limiter)->params.empty()); // type mismatch ignored
    CHECK (merged.connections == buildStageOneGraph().connections);

    // Corrupt / missing -> defaults.
    CHECK (tmp.getFile().replaceWithText ("nope"));
    CHECK (GraphPersistence::loadStageOne (tmp.getFile()) == buildStageOneGraph());
}

TEST (graph_v1_file_from_phase2_loads)
{
    TempCopy t ("graph_v1.json", "graph.json");
    const auto g = GraphPersistence::loadStageOne (t.file);
    CHECK_NEAR (g.findNode (chain::inEq)->params.at ("p2_gain"), 3.5, 1e-6);
    CHECK_NEAR (g.findNode (chain::inEq)->params.at ("hpf_on"), 1.0, 0.0);
    CHECK (g.findNode (chain::outEq)->bypassed);
    CHECK_NEAR (g.findNode (chain::mixer)->params.at ("mic_db"), -2.0, 1e-6);

    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (g).empty());
}

TEST (live_parameter_edits_survive_save_and_reload)
{
    // The app path: UI edits node atomics -> snapshotGraph -> save -> next launch loads.
    juce::TemporaryFile tmp (".json");
    {
        GraphRuntime rt;
        rt.prepare (48000.0, 128);
        CHECK (rt.setGraph (buildStageOneGraph()).empty());
        auto eq = rt.getNode (chain::inEq);
        CHECK (eq != nullptr);
        CHECK (eq->setParameter ("p2_on", 1.0f));
        CHECK (eq->setParameter ("p2_gain", 5.5f));
        CHECK (eq->setParameter ("p2_freq", 2500.0f));
        rt.getNode (chain::outEq)->setBypassed (true);
        rt.getNode (chain::mixer)->setParameter ("sb_db", -6.0f);
        CHECK (GraphPersistence::save (tmp.getFile(), rt.snapshotGraph()));
    }
    GraphRuntime rt;
    rt.prepare (48000.0, 128);
    CHECK (rt.setGraph (GraphPersistence::loadStageOne (tmp.getFile())).empty());
    CHECK_NEAR (rt.getNode (chain::inEq)->getParameter ("p2_on"), 1.0, 0.0);
    CHECK_NEAR (rt.getNode (chain::inEq)->getParameter ("p2_gain"), 5.5, 1e-6);
    CHECK_NEAR (rt.getNode (chain::inEq)->getParameter ("p2_freq"), 2500.0, 1e-3);
    CHECK (rt.getNode (chain::outEq)->isBypassed());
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
    const auto d = makeTokens (Mode::dark, "blue");
    CHECK_EQ (d.colours.window, 0xFF17181Cu);
    CHECK_EQ (d.colours.panel, 0xFF1F2127u);
    CHECK_EQ (d.colours.raised, 0xFF272A31u);
    CHECK_EQ (d.colours.hover, 0xFF30343Cu);
    CHECK_EQ (d.colours.divider, 0xFF343842u);
    CHECK_EQ (d.colours.text, 0xFFE8EAEFu);
    CHECK_EQ (d.colours.textSecondary, 0xFF9AA0ACu);
    CHECK_EQ (d.colours.accent, 0xFF5B8CFFu);
    CHECK_EQ (d.colours.success, 0xFF3DD68Cu);
    CHECK_EQ (d.colours.warning, 0xFFF5B73Bu);
    CHECK_EQ (d.colours.danger, 0xFFFF5D5Du);
    CHECK_NEAR (d.metrics.radiusControl, 6.0, 0.0);
    CHECK_NEAR (d.metrics.radiusCard, 10.0, 0.0);

    Argb x = 0;
    CHECK (parseHex ("#5b8cff", x) && x == 0xFF5B8CFFu);
    CHECK (toHex (x) == "#5B8CFF");
    CHECK (! parseHex ("#12345", x));
    CHECK (! parseHex ("zzzzzz", x));
    CHECK (modeFromId ("high_contrast") == Mode::highContrast);
    CHECK (modeFromId ("bogus") == Mode::dark);
    CHECK (makeTokens (Mode::dark, "nonexistent").accentId == "blue");
}
