#include "SettingsPanel.h"

#include "ui/theme/Theme.h"

#include <cmath>

namespace vc::ui {

const std::vector<ToolbarItemInfo>& allToolbarItems()
{
    static const std::vector<ToolbarItemInfo> items {
        { "bypass", "Bypass effects" },
        { "mute", "Mute mic" },
        { "stop_all", "Stop all sounds" },
        { "monitor", "Monitor (hear yourself) on/off" },
        { "latency", "Latency readout" },
        { "eq", "Equalizer on/off" },
    };
    return items;
}

juce::StringArray defaultToolbar()
{
    return { "bypass", "mute", "monitor", "stop_all", "latency" };
}

juce::StringArray sanitiseToolbar (const juce::StringArray& items)
{
    juce::StringArray out;
    for (const auto& id : items)
        for (const auto& known : allToolbarItems())
            if (known.id == id && ! out.contains (id))
                out.add (id);
    return items.isEmpty() ? defaultToolbar() : out;
}

//==============================================================================
ColourPicker::ColourPicker()
{
    hex.setFont (Theme::get().body());
    hex.setInputRestrictions (7, "#0123456789abcdefABCDEF");
    hex.setJustification (juce::Justification::centredLeft);
    hex.setIndents (8, 6);
    hex.addListener (this);
    addAndMakeVisible (hex);
}

juce::Rectangle<float> ColourPicker::svArea() const
{
    return getLocalBounds().toFloat().withTrimmedRight ((float) (metrics().labelColumn + metrics().space1)).withTrimmedBottom ((float) (metrics().space5 + metrics().space0));
}

juce::Rectangle<float> ColourPicker::hueArea() const
{
    auto sv = svArea();
    return { sv.getX(), sv.getBottom() + 8.0f, sv.getWidth(), 14.0f };
}

void ColourPicker::setColour (juce::Colour c, juce::NotificationType n)
{
    hue = c.getHue();
    sat = c.getSaturation();
    val = c.getBrightness();
    hex.setText (juce::String (theme::toHex (c.getARGB())), false);
    repaint();
    if (n != juce::dontSendNotification && onChange)
        onChange (getColour());
}

void ColourPicker::resized()
{
    auto r = getLocalBounds().removeFromRight (metrics().labelColumn - metrics().space3);
    hex.setBounds (r.removeFromTop (metrics().inputHeight));
}

void ColourPicker::paint (juce::Graphics& g)
{
    const auto sv = svArea();
    if (! svImage.isValid() || svImageHue != hue || svImage.getWidth() != (int) sv.getWidth())
    {
        svImage = juce::Image (juce::Image::RGB, juce::jmax (1, (int) sv.getWidth()), juce::jmax (1, (int) sv.getHeight()), false);
        for (int y = 0; y < svImage.getHeight(); ++y)
            for (int x = 0; x < svImage.getWidth(); ++x)
                svImage.setPixelAt (x, y, juce::Colour::fromHSV (hue, (float) x / (float) svImage.getWidth(),
                                                                 1.0f - (float) y / (float) svImage.getHeight(), 1.0f));
        svImageHue = hue;
    }
    {
        juce::Graphics::ScopedSaveState s (g);
        juce::Path clip;
        clip.addRoundedRectangle (sv, metrics().radiusControl);
        g.reduceClipRegion (clip);
        g.drawImage (svImage, sv);
    }
    const juce::Point<float> p (sv.getX() + sat * sv.getWidth(), sv.getY() + (1.0f - val) * sv.getHeight());
    g.setColour (col (Role::onColour));
    g.drawEllipse (juce::Rectangle<float> (12.0f, 12.0f).withCentre (p), 2.0f);
    g.setColour (col (Role::onColourOutline));
    g.drawEllipse (juce::Rectangle<float> (15.0f, 15.0f).withCentre (p), 1.0f);

    const auto hr = hueArea();
    juce::ColourGradient grad (juce::Colour::fromHSV (0.0f, 1.0f, 1.0f, 1.0f), hr.getTopLeft(),
                               juce::Colour::fromHSV (0.999f, 1.0f, 1.0f, 1.0f), hr.getTopRight(), false);
    for (int i = 1; i < 6; ++i)
        grad.addColour (i / 6.0, juce::Colour::fromHSV ((float) i / 6.0f, 1.0f, 1.0f, 1.0f));
    g.setGradientFill (grad);
    g.fillRoundedRectangle (hr, hr.getHeight() * 0.5f);
    const float hx = hr.getX() + hue * hr.getWidth();
    g.setColour (col (Role::onColour));
    g.drawEllipse (juce::Rectangle<float> (hr.getHeight() + 2.0f, hr.getHeight() + 2.0f).withCentre ({ hx, hr.getCentreY() }), 2.0f);

    auto preview = getLocalBounds().toFloat().removeFromRight ((float) (metrics().labelColumn - metrics().space3)).withTrimmedTop ((float) (metrics().space6 + metrics().space2)).withHeight ((float) (metrics().space6 + metrics().space2));
    g.setColour (getColour());
    g.fillRoundedRectangle (preview, metrics().radiusControl);
}

void ColourPicker::update (juce::Point<float> p, bool fromDown)
{
    if (fromDown)
        dragging = svArea().expanded (4.0f).contains (p) ? 1 : hueArea().expanded (4.0f).contains (p) ? 2 : 0;
    if (dragging == 1)
    {
        const auto sv = svArea();
        sat = juce::jlimit (0.0f, 1.0f, (p.x - sv.getX()) / sv.getWidth());
        val = juce::jlimit (0.0f, 1.0f, 1.0f - (p.y - sv.getY()) / sv.getHeight());
        changed();
    }
    else if (dragging == 2)
    {
        const auto hr = hueArea();
        hue = juce::jlimit (0.0f, 0.999f, (p.x - hr.getX()) / hr.getWidth());
        changed();
    }
}

void ColourPicker::changed()
{
    hex.setText (juce::String (theme::toHex (getColour().getARGB())), false);
    repaint();
    if (onChange)
        onChange (getColour());
}

void ColourPicker::mouseDown (const juce::MouseEvent& e) { update (e.position, true); }
void ColourPicker::mouseDrag (const juce::MouseEvent& e) { update (e.position, false); }

void ColourPicker::textEditorReturnKeyPressed (juce::TextEditor&)
{
    theme::Argb a;
    if (theme::parseHex (hex.getText().toStdString(), a))
        setColour (juce::Colour (a), juce::sendNotification);
}

void ColourPicker::textEditorFocusLost (juce::TextEditor& e) { textEditorReturnKeyPressed (e); }

//==============================================================================
void SettingsPanel::ToolbarRow::resized()
{
    auto r = getLocalBounds();
    down.setBounds (r.removeFromRight (metrics().iconButton));
    up.setBounds (r.removeFromRight (metrics().iconButton));
    show.setBounds (r);
}

const std::vector<double>& SettingsPanel::uiScaleChoices()
{
    static const std::vector<double> choices { 0.9, 1.0, 1.25, 1.5 };
    return choices;
}

SettingsPanel::SettingsPanel (UiSettings initial) : settings (std::move (initial))
{
    settings.toolbar = sanitiseToolbar (settings.toolbar);

    for (auto* c : std::initializer_list<juce::Component*> { &themeLabel, &accentLabel, &toolbarLabel, &themeControl,
                                                             &customSwatch, &picker, &customHint, &resetToolbar,
                                                             &sizeLabel, &sizeControl, &feedbackLabel, &copyFeedback,
                                                             &feedbackHint, &closeLabel, &closeToTray })
        addAndMakeVisible (c);
    closeToTray.setToggleState (settings.closeToTray, juce::dontSendNotification);
    closeToTray.setTooltip ("On: closing the window hides it; the app stays in the tray (click its icon to open it, "
                            "right-click > Quit to exit). Off: closing the window quits.");
    closeToTray.onClick = [this]
    {
        settings.closeToTray = closeToTray.getToggleState();
        emit();
    };

    {
        int best = 1;
        for (size_t i = 0; i < uiScaleChoices().size(); ++i)
            if (std::abs (uiScaleChoices()[i] - settings.uiScale) < std::abs (uiScaleChoices()[(size_t) best] - settings.uiScale))
                best = (int) i;
        sizeControl.setSelectedIndex (best, juce::dontSendNotification);
    }
    sizeControl.setTitle ("UI size");
    sizeControl.onChange = [this] (int i)
    {
        settings.uiScale = uiScaleChoices()[(size_t) juce::jlimit (0, (int) uiScaleChoices().size() - 1, i)];
        emit();
    };
    copyFeedback.setTooltip ("Copies one block for bug reports to the clipboard");
    copyFeedback.onClick = [this]
    {
        if (onCopyFeedbackReport)
            onCopyFeedbackReport();
        copyFeedback.setButtonText ("Copied");
    };
    feedbackHint.setJustification (juce::Justification::topLeft);

    const auto mode = theme::modeFromId (settings.themeMode.toStdString());
    themeControl.setSelectedIndex (mode == theme::Mode::light ? 1 : mode == theme::Mode::highContrast ? 2 : 0,
                                   juce::dontSendNotification);
    themeControl.onChange = [this] (int i)
    {
        settings.themeMode = i == 1 ? "light" : i == 2 ? "high_contrast" : "dark";
        emit();
    };

    for (const auto& a : theme::accentPresets())
    {
        auto* s = swatches.add (new Swatch (juce::Colour (a.dark), juce::String (a.name)));
        const juce::String accentId (a.id);
        s->onClick = [this, accentId]
        {
            settings.accent = accentId;
            emit();
        };
        addAndMakeVisible (s);
    }

    theme::Argb custom = theme::defaultCustomAccent;
    theme::parseHex (settings.customAccent.toStdString(), custom);
    customSwatch.setColour (juce::Colour (custom));
    customSwatch.onClick = [this]
    {
        settings.accent = "custom";
        emit();
    };
    picker.setColour (juce::Colour (custom));
    picker.onChange = [this] (juce::Colour c)
    {
        settings.customAccent = theme::toHex (c.getARGB());
        settings.accent = "custom";
        customSwatch.setColour (c);
        emit();
    };

    resetToolbar.onClick = [this]
    {
        settings.toolbar = defaultToolbar();
        rebuildToolbarRows();
        emit();
    };
    rebuildToolbarRows();
    syncAccentButtons();
    customHint.setJustification (juce::Justification::topLeft);
    setSize (metrics().settingsWidth, metrics().settingsBodyHeight);
}

void SettingsPanel::rebuildToolbarRows()
{
    toolbarRows.clear();
    // Visible items in order first, then hidden ones.
    juce::StringArray order = settings.toolbar;
    for (const auto& it : allToolbarItems())
        if (! order.contains (it.id))
            order.add (it.id);

    for (const auto& id : order)
    {
        auto* row = toolbarRows.add (new ToolbarRow());
        row->id = id;
        for (const auto& it : allToolbarItems())
            if (it.id == id)
                row->show.setButtonText (it.name);
        row->show.setToggleState (settings.toolbar.contains (id), juce::dontSendNotification);
        row->show.onClick = [this, row]
        {
            if (row->show.getToggleState())
                settings.toolbar.addIfNotAlreadyThere (row->id);
            else
                settings.toolbar.removeString (row->id);
            emit();
        };
        auto moveBy = [this, id] (int delta)
        {
            const int i = settings.toolbar.indexOf (id);
            if (i < 0)
                return;
            const int j = juce::jlimit (0, settings.toolbar.size() - 1, i + delta);
            settings.toolbar.move (i, j);
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<SettingsPanel> (this)]
            {
                if (safe != nullptr)
                {
                    safe->rebuildToolbarRows();
                    safe->resized();
                }
            });
            emit();
        };
        row->up.onClick = [moveBy] { moveBy (-1); };
        row->down.onClick = [moveBy] { moveBy (1); };
        const bool visible = settings.toolbar.contains (id);
        row->up.setEnabled (visible && settings.toolbar.indexOf (id) > 0);
        row->down.setEnabled (visible && settings.toolbar.indexOf (id) < settings.toolbar.size() - 1);
        addAndMakeVisible (row);
    }
}

void SettingsPanel::syncAccentButtons()
{
    for (size_t i = 0; i < theme::accentPresets().size(); ++i)
    {
        const auto& a = theme::accentPresets()[i];
        swatches[(int) i]->setColour (juce::Colour (Theme::get().mode() == theme::Mode::light ? a.light : a.dark));
        swatches[(int) i]->setToggleState (settings.accent == juce::String (a.id), juce::dontSendNotification);
    }
    customSwatch.setToggleState (settings.accent == "custom", juce::dontSendNotification);
    customSwatch.setShowsPlus (settings.accent != "custom");
    picker.setAlpha (settings.accent == "custom" ? 1.0f : 0.6f);
}

void SettingsPanel::emit()
{
    if (onChange)
        onChange (settings);
    syncAccentButtons();
    for (auto* row : toolbarRows)
    {
        const bool visible = settings.toolbar.contains (row->id);
        row->up.setEnabled (visible && settings.toolbar.indexOf (row->id) > 0);
        row->down.setEnabled (visible && settings.toolbar.indexOf (row->id) < settings.toolbar.size() - 1);
    }
    repaint();
}

void SettingsPanel::paint (juce::Graphics&) {}

void SettingsPanel::resized()
{
    const auto& m = metrics();
    const int swatch = m.rowHeight + m.space2 - 2;
    auto r = getLocalBounds();
    auto left = r.removeFromLeft (r.getWidth() / 2 + m.space4);
    r.removeFromLeft (m.space5);

    auto caption = [&m] (TextLabel& l, juce::Rectangle<int>& area)
    {
        l.setBounds (area.removeFromTop (m.captionHeight));
        area.removeFromTop (m.space2);
    };

    caption (themeLabel, left);
    themeControl.setBounds (left.removeFromTop (m.inputHeight + m.space1));
    left.removeFromTop (m.space5);

    caption (accentLabel, left);
    auto sw = left.removeFromTop (swatch);
    for (auto* s : swatches)
    {
        s->setBounds (sw.removeFromLeft (swatch));
        sw.removeFromLeft (m.space1);
    }
    customSwatch.setBounds (sw.removeFromLeft (swatch));
    left.removeFromTop (m.space3);
    picker.setBounds (left.removeFromTop (m.labelColumn + m.space6 * 2 - m.space1).withWidth (juce::jmin (left.getWidth(), m.labelColumn * 5 / 2)));
    customHint.setBounds (left.removeFromTop (m.inputHeight + m.space3));
    left.removeFromTop (m.space4);

    caption (sizeLabel, left);
    sizeControl.setBounds (left.removeFromTop (m.inputHeight + m.space1).withWidth (juce::jmin (left.getWidth(), sizeControl.getIdealWidth())));
    left.removeFromTop (m.space5);
    caption (closeLabel, left);
    closeToTray.setBounds (left.removeFromTop (m.inputHeight));

    caption (toolbarLabel, r);
    for (auto* row : toolbarRows)
    {
        row->setBounds (r.removeFromTop (m.inputHeight));
        r.removeFromTop (m.space1 / 2);
    }
    r.removeFromTop (m.space2);
    resetToolbar.setBounds (r.removeFromTop (m.inputHeight).withWidth (resetToolbar.getIdealWidth()));
    r.removeFromTop (m.space5);

    caption (feedbackLabel, r);
    copyFeedback.setBounds (r.removeFromTop (m.inputHeight).withWidth (juce::jmin (r.getWidth(), copyFeedback.getIdealWidth())));
    r.removeFromTop (m.space2);
    feedbackHint.setBounds (r.removeFromTop (m.inputHeight * 3));
}

} // namespace vc::ui
