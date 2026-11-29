// VoiceChanger entry point.
//
//   VoiceChanger.exe              normal GUI app
//   VoiceChanger.exe --version    prints the version and exits
//   VoiceChanger.exe --selftest   offline self-test (no window, no audio device),
//                                 exit code 0 = pass, 1 = fail
//   VoiceChanger.exe --list-device-modes
//                                 lists the audio device types ("Device modes")
//                                 compiled into this build, without opening any device
//   VoiceChanger.exe --screenshot <dir>
//                                 renders every workspace/theme offscreen to PNGs
//                                 (UI review; opens no audio device, saves nothing)
//   VoiceChanger.exe --help

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "app/ConsoleOutput.h"
#include "app/PlatformTuning.h"
#include "core/SelfTest.h"
#include "graph/GraphRuntime.h"
#include "nodes/ParametricEqNode.h"
#include "ui/MainComponent.h"
#include "ui/theme/Theme.h"
#include "ui/theme/VcLookAndFeel.h"
#include "version.h"

namespace vc {

class MainWindow final : public juce::DocumentWindow
{
public:
    MainWindow (AudioEngine& engine, juce::LookAndFeel& lnf)
        : juce::DocumentWindow (juce::String ("VoiceChanger ") + VC_VERSION_STRING,
                                ui::col (ui::Role::window), juce::DocumentWindow::allButtons)
    {
        setLookAndFeel (&lnf);
        setUsingNativeTitleBar (true);
        setContentOwned (new ui::MainComponent (engine), true);
        setResizable (true, true);
        setResizeLimits (900, 600, 4096, 4096);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    ~MainWindow() override { setLookAndFeel (nullptr); }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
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
                            "  --screenshot <dir>   render the UI offscreen to PNG files (no audio device)\n");
            finishHeadless (0);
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
        mainWindow = std::make_unique<MainWindow> (*engine, *lookAndFeel);
    }

    void shutdown() override
    {
        mainWindow = nullptr;
        engine = nullptr;
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        lookAndFeel = nullptr;
    }

    void systemRequestedQuit() override { quit(); }

private:
    /** Offscreen UI render for design review. Uses a throwaway graph file and
        preview mode (no settings are written, no device is opened). */
    bool renderScreenshots (const juce::File& dir)
    {
        dir.createDirectory();
        auto laf = std::make_unique<ui::VcLookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel (laf.get());
        const auto tempGraph = juce::File::createTempFile (".json");
        bool ok = true;
        {
            AudioEngine previewEngine (tempGraph);
            if (auto eq = previewEngine.getGraph().getNodeAs<ParametricEqNode> (chain::inEq))
            {
                // A typical voice EQ so the curve is visible in the review images.
                for (const auto& [id, v] : std::initializer_list<std::pair<const char*, float>> {
                         { "hpf_on", 1.0f }, { "hpf_freq", 90.0f }, { "p2_on", 1.0f }, { "p2_gain", 4.5f },
                         { "p2_freq", 2500.0f }, { "p1_on", 1.0f }, { "p1_gain", -3.0f }, { "p1_freq", 350.0f },
                         { "hs_on", 1.0f }, { "hs_gain", -2.0f } })
                    eq->setParameter (id, v);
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
                s.accent = juce::String (mode) == "light" ? "violet" : "blue";
                mc.applyUiSettings (s, false);
                mc.setPreviewMode (true);
                for (auto w : { ui::MainComponent::Workspace::simple, ui::MainComponent::Workspace::voice,
                                ui::MainComponent::Workspace::soundboard, ui::MainComponent::Workspace::graph })
                {
                    mc.setWorkspace (w, false);
                    save (juce::String (mode) + "_" + ui::MainComponent::workspaceId (w));
                }
            }
            UiSettings s;
            s.accent = "teal";
            s.toolbar = { "audio_setup", "bypass", "mute", "eq", "stop_all", "latency" };
            mc.applyUiSettings (s, false);
            mc.setWorkspace (ui::MainComponent::Workspace::simple, false);
            mc.showSettings();
            save ("dark_settings_dialog");
            mc.showAudioSetup();
            save ("dark_audio_setup_dialog");
            mc.showAbout();
            save ("dark_about_dialog");
        }
        tempGraph.deleteFile();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        return ok;
    }

    void finishHeadless (int exitCode)
    {
        setApplicationReturnValue (exitCode);
        quit();
    }

    std::unique_ptr<ui::VcLookAndFeel> lookAndFeel;
    std::unique_ptr<AudioEngine> engine;
    std::unique_ptr<MainWindow> mainWindow;
};

} // namespace vc

START_JUCE_APPLICATION (vc::VoiceChangerApplication)
