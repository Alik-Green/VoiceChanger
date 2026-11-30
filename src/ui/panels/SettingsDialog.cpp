#include "SettingsDialog.h"

#include "DevicePanel.h"
#include "SettingsPanel.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
constexpr int tabsHeight = 34;
constexpr int tabsGap = 16;
} // namespace

SettingsDialog::SettingsDialog (AudioEngine& e, UiSettings initialUi, Tab initial)
    : engine (e), ui (std::move (initialUi))
{
    tabs.setIcons ({ Icon::speaker, Icon::gear });
    tabs.setTitle ("Settings section");
    tabs.onChange = [this] (int i) { showTab (i == 1 ? Tab::general : Tab::audio); };
    addAndMakeVisible (tabs);
    // Big enough for the larger tab (Audio) so switching tabs doesn't resize the dialog.
    setSize (640, tabsHeight + tabsGap + 600);
    showTab (initial);
}

SettingsDialog::~SettingsDialog() = default;

void SettingsDialog::showTab (Tab t)
{
    tab = t;
    tabs.setSelectedIndex (t == Tab::general ? 1 : 0, juce::dontSendNotification);
    if (t == Tab::audio)
    {
        general.reset();
        if (audio == nullptr)
        {
            audio = std::make_unique<DevicePanel> (engine);
            audio->onDiagnosticsCopied = [this] { if (onDiagnosticsCopied) onDiagnosticsCopied(); };
            addAndMakeVisible (*audio);
        }
    }
    else
    {
        audio.reset();
        if (general == nullptr)
        {
            general = std::make_unique<SettingsPanel> (ui);
            general->onChange = [this] (const UiSettings& s)
            {
                ui = s;
                if (onUiChange)
                    onUiChange (s);
            };
            addAndMakeVisible (*general);
        }
    }
    resized();
}

void SettingsDialog::resized()
{
    auto r = getLocalBounds();
    tabs.setBounds (r.removeFromTop (tabsHeight).withWidth (juce::jmin (r.getWidth(), tabs.getIdealWidth())));
    r.removeFromTop (tabsGap);
    if (audio != nullptr)
        audio->setBounds (r);
    if (general != nullptr)
        general->setBounds (r);
}

} // namespace vc::ui
