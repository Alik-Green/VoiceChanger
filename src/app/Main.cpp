// VoiceChanger entry point.
//
//   VoiceChanger.exe              normal GUI app
//   VoiceChanger.exe --version    prints the version and exits
//   VoiceChanger.exe --selftest   offline self-test (no window, no audio device),
//                                 exit code 0 = pass, 1 = fail
//   VoiceChanger.exe --list-device-modes
//                                 lists the audio device types ("Device modes")
//                                 compiled into this build, without opening any device
//   VoiceChanger.exe --engine-selftest
//                                 device-handling scenarios against simulated Windows
//                                 devices (no hardware, real settings untouched), exit 0 = pass
//   VoiceChanger.exe --diagnostics [--json-out <file>]
//                                 read-only device probe + the open plan for the saved
//                                 preference, as text and JSON. No window, NO audio
//                                 stream, writes nothing (except --json-out)
//   VoiceChanger.exe --diagnostics-live
//                                 opens the saved/default devices for ~4 s, then prints
//                                 the device + microphone-health report (no window)
//   VoiceChanger.exe --screenshot <dir>
//                                 renders every workspace/theme offscreen to PNGs
//                                 (UI review; opens no audio device, saves nothing)
//   VoiceChanger.exe --rename-endpoint <id> <name>
//                                 (started elevated by the app) renames the virtual
//                                 cable's recording side, exit 0 = renamed
//   VoiceChanger.exe --help

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "app/AudioEngine.h"
#include "app/ConsoleOutput.h"
#include "app/EngineSelfTest.h"
#include "app/HotkeyBackendPlatform.h"
#include "core/HotkeyBackend.h"
#include "app/PlatformTuning.h"
#include "app/SpeechModel.h"
#include "app/VirtualMic.h"
#include "graph/GraphTemplates.h"
#include "core/SelfTest.h"
#include "graph/GraphRuntime.h"
#include "nodes/ParametricEqNode.h"
#include "ui/MainComponent.h"
#include "ui/panels/SoundboardPanel.h"
#include "ui/panels/EffectInspector.h"
#include "ui/panels/GraphEditor.h"
#include "ui/panels/MixerPanel.h"
#include "graph/GraphMain.h"
#include "graph/VoiceChain.h"
#include "ui/theme/Theme.h"
#include "ui/theme/VcLookAndFeel.h"
#include "version.h"

namespace vc {

class MainWindow final : public juce::DocumentWindow,
                         private juce::ChangeListener
{
public:
    MainWindow (AudioEngine& engine, juce::LookAndFeel& lnf)
        : juce::DocumentWindow (juce::String ("VoiceChanger ") + VC_VERSION_STRING,
                                ui::col (ui::Role::window), juce::DocumentWindow::allButtons)
    {
        setLookAndFeel (&lnf);
        setUsingNativeTitleBar (true);
        content = new ui::MainComponent (engine);
        setContentOwned (content, true);
        setResizable (true, true);
        setResizeLimits (minWidth, minHeight, 8192, 8192);

        // Restore size/position/maximised; fall back to centred if the saved
        // position is off every connected monitor (JUCE constrains it).
        const auto saved = engine.getUiSettings().windowState;
        if (saved.isEmpty() || ! restoreWindowStateFromString (saved))
            centreWithSize (getWidth(), getHeight());
        setVisible (true);
        applyFrameTheme();
        ui::Theme::get().addChangeListener (this);
    }

    ~MainWindow() override
    {
        ui::Theme::get().removeChangeListener (this);
        setLookAndFeel (nullptr);
    }

    void closeButtonPressed() override
    {
        content->setWindowState (getWindowStateAsString());
        // Close = keep running in the system tray (the voice keeps working);
        // Quit is in the tray menu. Off in Settings > General.
        if (onCloseToTray && onCloseToTray())
        {
            setVisible (false);
            return;
        }
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

    /** Returns true if the window was hidden to the tray instead of quitting. */
    std::function<bool()> onCloseToTray;
    ui::MainComponent& getContent() noexcept { return *content; }

    void showAgain()
    {
        if (isMinimised())
            setMinimised (false);
        setVisible (true);
        toFront (true);
    }

    static constexpr int minWidth = 960, minHeight = 620;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { applyFrameTheme(); }

    /** Dark/light native title bar and frame matching the theme (Windows 10 1809+ / 11). */
    void applyFrameTheme()
    {
        if (auto* peer = getPeer())
            platform::applyWindowFrameTheme (peer->getNativeHandle(), ui::Theme::get().mode() != theme::Mode::light,
                                             ui::col (ui::Role::panel).getARGB(), ui::col (ui::Role::text).getARGB(),
                                             ui::col (ui::Role::divider).getARGB());
    }

    ui::MainComponent* content = nullptr;
};

/** The system tray icon: the app keeps running there when the window is
    closed. Click = show the window; right-click = Open / Mute mic / Bypass /
    Quit. */
class TrayIcon final : public juce::SystemTrayIconComponent
{
public:
    TrayIcon (AudioEngine& e, std::function<void()> show, std::function<void()> quitApp)
        : engine (e), onShow (std::move (show)), onQuit (std::move (quitApp))
    {
        const auto image = drawIcon();
        setIconImage (image, image);
        setIconTooltip ("VoiceChanger");
    }

    static juce::Image drawIcon()
    {
        // A microphone in the accent colour on a dark disc (no icon file needed).
        juce::Image img (juce::Image::ARGB, 64, 64, true);
        juce::Graphics g (img);
        g.setColour (juce::Colour (0xFF1B1F2A));
        g.fillEllipse (2.0f, 2.0f, 60.0f, 60.0f);
        g.setColour (juce::Colour (0xFF5B8CFF));
        g.fillRoundedRectangle (24.0f, 12.0f, 16.0f, 26.0f, 8.0f);
        juce::Path arc;
        arc.addCentredArc (32.0f, 30.0f, 14.0f, 14.0f, 0.0f, juce::MathConstants<float>::pi * 0.5f,
                           juce::MathConstants<float>::pi * 1.5f, true);
        g.strokePath (arc, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.fillRect (30.0f, 44.0f, 4.0f, 8.0f);
        g.fillRoundedRectangle (22.0f, 50.0f, 20.0f, 4.0f, 2.0f);
        return img;
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu())
        {
            if (onShow)
                onShow();
            return;
        }
        juce::PopupMenu menu;
        menu.addItem (1, "Open VoiceChanger");
        menu.addSeparator();
        menu.addItem (5, "VoiceChanger on (apps play through it)", true, engine.isRunApps());
        menu.addItem (2, "Mute mic", true, engine.isMuted());
        menu.addItem (3, "Bypass effects", true, engine.isBypassed());
        menu.addSeparator();
        menu.addItem (4, "Quit VoiceChanger");
        // Windows: the tray menu needs the app in the foreground to close properly.
        juce::Process::makeForegroundProcess();
        menu.showMenuAsync (juce::PopupMenu::Options(), [this] (int r)
        {
            if (r == 1 && onShow)
                onShow();
            else if (r == 2)
                engine.setMuted (! engine.isMuted());
            else if (r == 3)
                engine.setBypassed (! engine.isBypassed());
            else if (r == 5)
                engine.setRunApps (! engine.isRunApps());
            else if (r == 4 && onQuit)
                onQuit();
        });
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (onShow)
            onShow();
    }

private:
    AudioEngine& engine;
    std::function<void()> onShow, onQuit;
};

class VoiceChangerApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "VoiceChanger"; }
    const juce::String getApplicationVersion() override { return VC_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        const auto args = getCommandLineParameterArray();

        if (args.contains ("--version") || args.contains ("-v"))
        {
            console::write (std::string ("VoiceChanger ") + VC_VERSION_STRING + "\n");
            finishHeadless (0);
            return;
        }

        if (args.contains ("--help") || args.contains ("-h") || args.contains ("/?"))
        {
            console::write ("VoiceChanger " VC_VERSION_STRING "\n"
                            "  --version   print version and exit\n"
                            "  --selftest  run the offline self-test (no window, no audio device)\n"
                            "  --list-device-modes  list audio device modes in this build (opens no device)\n"
                            "  --engine-selftest    device-handling scenarios on simulated devices (~25 s)\n"
                            "  --diagnostics        device probe + open plan as text and JSON (no window, no audio stream)\n"
                            "  --json-out <file>    with --diagnostics: also write the JSON to <file>\n"
                            "  --diagnostics-live   open the audio devices for ~4 s and print a device/mic report\n"
                            "  --screenshot <dir>   render the UI offscreen to PNG files (no audio device)\n");
            finishHeadless (0);
            return;
        }

        if (const int i = args.indexOf ("--rename-endpoint"); i >= 0)
        {
            // The elevated helper (VirtualMic.h): rename and exit, no window.
            finishHeadless (vmic::runRenameCommand (args[i + 1].unquoted(), args[i + 2].unquoted()));
            return;
        }

        if (args.contains ("--list-device-modes"))
        {
            juce::AudioDeviceManager dm;
            std::string out = "Audio device modes in this build:\n";
            for (auto* type : dm.getAvailableDeviceTypes())
            {
                type->scanForDevices();
                out += "  " + type->getTypeName().toStdString()
                       + "  (inputs: " + std::to_string (type->getDeviceNames (true).size())
                       + ", outputs: " + std::to_string (type->getDeviceNames (false).size()) + ")\n";
            }
            console::write (out);
            finishHeadless (0);
            return;
        }

        if (args.contains ("--engine-selftest"))
        {
            const auto result = runEngineSelfTest();
            console::write (result.report);
            finishHeadless (result.passed ? 0 : 1);
            return;
        }

        if (args.contains ("--diagnostics"))
        {
            // No stream, no window, no settings writes: probe + plan only.
            AudioEngine probeOnly;
            const auto report = probeOnly.diagnoseWithoutOpening();
            const auto json = juce::JSON::toString (latencyReportJson (report));
            console::write (latencyReportText (report) + "\n-----BEGIN VOICECHANGER DIAGNOSTICS JSON-----\n"
                            + json.toStdString() + "\n-----END VOICECHANGER DIAGNOSTICS JSON-----\n");
            int code = 0;
            if (const int i = args.indexOf ("--json-out"); i >= 0)
            {
                const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (args[i + 1]);
                if (args[i + 1].isEmpty() || ! file.replaceWithText (json))
                {
                    console::write ("Couldn't write the JSON file.\n");
                    code = 1;
                }
            }
            finishHeadless (code);
            return;
        }

        if (args.contains ("--diagnostics-live"))
        {
            console::write ("Opening audio devices for 4 seconds - make some noise into the microphone...\n");
            engine = std::make_unique<AudioEngine>();
            engine->setPowerThrottlingStatus (platform::disablePowerThrottling());
            engine->start();
            diagnosticsRunner = std::make_unique<DiagnosticsRunner> (*this);
            return;
        }

        if (args.contains ("--selftest"))
        {
            const auto result = runOfflineSelfTest();
            console::write (result.report);
            finishHeadless (result.passed ? 0 : 1);
            return;
        }

        if (const int i = args.indexOf ("--screenshot"); i >= 0)
        {
            const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile (args[i + 1].isNotEmpty() ? args[i + 1] : "screenshots");
            finishHeadless (renderScreenshots (dir) ? 0 : 1);
            return;
        }

        const auto power = platform::disablePowerThrottling();

        lookAndFeel = std::make_unique<ui::VcLookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel (lookAndFeel.get());
        engine = std::make_unique<AudioEngine>();
        {
            // Theme before the first window paints.
            const auto uiSettings = engine->getUiSettings();
            theme::Argb custom = 0xFF5B8CFF;
            theme::parseHex (uiSettings.customAccent.toStdString(), custom);
            ui::Theme::get().set (theme::modeFromId (uiSettings.themeMode.toStdString()), uiSettings.accent, custom);
        }
        engine->setPowerThrottlingStatus (power);
        engine->start();
        speechModel = app::installSpeechModelAsync();   // Keyword trigger (first run: unpacks ~10 MB)
        mainWindow = std::make_unique<MainWindow> (*engine, *lookAndFeel);
        tray = std::make_unique<TrayIcon> (*engine, [this] { if (mainWindow != nullptr) mainWindow->showAgain(); },
                                           [this] { quitting = true; systemRequestedQuit(); });
        mainWindow->onCloseToTray = [this]
        {
            auto ui = engine->getUiSettings();
            if (quitting || tray == nullptr || ! ui.closeToTray)
                return false;
            if (! ui.trayHintShown)
            {
                ui.trayHintShown = true;
                mainWindow->getContent().applyUiSettings (ui, true);   // its copy of the settings too
                tray->showInfoBubble ("VoiceChanger is still running",
                                      "Your voice keeps working. Click the tray icon to open the window, right-click to quit.");
            }
            return true;
        };
    }

    void anotherInstanceStarted (const juce::String&) override
    {
        if (mainWindow != nullptr)
            mainWindow->showAgain();
    }

    void shutdown() override
    {
        diagnosticsRunner = nullptr;
        tray = nullptr;
        mainWindow = nullptr;
        engine = nullptr;
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        lookAndFeel = nullptr;
    }

    void systemRequestedQuit() override { quit(); }

private:
    /** Headless --diagnostics: ticks the engine (input health) then prints the report. */
    class DiagnosticsRunner final : private juce::Timer
    {
    public:
        explicit DiagnosticsRunner (VoiceChangerApplication& a) : app (a) { startTimer (50); }

    private:
        void timerCallback() override
        {
            app.engine->tick();
            if (++ticks < 4000 / 50)
                return;
            stopTimer();
            console::write (app.engine->getDiagnostics().toStdString() + "\n");
            app.finishHeadless (0);
        }
        VoiceChangerApplication& app;
        int ticks = 0;
    };

    std::unique_ptr<DiagnosticsRunner> diagnosticsRunner;
    std::unique_ptr<TrayIcon> tray;
    bool quitting = false;

    /** Offscreen UI render for design review. Uses a throwaway graph file and
        preview mode (no settings are written, no device is opened). */
    bool renderScreenshots (const juce::File& dir)
    {
        dir.createDirectory();
        app::installSpeechModel();   // the Keyword node's model (synchronously: the shots show it listening)
        auto laf = std::make_unique<ui::VcLookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel (laf.get());
        const auto tempGraph = juce::File::createTempFile (".json");
        bool ok = true;
        {
            AudioEngine previewEngine (tempGraph);
            // A voice with a typical Equalizer so the curve is visible in the review images.
            // A voice with a typical Equalizer (curve visible) plus some Part B
            // effects so their auto-generated inspectors are reviewed too.
            auto setVoice = [&previewEngine] (const std::vector<NodeSpec>& effects)
            {
                auto g = previewEngine.getGraphSnapshot();
                maingraph::replaceDefinition (g, maingraph::voiceNodeId, voice::buildGraph (effects), "Deep Voice");
                previewEngine.setCustomGraph (g);
            };
            setVoice ({ { "eq_1", "eq", { { "hpf_on", 1.0f }, { "hpf_freq", 90.0f }, { "p2_on", 1.0f },
                                                               { "p2_gain", 4.5f }, { "p2_freq", 2500.0f }, { "p1_on", 1.0f },
                                                               { "p1_gain", -3.0f }, { "p1_freq", 350.0f }, { "hs_on", 1.0f },
                                                               { "hs_gain", -2.0f } } },
                                             { "pitch_shift_1", "pitch_shift", { { "semitones", -4.0f } } },
                                             { "compressor_1", "compressor", {} },
                                             { "delay_1", "delay", {} },
                                             { "reverb_1", "reverb", {} } });
            // Synthetic soundboard clips (no real recordings): a sweep, a noise
            // burst, a click train and a chord, plus one pad whose file is missing.
            const auto clipDir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vc_shot_clips");
            clipDir.createDirectory();
            {
                juce::Random rng (7);
                const double sr = 44100.0;
                const auto writeClip = [&] (const juce::String& name, double seconds, auto&& fn)
                {
                    const auto f = clipDir.getChildFile (name + ".wav");
                    f.deleteFile();
                    juce::AudioBuffer<float> b (1, (int) (seconds * sr));
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        b.setSample (0, i, fn (i / sr, seconds));
                    juce::WavAudioFormat wav;
                    {
                        std::unique_ptr<juce::OutputStream> stream (f.createOutputStream().release());
                        if (stream != nullptr)
                            if (auto w = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (sr).withNumChannels (1).withBitsPerSample (16)))
                                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
                    }
                    previewEngine.getSoundboard().addPad (f);
                };
                const auto tau = juce::MathConstants<double>::twoPi;
                writeClip ("Air horn", 1.6, [&] (double t, double len) { return (float) (0.5 * std::sin (tau * (300.0 + 200.0 * t) * t) * std::min (1.0, (len - t) * 4.0)); });
                writeClip ("Applause", 2.4, [&] (double t, double) { return (float) ((rng.nextFloat() * 2.0f - 1.0f) * 0.45 * std::sin (juce::MathConstants<double>::pi * t / 2.4)); });
                writeClip ("Rimshot", 0.7, [&] (double t, double) { return (float) (std::sin (tau * 900.0 * t) * std::exp (-t * 9.0) * 0.8); });
                writeClip ("Ta-da", 2.0, [&] (double t, double) { return (float) (0.2 * (std::sin (tau * 261.6 * t) + std::sin (tau * 329.6 * t) + std::sin (tau * 392.0 * t)) * std::exp (-t * 1.2)); });
                PadSettings missing;
                missing.id = "pad_99";
                missing.name = "Laugh track";
                missing.file = clipDir.getChildFile ("moved away/laugh.wav").getFullPathName();
                missing.colour = 4;
                previewEngine.getSoundboard().addPad (missing);
                previewEngine.getSoundboard().waitUntilIdle (10000);
                previewEngine.getSoundboard().tick();
                // Favorites and studio colours (v0.6).
                auto& sb = previewEngine.getSoundboard();
                int k = 0;
                for (const auto& pad : sb.getPads())
                {
                    auto ps = pad.settings;
                    ps.favorite = k == 0 || k == 2 || k == 3;
                    ps.colour = 6 + (k * 5) % 12;
                    sb.updatePad (ps);
                    ++k;
                }
                sb.waitUntilIdle (10000);
                sb.tick();
            }
            // The library shows a starter voice that's been changed ("Modified").
            previewEngine.getLibrary().setActiveId ("starter:deep_voice");

            {
                // The Mixer's virtual-mic line: a renamed VB-CABLE (no Windows calls).
                vmic::Cable cable;
                cable.found = true;
                cable.playbackName = "CABLE Input (VB-Audio Virtual Cable)";
                cable.recordingName = "VoiceChanger Mic (VB-Audio Virtual Cable)";
                cable.recordingDesc = "VoiceChanger Mic";
                cable.interfaceName = "VB-Audio Virtual Cable";
                vmic::setPreview (cable);
                // Apps playing sound (no Windows calls): Chrome and Spotify in a
                // Media channel on the headphones, the rest in Master (D38).
                apps::setPreviewApps (std::vector<apps::AudioApp> { { "Spotify.exe", "Spotify", 1, true }, { "Discord.exe", "Discord", 2, true },
                                                                    { "chrome.exe", "Google Chrome", 3, true }, { "RocketLeague.exe", "Rocket League", 4, true } });
                previewEngine.rescanApps();
                const auto phones = previewEngine.addChannel (AudioEngine::ChannelKind::output, "Headphones");
                previewEngine.setChannelDevice (phones, "Headphones (USB Audio)");
                previewEngine.setRoute (AudioEngine::masterId, phones, true);
                const auto media = previewEngine.addChannel (AudioEngine::ChannelKind::apps, "Media");
                previewEngine.assignApp ("chrome.exe", media);
                previewEngine.assignApp ("Spotify.exe", media);
                previewEngine.setChannelGain (media, -8.0f);
                previewEngine.renameChannel ("out_1", "Virtual mic");
            }
            ui::MainComponent mc (previewEngine);
            mc.setPreviewMode (true);
            mc.setSize (1280, 800);

            auto save = [&] (const juce::String& name)
            {
                mc.resized();
                auto image = mc.createComponentSnapshot (mc.getLocalBounds(), true, 1.0f);
                juce::PNGImageFormat png;
                const auto f = dir.getChildFile (name + ".png");
                f.deleteFile();
                juce::FileOutputStream out (f);
                ok = ok && out.openedOk() && png.writeImageToStream (image, out);
                console::write ("wrote " + f.getFullPathName().toStdString() + "\n");
            };

            for (const auto* mode : { "dark", "light", "high_contrast" })
            {
                UiSettings s;
                s.themeMode = mode;
                s.accent = juce::String (mode) == "light" ? "violet" : "red";
                mc.applyUiSettings (s, false);
                mc.setPreviewMode (true);
                for (auto w : { ui::MainComponent::Workspace::mixer, ui::MainComponent::Workspace::soundboard,
                                ui::MainComponent::Workspace::graph })
                {
                    mc.setWorkspace (w, false);
                    save (juce::String (mode) + "_" + ui::MainComponent::workspaceId (w));
                }
            }
            UiSettings s;   // the default look (dark, studio red); light shows a second accent
            s.toolbar = { "bypass", "mute", "monitor", "eq", "stop_all", "latency" };
            mc.applyUiSettings (s, false);
            mc.setWorkspace (ui::MainComponent::Workspace::mixer, false);
            mc.setPreviewInputHealth (InputHealth::State::digitalSilence);
            save ("dark_mixer_mic_blocked");
            mc.setPreviewInputHealth (InputHealth::State::ok);
            // Show the measured minimum buffer (not "Measuring...") in the pitch screenshot.
            ui::EffectInspector::waitForPitchAdvice (previewEngine.getGraph().getSampleRate() > 0 ? previewEngine.getGraph().getSampleRate() : 48000.0, 120000);
            for (const auto* fx : { "pitch_shift_1", "compressor_1", "delay_1" })
            {
                mc.selectVoiceEffect (fx);
                save (juce::String ("dark_graph_fx_") + fx);
            }
            mc.selectVoiceEffect ("eq_1");
            mc.showSettings (ui::MainComponent::SettingsTab::audio);
            save ("dark_settings_audio");
            {
                MonitorOutput::Status st;
                st.state = MonitorOutput::State::running;
                st.device = "Headphones (USB Audio)";
                st.deviceType = "Windows Audio (Low Latency Mode)";
                st.sampleRate = 48000.0;
                st.bufferSize = 144;
                st.outputLatencyMs = 6.0;
                st.bridgeMs = 7.3;
                st.totalMs = 36.3;   // in 3 + app 20 (pitch) + drift buffer 7.3 + monitor out 6
                st.warnLatency = true;
                st.bridge.consumerActive = st.bridge.running = true;
                st.bridge.sourceRate = st.bridge.monitorRate = 48000.0;
                st.bridge.fillMs = 7.2;
                st.bridge.targetMs = 7.3;
                st.bridge.correctionPpm = -38.0;
                previewEngine.setPreviewMonitor ({ true, st.device, -6.0f }, st);
                mc.showSettings (ui::MainComponent::SettingsTab::monitor);
                save ("dark_settings_monitor");
                previewEngine.setPreviewMonitor ({ true, "USB Headset", -6.0f }, std::nullopt);
                MonitorOutput::Status missing;
                missing.state = MonitorOutput::State::missing;
                missing.device = "USB Headset";
                missing.message = "\"USB Headset\" isn't connected. It reconnects automatically when plugged in.";
                previewEngine.setPreviewMonitor ({ true, "USB Headset", -6.0f }, missing);
                mc.showSettings (ui::MainComponent::SettingsTab::monitor);
                save ("dark_settings_monitor_missing");
                previewEngine.setPreviewMonitor ({ true, st.device, -6.0f }, st);
                mc.closeDialogs();
                mc.setWorkspace (ui::MainComponent::Workspace::mixer, false);
                mc.setPreviewMode (true);   // refreshes the status with the monitor on
                save ("dark_mixer_monitor");
            }
            {
                // Settings > Hotkeys with a simulated Windows backend: one combination
                // owned by another app, one pass-through warning, push-to-talk.
                auto fake = std::make_unique<FakeHotkeyBackend>();
                fake->taken.insert ("Ctrl+Shift+F10");
                previewEngine.setHotkeyBackend (std::move (fake));
                using namespace hotkeys;
                Settings hk;
                const auto voices = previewEngine.getLibrary().all();
                const auto pads = previewEngine.getSoundboard().getPads();
                hk.bindings = { { "push_to_talk", "", { 0, vk::xbutton1 }, true },
                                { "mute", "", { ctrl | shift, vk::f9 }, false },
                                { "bypass", "", { ctrl | shift, vk::f10 }, false },
                                { "voice", voices.size() > 1 ? voices[1]->id : std::string(), { ctrl | shift, '2' }, false },
                                { "pad", pads.empty() ? std::string() : pads.front().settings.id, { 0, 'G' }, true } };
                previewEngine.setHotkeySettings (hk);
                mc.showSettings (ui::MainComponent::SettingsTab::hotkeys);
                save ("dark_settings_hotkeys");
                previewEngine.setHotkeySettings ({});
                previewEngine.setHotkeyBackend (createPlatformHotkeyBackend());
            }
            mc.showSettings (ui::MainComponent::SettingsTab::general);
            save ("dark_settings_general");
            mc.showAbout();
            save ("dark_about_dialog");
            mc.closeDialogs();
            mc.setWorkspace (ui::MainComponent::Workspace::soundboard, false);
            mc.getSoundboardPanel()->tick();
            mc.getSoundboardPanel()->editPad ("pad_1");
            save ("dark_soundboard_pad_editor");
            mc.closeDialogs();
            mc.showShortcuts();
            save ("dark_shortcuts");
            mc.closeDialogs();

            // Graph editor (Phase 6): a template with an aligned dry path, the
            // inspector, an error state, a connection being dragged, and the
            // Voice view showing a custom graph.
            if (auto* ge = mc.getGraphEditor())
            {
                mc.setWorkspace (ui::MainComponent::Workspace::graph, false);
                ge->loadTemplate ("harmony");
                ge->openVoice();
                previewEngine.renderPreviewBlock();   // alignment published
                ge->refresh();
                ge->selectNode ("pitch_shift_1");
                save ("dark_graph_editor");
                ge->selectNode ("blend_1");
                save ("dark_graph_blend");
                mc.setWorkspace (ui::MainComponent::Workspace::mixer, false);
                save ("dark_mixer_custom_graph");
                mc.setWorkspace (ui::MainComponent::Workspace::graph, false);
                auto& d = ge->getDocument();
                const auto id = d.addNode ("reverb", 240.0f, 260.0f);
                ge->commit();
                ge->selectNode (id);
                ge->previewConnection (id, 0, { 520.0f, 440.0f });
                save ("dark_graph_connecting");
                ge->previewConnection ({}, 0, {});
                ge->leaveSubgraphTo (0);
                d.removeNodes ({ "out_1" });
                ge->commit();
                ge->selectNode ({});
                save ("dark_graph_error");
                d.undo();
                d.undo();
                ge->commit();
                ge->openVoice();
                UiSettings light;
                light.themeMode = "light";
                light.accent = "violet";
                mc.applyUiSettings (light, false);
                mc.setPreviewMode (true);
                ge->loadTemplate ("monster");
                ge->openVoice();
                previewEngine.renderPreviewBlock();
                ge->refresh();
                ge->selectNode ("pitch_shift_2");
                save ("light_graph_monster");

                // v0.2.0: category-coloured nodes, Noise Reduction, the add
                // menu (a static rendering: pop-up menus are separate windows),
                // New, and long tooltips (the tooltip-fit fix).
                UiSettings dark;
                mc.applyUiSettings (dark, false);
                mc.setPreviewMode (true);
                ge->loadTemplate ("chain");
                ge->openVoice();
                for (const auto* type : { "noise_reduction", "compressor", "distortion", "delay" })
                    d.addNode (type, 0.0f, 0.0f);
                d.connect ({ "sub_in_1", 0 }, { "noise_reduction_1", 0 });
                d.connect ({ "noise_reduction_1", 0 }, { "compressor_1", 0 });
                d.connect ({ "compressor_1", 0 }, { "distortion_1", 0 });
                d.connect ({ "distortion_1", 0 }, { "delay_1", 0 });
                d.connect ({ "delay_1", 0 }, { "mixer", 0 });   // replaces mic -> mixer (one wire per input)
                d.autoArrange (ui::metrics().graphNodeWidth + ui::metrics().graphGrid * 2.0f, ui::metrics().graphNodeHeight + ui::metrics().graphGrid * 2.0f);
                ge->commit();
                ge->fitToView();
                previewEngine.renderPreviewBlock();
                ge->refresh();
                ge->selectNode ("noise_reduction_1");
                save ("dark_graph_categories");
                ge->selectNode ({});
                auto menu = ui::GraphEditor::createAddMenuPreview ("Cleanup");
                mc.addAndMakeVisible (*menu);
                menu->setTopLeftPosition (300, 150);
                save ("dark_graph_add_menu");
                mc.removeChildComponent (menu.get());
                menu.reset();
                ge->newGraph();
                save ("dark_graph_new");
                mc.closeDialogs();
                ge->clearGraph();
                save ("dark_graph_cleared");

                // v0.3.0: triggers -> actions, text settings, subgraphs, the
                // add menu's Triggers / Subgraphs, the minimap and a marquee-ish
                // multi-selection, copy / paste.
                ge->loadTemplate ("clap_sound");
                ge->openVoice();
                previewEngine.renderPreviewBlock();
                ge->refresh();
                ge->selectNode ("act_sound_1");
                save ("dark_graph_triggers");
                ge->loadTemplate ("keyword_sound");
                ge->openVoice();
                for (int i = 0; i < 60; ++i)   // the recogniser loads on its own thread (~1 s)
                {
                    previewEngine.renderPreviewBlock();
                    juce::Thread::sleep (50);
                }
                ge->refresh();
                ge->selectNode ("trig_keyword_1");
                save ("dark_graph_keyword");
                ge->loadTemplate ("clean_voice");
                ge->openVoice();
                {
                    // What Ctrl+G does: three nodes become one reusable subgraph.
                    std::string why;
                    const auto inst = d.collapseToSubgraph ({ "hum_remover_1", "voice_isolation_1", "de_esser_1" }, "Clean-up", &why);
                    ge->commit();
                    ge->fitToView();
                    previewEngine.renderPreviewBlock();
                    ge->refresh();
                    ge->selectNode (inst);
                    save ("dark_graph_subgraph");
                    ge->enterSubgraph (inst);
                    ge->fitToView();
                    previewEngine.renderPreviewBlock();
                    ge->refresh();
                    save ("dark_graph_subgraph_inside");
                    ge->leaveSubgraphTo (0);
                }
                for (const char* cat : { "Trigger", "Subgraph" })
                {
                    auto m2 = ui::GraphEditor::createAddMenuPreview (cat);
                    mc.addAndMakeVisible (*m2);
                    m2->setTopLeftPosition (300, 110);
                    save (juce::String ("dark_graph_add_menu_") + (juce::String (cat) == "Trigger" ? "triggers" : "subgraphs"));
                    mc.removeChildComponent (m2.get());
                }
                ge->loadTemplate ("monster");
                ge->openVoice();
                previewEngine.renderPreviewBlock();
                ge->refresh();
                ge->zoomTo (1.25f, { 120.0f, -40.0f });
                ge->selectNode ("pitch_shift_1");
                save ("dark_graph_minimap");

                // v0.8.0: control wires and the HRTF 3D panner (D40).
                ge->loadTemplate ("pitch_direction");
                ge->openVoice();
                previewEngine.renderPreviewBlock();
                ge->refresh();
                ge->selectNode ("panner_3d_1");
                save ("dark_graph_pitch_direction");
                ge->loadTemplate ("fly_by");
                ge->openVoice();
                previewEngine.renderPreviewBlock();
                ge->refresh();
                ge->selectNode ("ctl_lfo_1");
                save ("dark_graph_fly_by");
                ge->clearGraph();

                // v0.7.0: the main graph (D38) with a second input on the
                // headphones and the Media channel through a reverb.
                {
                    ge->leaveSubgraphTo (0);
                    if (const auto voices = previewEngine.getLibrary().all(); voices.size() > 1)
                        previewEngine.applyLibraryVoice (voices[1]->id);   // the Clear above removed the Voice subgraph
                    const auto in2 = previewEngine.addChannel (AudioEngine::ChannelKind::input, "Second mic");
                    previewEngine.setRoute (in2, "out_2", true);
                    auto g = previewEngine.getGraphSnapshot();
                    const auto mediaNode = maingraph::nodesOf (g, "app_2");
                    const auto phonesNode = maingraph::nodesOf (g, "out_2");
                    {
                        // The second mic in the gap under the first one (its wire stays clear of the reverb).
                        const auto mics = maingraph::nodesOf (g, "in_1");
                        const auto in2Nodes = maingraph::nodesOf (g, in2);
                        const auto masters = maingraph::nodesOf (g, AudioEngine::masterId);
                        if (! mics.empty() && ! in2Nodes.empty() && ! masters.empty())
                            g.findNode (in2Nodes.front())->y = (g.findNode (mics.front())->y + g.findNode (masters.front())->y) * 0.5f;
                    }
                    if (! mediaNode.empty() && ! phonesNode.empty())
                    {
                        maingraph::setDirectRoute (g, "app_2", "out_2", false);
                        auto& rv = g.addNode ("reverb_1", "reverb", 0.0f, 0.0f);
                        rv.x = (g.findNode (mediaNode.front())->x + g.findNode (phonesNode.front())->x) * 0.5f;
                        rv.y = g.findNode (mediaNode.front())->y;
                        g.connect (mediaNode.front(), 0, "reverb_1", 0);
                        g.connect ("reverb_1", 0, phonesNode.front(), 0);
                    }
                    previewEngine.setCustomGraph (g);
                    previewEngine.renderPreviewBlock();
                    ge->refresh();
                    ge->fitToView();
                    ge->selectNode ("reverb_1");
                    save ("dark_graph_channels");
                    mc.setWorkspace (ui::MainComponent::Workspace::mixer, false);
                    mc.setPreviewMode (true);
                    save ("dark_mixer_effects_route");
                    mc.setWorkspace (ui::MainComponent::Workspace::graph, false);
                    previewEngine.removeChannel (in2);
                    auto g2 = previewEngine.getGraphSnapshot();
                    g2.removeNode ("reverb_1");
                    maingraph::setDirectRoute (g2, "app_2", "out_2", true);
                    previewEngine.setCustomGraph (g2);
                    ge->refresh();
                }

                // v0.5.0: a switched-off node, Subtract, keyword diagnostics;
                // the Mixer with an extra app channel.
                {
                    ge->loadTemplate ("chain");
                    ge->openVoice();
                    auto& doc2 = ge->getDocument();
                    const auto sub = doc2.addNode ("subtract", 0.0f, 0.0f);
                    const auto fx = doc2.addNode ("pitch_shift", 0.0f, 0.0f);
                    doc2.connect ({ "sub_in_1", 0 }, { fx, 0 });
                    doc2.connect ({ fx, 0 }, { sub, 0 });
                    doc2.connect ({ "sub_in_1", 0 }, { sub, 1 });
                    doc2.connect ({ sub, 0 }, { "mixer", 0 });
                    doc2.autoArrange (ui::metrics().graphNodeWidth + ui::metrics().graphGrid * 2.0f, ui::metrics().graphNodeHeight + ui::metrics().graphGrid * 2.0f);
                    doc2.setBypassed (fx, true);
                    ge->commit();
                    ge->fitToView();
                    previewEngine.renderPreviewBlock();
                    ge->refresh();
                    ge->selectNode (fx);
                    save ("dark_graph_node_off");
                    ge->selectNode (sub);
                    save ("dark_graph_subtract");
                    ge->loadTemplate ("keyword_sound");
                    ge->openVoice();
                    for (int i = 0; i < 40; ++i)
                    {
                        previewEngine.renderPreviewBlock();
                        juce::Thread::sleep (50);
                    }
                    ge->refresh();
                    ge->selectNode ("trig_keyword_1");
                    save ("dark_graph_keyword_log");
                    ge->leaveSubgraphTo (0);

                    // Mixer: a Game channel with Discord, heard on the headphones only.
                    const auto game = previewEngine.addChannel (AudioEngine::ChannelKind::apps, "Game");
                    previewEngine.assignApp ("RocketLeague.exe", game);
                    previewEngine.setRoute (game, "out_1", false);
                    previewEngine.setChannelGain ("out_2", -6.0f);
                    mc.setWorkspace (ui::MainComponent::Workspace::mixer, false);
                    mc.setPreviewMode (true);
                    save ("dark_mixer_channels");
                    previewEngine.assignApp ("RocketLeague.exe", {});
                    previewEngine.removeChannel (game);
                    mc.setWorkspace (ui::MainComponent::Workspace::graph, false);
                }

                // Tooltips, drawn the way the tooltip window draws them.
                {
                    const juce::StringArray tips {
                        "Skip every voice effect: clean, zero-latency path. Each effect's own on/off is kept.",
                        "Windows Audio (Low Latency Mode) | Mic: Microphone (USB Audio Device) (1 ch) | 48000 Hz | 64 smp\n"
                        "Latency 29.00 ms (1392 smp): in 3.00 ms + app 20.00 ms + out 6.00 ms (in/out reported by the driver)\n\n"
                        "Preferred: Windows Audio (Low Latency Mode), Auto rate\nActual: Windows Audio (Low Latency Mode), 48000 Hz, buffer 64\n\n"
                        "Details: Settings > Audio > Why this latency?",
                        "Input: takes one wire. Connecting another replaces it; drag from here to move the wire. To mix signals, use an Add or Blend node.",
                        "Monitoring on Headphones (USB Audio): about 36.3 ms from mic to ears (estimate). That's above 30 ms and may feel distracting: "
                        "a smaller main buffer or fewer latency-adding effects help. (Ctrl+H; set up in Settings > Monitor)" };
                    auto& lf = mc.getLookAndFeel();
                    const juce::Rectangle<int> screen (0, 0, 1280, 800);
                    std::vector<juce::Rectangle<int>> boxes;
                    int y = 16, width = 0;
                    for (const auto& tip : tips)
                    {
                        auto b = lf.getTooltipBounds (tip, { 16, 16 }, screen).withPosition (16, y);
                        boxes.push_back (b);
                        y = b.getBottom() + 16;
                        width = juce::jmax (width, b.getRight() + 16);
                    }
                    juce::Image img (juce::Image::ARGB, width, y, true);
                    {
                        juce::Graphics g (img);
                        g.fillAll (ui::col (ui::Role::window));
                        for (size_t i = 0; i < boxes.size(); ++i)
                        {
                            juce::Graphics::ScopedSaveState st (g);
                            g.setOrigin (boxes[i].getPosition());
                            g.reduceClipRegion (0, 0, boxes[i].getWidth(), boxes[i].getHeight());
                            lf.drawTooltip (g, tips[(int) i], boxes[i].getWidth(), boxes[i].getHeight());
                        }
                    }
                    juce::PNGImageFormat png;
                    const auto f = dir.getChildFile ("dark_tooltips.png");
                    f.deleteFile();
                    juce::FileOutputStream out (f);
                    ok = ok && out.openedOk() && png.writeImageToStream (img, out);
                    console::write ("wrote " + f.getFullPathName().toStdString() + "\n");
                }
            }
        }
        tempGraph.deleteFile();
        vmic::setPreview (std::nullopt);
        juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vc_shot_clips").deleteRecursively();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        return ok;
    }

    void finishHeadless (int exitCode)
    {
        setApplicationReturnValue (exitCode);
        quit();
    }

    std::unique_ptr<ui::VcLookAndFeel> lookAndFeel;
    std::future<juce::File> speechModel;   // before `engine`: destroyed after it (waits for the unpack)
    std::unique_ptr<AudioEngine> engine;
    std::unique_ptr<MainWindow> mainWindow;
};

} // namespace vc

START_JUCE_APPLICATION (vc::VoiceChangerApplication)
