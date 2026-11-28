// VoiceChanger entry point.
//
//   VoiceChanger.exe              normal GUI app
//   VoiceChanger.exe --version    prints the version and exits
//   VoiceChanger.exe --selftest   offline self-test (no window, no audio device),
//                                 exit code 0 = pass, 1 = fail
//   VoiceChanger.exe --list-device-modes
//                                 lists the audio device types ("Device modes")
//                                 compiled into this build, without opening any device
//   VoiceChanger.exe --help

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/AudioEngine.h"
#include "app/ConsoleOutput.h"
#include "app/PlatformTuning.h"
#include "core/SelfTest.h"
#include "ui/MainComponent.h"
#include "version.h"

namespace vc {

class MainWindow final : public juce::DocumentWindow
{
public:
    MainWindow (AudioEngine& engine, juce::LookAndFeel& lnf)
        : juce::DocumentWindow (juce::String ("VoiceChanger ") + VC_VERSION_STRING,
                                juce::Colour (0xff15171c), juce::DocumentWindow::allButtons)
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
                            "  --list-device-modes  list audio device modes in this build (opens no device)\n");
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

        const auto power = platform::disablePowerThrottling();

        lookAndFeel = std::make_unique<ui::DarkLookAndFeel>();
        juce::LookAndFeel::setDefaultLookAndFeel (lookAndFeel.get());
        engine = std::make_unique<AudioEngine>();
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
    void finishHeadless (int exitCode)
    {
        setApplicationReturnValue (exitCode);
        quit();
    }

    std::unique_ptr<ui::DarkLookAndFeel> lookAndFeel;
    std::unique_ptr<AudioEngine> engine;
    std::unique_ptr<MainWindow> mainWindow;
};

} // namespace vc

START_JUCE_APPLICATION (vc::VoiceChangerApplication)
