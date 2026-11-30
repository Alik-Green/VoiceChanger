#include "SettingsDialog.h"

#include "DevicePanel.h"
#include "SettingsPanel.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

SettingsDialog::SettingsDialog (AudioEngine& e, UiSettings initialUi, Tab initial)
    : engine (e), ui (std::move (initialUi))
{
    tabs.setIcons ({ Icon::speaker, Icon::gear });
    tabs.setTitle ("Settings section");
    tabs.onChange = [this] (int i) { showTab (i == 1 ? Tab::general : Tab::audio); };
    addAndMakeVisible (tabs);
    // Big enough for the larger tab (Audio) so switching tabs doesn't resize the dialog.
    const auto& m = metrics();
    setSize (m.settingsWidth, m.tabsHeight + m.space4 + m.settingsBodyHeight);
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
            general->onCopyFeedbackReport = [this] { if (onCopyFeedbackReport) onCopyFeedbackReport(); };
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
    const auto& m = metrics();
    auto r = getLocalBounds();
    tabs.setBounds (r.removeFromTop (m.tabsHeight).withWidth (juce::jmin (r.getWidth(), tabs.getIdealWidth())));
    r.removeFromTop (m.space4);
    if (audio != nullptr)
        audio->setBounds (r);
    if (general != nullptr)
        general->setBounds (r);
}

} // namespace vc::ui
