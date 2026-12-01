#include "SoundboardPanel.h"
#include "HotkeysPanel.h"

#include "sound/PadIcon.h"
#include "ui/components/PadIcons.h"
#include "ui/theme/Theme.h"

namespace vc::ui {

juce::Colour padColour (int index)
{
    if (index >= 0 && index < 6)   // the v0.5 hues (existing pads keep their look)
        return col (Role::trackSoundboard).withRotatedHue ((float) index * metrics().padHueStep);
    // Stronger studio colours: red, orange, amber, yellow, lime, green, teal, cyan, blue, indigo, magenta, grey.
    static constexpr juce::uint32 studio[] = { 0xFFE5484D, 0xFFF76B15, 0xFFFFB224, 0xFFF5D90A, 0xFF99D52A, 0xFF30A46C,
                                               0xFF12A594, 0xFF05A2C2, 0xFF3E63DD, 0xFF6E56CF, 0xFFD6409F, 0xFF8B8D98 };
    return juce::Colour (studio[(size_t) juce::jlimit (0, 11, index - 6) % 12]);
}

//==============================================================================
/** Pad icon grid: "Auto" (picked from the name) and every embedded icon. */
class IconPicker final : public juce::Component,
                         public juce::TooltipClient
{
public:
    std::string selected;          // "" = auto
    juce::String padName;
    std::function<void()> onChange;
    static constexpr int cell = 24;

    int cellsPerRow() const { return juce::jmax (1, getWidth() / cell); }
    int idealHeight (int width) const
    {
        const int cols = juce::jmax (1, width / cell);
        return ((int) padIcons().size() + 1 + cols - 1) / cols * cell;
    }
    juce::Rectangle<int> cellRect (int i) const
    {
        const int cols = cellsPerRow();
        return { (i % cols) * cell, (i / cols) * cell, cell, cell };
    }
    int cellAt (juce::Point<int> p) const
    {
        const int i = (p.y / cell) * cellsPerRow() + p.x / cell;
        return p.x < cellsPerRow() * cell && i >= 0 && i <= (int) padIcons().size() ? i : -1;
    }
    void paint (juce::Graphics& g) override
    {
        const auto& icons = padIcons();
        for (int i = 0; i <= (int) icons.size(); ++i)
        {
            auto r = cellRect (i).toFloat().reduced (1.0f);
            const bool sel = i == 0 ? selected.empty() : icons[(size_t) i - 1].id == selected;
            if (sel || i == hover)
            {
                g.setColour (sel ? col (Role::accent).withAlpha (0.25f) : col (Role::hover));
                g.fillRoundedRectangle (r, 4.0f);
                if (sel)
                {
                    g.setColour (col (Role::accent));
                    g.drawRoundedRectangle (r, 4.0f, 1.5f);
                }
            }
            const auto id = i == 0 ? autoPadIcon (padName) : icons[(size_t) i - 1].id;
            drawPadIcon (g, id, r.reduced (4.0f), i == 0 ? col (Role::textSecondary) : col (Role::text));
            if (i == 0)
            {
                g.setColour (col (Role::accent));
                g.setFont (Theme::get().mono (8.0f, true));
                g.drawText ("A", r.removeFromBottom (9.0f).removeFromRight (8.0f), juce::Justification::centred);
            }
        }
    }
    void mouseMove (const juce::MouseEvent& e) override { setHover (cellAt (e.getPosition())); }
    void mouseExit (const juce::MouseEvent&) override { setHover (-1); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const int i = cellAt (e.getPosition());
        if (i < 0 || ! e.mouseWasClicked())
            return;
        selected = i == 0 ? std::string() : padIcons()[(size_t) i - 1].id;
        repaint();
        if (onChange)
            onChange();
    }
    juce::String getTooltip() override
    {
        if (hover == 0)
            return "Automatic: picked from the sound's name";
        return hover > 0 ? padIcons()[(size_t) hover - 1].label : juce::String();
    }

private:
    void setHover (int i)
    {
        if (i != hover)
        {
            hover = i;
            repaint();
        }
    }
    int hover = -1;
};

void drawPeaks (juce::Graphics& g, const std::vector<std::pair<float, float>>& peaks, juce::Rectangle<float> area,
                juce::Colour colour, double fromFraction, double toFraction)
{
    if (peaks.empty() || area.getWidth() < 2.0f)
        return;
    const float mid = area.getCentreY(), half = area.getHeight() * 0.5f;
    const int columns = (int) area.getWidth();
    juce::Path p;
    for (int x = 0; x < columns; ++x)
    {
        const double f = (double) x / columns;
        if (f < fromFraction || f > toFraction)
            continue;
        const auto b0 = (size_t) (f * (double) peaks.size());
        const auto b1 = std::max (b0 + 1, (size_t) ((double) (x + 1) / columns * (double) peaks.size()));
        float lo = 0.0f, hi = 0.0f;
        for (size_t b = b0; b < std::min (b1, peaks.size()); ++b)
        {
            lo = std::min (lo, peaks[b].first);
            hi = std::max (hi, peaks[b].second);
        }
        const float top = mid - juce::jlimit (0.0f, 1.0f, hi) * half;
        const float bottom = mid - juce::jlimit (-1.0f, 0.0f, lo) * half;
        p.addRectangle (area.getX() + (float) x, top, 1.0f, std::max (1.0f, bottom - top));
    }
    g.setColour (colour);
    g.fillPath (p);
}

namespace {

juce::String formatSeconds (double s)
{
    if (s < 10.0)
        return juce::String (s, 2) + " s";
    const int whole = (int) std::lround (s);
    return juce::String (whole / 60) + ":" + juce::String (whole % 60).paddedLeft ('0', 2);
}

juce::String stateText (const SoundboardEngine::PadInfo& i)
{
    switch (i.state)
    {
        case SoundboardEngine::PadState::loading:    return "Loading...";
        case SoundboardEngine::PadState::converting: return "Converting to the device rate...";
        case SoundboardEngine::PadState::missing:    return "File not found";
        case SoundboardEngine::PadState::error:      return i.message;
        case SoundboardEngine::PadState::ready:      break;
    }
    return {};
}

juce::String modeText (PadSettings::Mode m)
{
    switch (m)
    {
        case PadSettings::Mode::overlap: return "Overlap";
        case PadSettings::Mode::toggle:  return "Toggle";
        case PadSettings::Mode::restart: break;
    }
    return "Restart";
}

double trimmedLength (const SoundboardEngine::PadInfo& i)
{
    if (i.source == nullptr)
        return 0.0;
    const double d = i.source->durationSeconds();
    const double end = i.settings.trimEnd > 0.0 ? std::min (d, i.settings.trimEnd) : d;
    return std::max (0.0, end - std::min (d, i.settings.trimStart));
}

//==============================================================================
/** Waveform with draggable trim handles and fade ramps. */
class TrimView final : public juce::Component
{
public:
    TrimView (std::shared_ptr<const SourceClip> s, PadSettings& p, int colourIndex)
        : source (std::move (s)), settings (p), colour (colourIndex)
    {
        setWantsKeyboardFocus (false);
        setTitle ("Trim");
        setDescription ("Drag the handles to set where the sound starts and ends. Double-click to reset.");
    }

    double duration() const { return source != nullptr ? source->durationSeconds() : 0.0; }
    double endSeconds() const { return settings.trimEnd > 0.0 ? std::min (settings.trimEnd, duration()) : duration(); }

    void paint (juce::Graphics& g) override
    {
        const auto& m = metrics();
        auto r = getLocalBounds().toFloat();
        g.setColour (col (Role::window));
        g.fillRoundedRectangle (r, m.radiusControl);
        if (source == nullptr || duration() <= 0.0)
        {
            g.setColour (col (Role::textSecondary));
            g.setFont (Theme::get().small());
            g.drawText ("No audio loaded", r, juce::Justification::centred);
            return;
        }
        auto wave = r.reduced ((float) m.trimHandleWidth, (float) m.space2);
        const double s = settings.trimStart / duration(), e = endSeconds() / duration();
        const auto base = padColour (colour);
        drawPeaks (g, source->peaks, wave, col (Role::textDisabled));
        drawPeaks (g, source->peaks, wave, base, s, e);

        // Fade ramps over the selection.
        const float x0 = xFor (settings.trimStart), x1 = xFor (endSeconds());
        juce::Path fades;
        const float fi = xFor (std::min (endSeconds(), settings.trimStart + settings.fadeIn));
        const float fo = xFor (std::max (settings.trimStart, endSeconds() - settings.fadeOut));
        fades.startNewSubPath (x0, wave.getBottom());
        fades.lineTo (fi, wave.getY());
        fades.lineTo (fo, wave.getY());
        fades.lineTo (x1, wave.getBottom());
        g.setColour (col (Role::text).withAlpha (0.7f));
        g.strokePath (fades, juce::PathStrokeType (1.2f));

        for (auto [x, isStart] : { std::pair { x0, true }, std::pair { x1, false } })
        {
            auto handle = juce::Rectangle<float> ((float) m.trimHandleWidth, r.getHeight())
                              .withCentre ({ x, r.getCentreY() });
            g.setColour (dragging == (isStart ? 1 : 2) ? col (Role::focus) : col (Role::accent));
            g.fillRoundedRectangle (handle.reduced (handle.getWidth() * 0.3f, 0.0f), m.radiusControl);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (duration() <= 0.0)
            return;
        const float x = (float) e.x;
        dragging = std::abs (x - xFor (settings.trimStart)) <= std::abs (x - xFor (endSeconds())) ? 1 : 2;
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging == 0)
            return;
        const double t = juce::jlimit (0.0, duration(), secondsFor ((float) e.x));
        const double minLen = 0.02;
        if (dragging == 1)
            settings.trimStart = std::min (t, endSeconds() - minLen);
        else
        {
            const double end = std::max (t, settings.trimStart + minLen);
            settings.trimEnd = end >= duration() - 1.0e-4 ? 0.0 : end;
        }
        settings.trimStart = std::max (0.0, settings.trimStart);
        repaint();
        if (onChange)
            onChange();
    }

    void mouseUp (const juce::MouseEvent&) override { dragging = 0; repaint(); }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        settings.trimStart = 0.0;
        settings.trimEnd = 0.0;
        repaint();
        if (onChange)
            onChange();
    }

    std::function<void()> onChange;

private:
    float xFor (double seconds) const
    {
        const float pad = (float) metrics().trimHandleWidth;
        return pad + (float) (seconds / std::max (1.0e-9, duration())) * ((float) getWidth() - 2.0f * pad);
    }
    double secondsFor (float x) const
    {
        const float pad = (float) metrics().trimHandleWidth;
        return (double) ((x - pad) / std::max (1.0f, (float) getWidth() - 2.0f * pad)) * duration();
    }

    std::shared_ptr<const SourceClip> source;
    PadSettings& settings;
    int colour;
    int dragging = 0;
};

//==============================================================================
/** Pad editor (dialog content). Edits a copy; the dialog's Save applies it. */
class PadEditor final : public juce::Component
{
public:
    PadEditor (SoundboardEngine& e, const SoundboardEngine::PadInfo& info)
        : engine (e), settings (info.settings), source (info.source), trim (info.source, settings, info.settings.colour)
    {
        const auto& m = metrics();
        name.setText (settings.name, false);
        name.setTextToShowWhenEmpty ("Name", col (Role::textDisabled));
        styleTextField (name);
        name.onTextChange = [this]
        {
            settings.name = name.getText().substring (0, 200);
            icons.padName = settings.name;
            icons.repaint();
        };
        name.setTitle ("Pad name");
        addAndMakeVisible (name);

        trim.onChange = [this] { updateLabels(); };
        addAndMakeVisible (trim);
        for (auto* l : { &trimLabel, &gainLabel, &fadeInLabel, &fadeOutLabel, &modeLabel, &colourLabel, &iconLabel })
            addAndMakeVisible (l);
        icons.selected = isPadIcon (settings.icon) ? settings.icon : std::string();
        icons.padName = settings.name;
        icons.onChange = [this] { settings.icon = icons.selected; };
        icons.setTitle ("Icon");
        addAndMakeVisible (icons);

        auto setupFader = [this] (Fader& f, double value, std::function<void (double)> apply)
        {
            f.setValue (value, juce::dontSendNotification);
            f.onValueChange = [this, &f, apply] { apply (f.getValue()); updateLabels(); };
            addAndMakeVisible (f);
        };
        setupFader (gain, settings.gainDb, [this] (double v) { settings.gainDb = (float) v; });
        setupFader (fadeIn, settings.fadeIn * 1000.0, [this] (double v) { settings.fadeIn = v / 1000.0; trim.repaint(); });
        setupFader (fadeOut, settings.fadeOut * 1000.0, [this] (double v) { settings.fadeOut = v / 1000.0; trim.repaint(); });
        gain.setTitle ("Volume");
        fadeIn.setTitle ("Fade in");
        fadeOut.setTitle ("Fade out");

        mode.setSelectedIndex ((int) settings.mode, juce::dontSendNotification);
        mode.onChange = [this] (int i) { settings.mode = (PadSettings::Mode) i; updateLabels(); };
        addAndMakeVisible (mode);
        loop.setToggleState (settings.loop, juce::dontSendNotification);
        loop.onClick = [this] { settings.loop = loop.getToggleState(); };
        addAndMakeVisible (loop);

        for (int i = 0; i < kPadColours; ++i)
        {
            auto* s = swatches.add (new Swatch (padColour (i), "Colour " + juce::String (i + 1)));
            s->setClickingTogglesState (false);
            s->setToggleState (i == settings.colour, juce::dontSendNotification);
            s->onClick = [this, i]
            {
                settings.colour = i;
                for (int k = 0; k < swatches.size(); ++k)
                    swatches[k]->setToggleState (k == i, juce::dontSendNotification);
            };
            addAndMakeVisible (s);
        }

        preview.onClick = [this]
        {
            // Preview with the edited settings, then restore (Save applies them for real).
            const auto saved = engine.getPad (settings.id);
            if (! saved.has_value())
                return;
            engine.updatePad (settings);
            engine.play (settings.id);
            engine.updatePad (saved->settings);
        };
        addAndMakeVisible (preview);
        stop.onClick = [this] { engine.stop (settings.id); };
        addAndMakeVisible (stop);

        file.setText (juce::File (settings.file).getFileName());
        file.setColourRole ((int) Role::textSecondary);
        addAndMakeVisible (file);

        updateLabels();
        hotkey.setTooltip ("Click, then press the keys (Esc cancels, Backspace clears). Works while a game has the focus; "
                           "all hotkeys are listed in Settings > Hotkeys.");
        hotkey.onCapture = [this] (const hotkeys::KeyChord& c)
        {
            chord = c;
            hotkeyChanged = true;
        };
        addChildComponent (hotkey);
        addChildComponent (hotkeyLabel);
        setSize (m.padEditorWidth, m.padEditorWaveHeight - 30 + m.inputHeight * 6 + m.captionHeight * 4 + m.space4 * 4
                                       + swatchRows() * 26 - m.inputHeight + m.space3
                                       + icons.idealHeight (m.padEditorWidth - m.labelColumn - m.space6));
    }

    /** Shows the Hotkey row (when the main window can set global hotkeys). */
    void enableHotkey (const hotkeys::KeyChord& current)
    {
        chord = current;
        hotkey.setChord (current);
        hotkey.setVisible (true);
        hotkeyLabel.setVisible (true);
        setSize (getWidth(), getHeight() + metrics().inputHeight + metrics().space3);
    }

    PadSettings settings;
    KeyCaptureField hotkey;
    hotkeys::KeyChord chord;
    bool hotkeyChanged = false;

    void resized() override
    {
        const auto& m = metrics();
        auto r = getLocalBounds();
        auto top = r.removeFromTop (m.inputHeight);
        file.setBounds (top.removeFromRight (top.getWidth() / 3));
        top.removeFromRight (m.space2);
        name.setBounds (top);
        r.removeFromTop (m.space3);
        trimLabel.setBounds (r.removeFromTop (m.captionHeight));
        trim.setBounds (r.removeFromTop (m.padEditorWaveHeight - 30));
        r.removeFromTop (m.space3);

        auto row = [&] (TextLabel& label, juce::Component& c)
        {
            auto line = r.removeFromTop (m.inputHeight);
            label.setBounds (line.removeFromLeft (m.labelColumn + m.space6));
            c.setBounds (line);
            r.removeFromTop (m.space2);
        };
        row (gainLabel, gain);
        row (fadeInLabel, fadeIn);
        row (fadeOutLabel, fadeOut);

        auto modeLine = r.removeFromTop (m.inputHeight);
        modeLabel.setBounds (modeLine.removeFromLeft (m.labelColumn + m.space6));
        loop.setBounds (modeLine.removeFromRight (loop.getIdealWidth()));
        modeLine.removeFromRight (m.space2);
        mode.setBounds (modeLine.removeFromLeft (std::min (modeLine.getWidth(), mode.getIdealWidth())));
        r.removeFromTop (m.space3);

        auto colourLine = r.removeFromTop (swatchRows() * 26);
        colourLabel.setBounds (colourLine.removeFromLeft (m.labelColumn + m.space6).removeFromTop (m.inputHeight));
        {
            auto buttons = colourLine.removeFromRight (stop.getIdealWidth() + m.space2 + preview.getIdealWidth()).removeFromTop (m.inputHeight);
            stop.setBounds (buttons.removeFromRight (stop.getIdealWidth()));
            buttons.removeFromRight (m.space2);
            preview.setBounds (buttons);
        }
        for (int i = 0; i < swatches.size(); ++i)
            swatches[i]->setBounds (colourLine.getX() + (i % swatchesPerRow) * 26, colourLine.getY() + (i / swatchesPerRow) * 26, 24, 24);
        r.removeFromTop (m.space3);
        auto iconArea = r.removeFromTop (icons.idealHeight (r.getWidth() - m.labelColumn - m.space6));
        iconLabel.setBounds (iconArea.removeFromLeft (m.labelColumn + m.space6).removeFromTop (m.inputHeight));
        icons.setBounds (iconArea);
        if (hotkey.isVisible())
        {
            r.removeFromTop (m.space3);
            auto line = r.removeFromTop (m.inputHeight);
            hotkeyLabel.setBounds (line.removeFromLeft (m.labelColumn + m.space6));
            hotkey.setBounds (line.removeFromLeft (juce::jmin (line.getWidth(), 220)));
        }
    }

private:
    void updateLabels()
    {
        const double d = source != nullptr ? source->durationSeconds() : 0.0;
        const double end = settings.trimEnd > 0.0 ? std::min (d, settings.trimEnd) : d;
        trimLabel.setText ("PLAYS " + formatSeconds (settings.trimStart) + " TO " + formatSeconds (end) + "  ("
                           + formatSeconds (std::max (0.0, end - settings.trimStart)) + " OF " + formatSeconds (d) + ")");
        gainLabel.setText ("Volume  " + (settings.gainDb <= -60.0f ? juce::String ("off") : juce::String (settings.gainDb, 1) + " dB"));
        fadeInLabel.setText ("Fade in  " + juce::String ((int) std::lround (settings.fadeIn * 1000.0)) + " ms");
        fadeOutLabel.setText ("Fade out  " + juce::String ((int) std::lround (settings.fadeOut * 1000.0)) + " ms");
    }

    SoundboardEngine& engine;
    std::shared_ptr<const SourceClip> source;
    juce::TextEditor name;
    TextLabel file { {}, TextLabel::Style::small };
    TrimView trim;
    TextLabel trimLabel { {}, TextLabel::Style::caps }, gainLabel { {}, TextLabel::Style::body },
        fadeInLabel { {}, TextLabel::Style::body }, fadeOutLabel { {}, TextLabel::Style::body },
        modeLabel { "Pressing again", TextLabel::Style::body }, colourLabel { "Colour", TextLabel::Style::body },
        iconLabel { "Icon", TextLabel::Style::body };
    IconPicker icons;
    static constexpr int swatchesPerRow = 6;
    static int swatchRows() { return (kPadColours + swatchesPerRow - 1) / swatchesPerRow; }
    Fader gain { true, -60.0, 12.0, 0.0, 0.1 }, fadeIn { true, 0.0, 5000.0, 0.0, 1.0 }, fadeOut { true, 0.0, 5000.0, 0.0, 1.0 };
    SegmentedControl mode { { "Restarts", "Adds a copy", "Stops" } };
    ToggleChip loop { "Loop", Icon::loop };
    juce::OwnedArray<Swatch> swatches;
    PushButton preview { "Preview", PushButton::Kind::neutral, Icon::play };
    PushButton stop { "Stop", PushButton::Kind::ghost, Icon::stop };
    TextLabel hotkeyLabel { "Hotkey", TextLabel::Style::body };
};

} // namespace

//==============================================================================
PadTile::PadTile (int n) : number (n)
{
    setWantsKeyboardFocus (true);
    setRepaintsOnMouseActivity (true);
    menuButton.onClick = [this] { if (onMenu) onMenu(); };
    addAndMakeVisible (menuButton);
    starButton.onClick = [this] { if (onFavorite) onFavorite(); };
    addAndMakeVisible (starButton);
}

void PadTile::setInfo (const SoundboardEngine::PadInfo& i)
{
    const bool changed = i.settings != info.settings || i.state != info.state || i.source != info.source
                         || i.playing != info.playing || std::abs (i.progress - info.progress) > 0.002f
                         || i.message != info.message;
    info = i;
    if (changed)
    {
        setTitle (info.settings.name);
        starButton.setIcon (info.settings.favorite ? Icon::starFilled : Icon::star);
        starButton.setTooltip (info.settings.favorite ? "Remove from Favorites" : "Add to Favorites (pinned at the top)");
        setTooltip (info.settings.name + (stateText (info).isNotEmpty() ? " - " + stateText (info) : juce::String())
                    + (number <= 10 ? "\nKey " + juce::String (number % 10) : juce::String())
                    + "\nClick to play. Right-click for options.");
        repaint();
    }
}

void PadTile::resized()
{
    const auto& m = metrics();
    auto top = getLocalBounds().removeFromTop (m.iconButton);
    menuButton.setBounds (top.removeFromRight (m.iconButton).reduced (m.space0));
    starButton.setBounds (top.removeFromRight (m.iconButton).reduced (m.space0));
    menuButton.setVisible (! compact);
    starButton.setVisible (! compact);
}

void PadTile::paint (juce::Graphics& g)
{
    const auto& th = Theme::get();
    const auto& m = th.m();
    const bool light = th.mode() == theme::Mode::light;
    const auto hue = padColour (info.settings.colour);
    const auto fill = light ? hue.withSaturation (hue.getSaturation() * m.clipSatLight).withBrightness (m.clipFillLight)
                            : hue.withSaturation (hue.getSaturation() * m.clipSatDark).withBrightness (m.clipFillDark);
    const auto ink = light ? hue.withBrightness (0.45f) : hue.withSaturation (hue.getSaturation() * 0.6f).withBrightness (0.92f);
    auto r = getLocalBounds().toFloat().reduced (m.divider);

    g.setColour (pressed ? th.pressedOf (fill) : (isMouseOver (true) ? th.hoverOf (fill) : fill));
    g.fillRoundedRectangle (r, m.radiusCard);

    if (info.playing && info.progress >= 0.0f)
    {
        g.setColour (ink.withAlpha (0.22f));
        g.fillRoundedRectangle (r.withWidth (r.getWidth() * juce::jlimit (0.0f, 1.0f, info.progress)), m.radiusCard);
    }
    if (info.playing)
    {
        g.setColour (ink);
        g.drawRoundedRectangle (r.reduced (1.0f), m.radiusCard, 2.0f);
    }
    if (hasKeyboardFocus (false))
    {
        g.setColour (col (Role::focus));
        g.drawRoundedRectangle (r.reduced (1.0f), m.radiusCard, m.focusRingWidth);
    }

    auto content = r.reduced ((float) m.space3, (float) m.space2);
    const auto iconId = effectivePadIcon (info.settings.icon, info.settings.name);
    if (compact)
    {
        // Favorites: icon + name.
        auto box = content.removeFromLeft (content.getHeight()).reduced (2.0f);
        g.setColour (ink.withAlpha (0.16f));
        g.fillRoundedRectangle (box, m.radiusControl);
        drawPadIcon (g, iconId, box.reduced (box.getWidth() * 0.2f), ink);
        content.removeFromLeft ((float) m.space2);
        g.setColour (ink);
        g.setFont (th.small (true));
        g.drawFittedText (info.settings.name, content.toNearestInt(), juce::Justification::centredLeft, 2, 1.0f);
        return;
    }
    auto header = content.removeFromTop ((float) m.captionHeight + (float) m.space1);
    if (number <= 10 && ! compact)
    {
        auto badge = header.removeFromLeft ((float) m.padNumberBadge).withSizeKeepingCentre ((float) m.padNumberBadge, (float) m.padNumberBadge);
        g.setColour (ink.withAlpha (0.2f));
        g.fillRoundedRectangle (badge, m.radiusControl * 0.6f);
        g.setColour (ink);
        g.setFont (th.tiny (true));
        g.drawText (juce::String (number % 10), badge, juce::Justification::centred);
        header.removeFromLeft ((float) m.space2);
    }
    if (! compact)
        header.removeFromRight ((float) m.iconButton * 2.0f);
    g.setColour (ink);
    g.setFont (th.small (true));
    g.drawFittedText (info.settings.name, header.toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);

    auto footer = compact ? juce::Rectangle<float>() : content.removeFromBottom ((float) m.captionHeight);
    {
        auto box = content.removeFromLeft (juce::jmin (content.getHeight(), 44.0f)).withSizeKeepingCentre (juce::jmin (content.getHeight(), 44.0f), juce::jmin (content.getHeight(), 44.0f));
        g.setColour (ink.withAlpha (0.16f));
        g.fillRoundedRectangle (box, m.radiusControl);
        drawPadIcon (g, iconId, box.reduced (box.getWidth() * 0.22f), ink);
        content.removeFromLeft ((float) m.space2);
    }
    const auto status = stateText (info);
    if (status.isNotEmpty())
    {
        const bool bad = info.state == SoundboardEngine::PadState::missing || info.state == SoundboardEngine::PadState::error;
        g.setColour (bad ? col (Role::danger) : ink.withAlpha (0.8f));
        g.setFont (th.small());
        g.drawFittedText (status, content.toNearestInt(), juce::Justification::centred, 3, 1.0f);
    }
    else if (info.source != nullptr)
    {
        const double d = info.source->durationSeconds();
        const double s = d > 0.0 ? info.settings.trimStart / d : 0.0;
        const double e = d > 0.0 && info.settings.trimEnd > 0.0 ? std::min (1.0, info.settings.trimEnd / d) : 1.0;
        drawPeaks (g, info.source->peaks, content, ink.withAlpha (0.28f));
        drawPeaks (g, info.source->peaks, content, ink.withAlpha (0.9f), s, e);
    }

    if (! footer.isEmpty())
    {
        g.setFont (th.tiny());
        g.setColour (ink.withAlpha (0.85f));
        juce::String left = info.source != nullptr ? formatSeconds (trimmedLength (info)) : juce::String();
        g.drawText (left, footer, juce::Justification::centredLeft);
        juce::String right = modeText (info.settings.mode) + (info.settings.loop ? "  |  Loop" : "")
                             + (info.settings.gainDb != 0.0f ? "  |  " + juce::String (info.settings.gainDb, 1) + " dB" : juce::String());
        g.drawText (right, footer, juce::Justification::centredRight);
    }
}

void PadTile::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (onMenu)
            onMenu();
        return;
    }
    pressed = true;
    repaint();
    if (onPlay)
        onPlay();   // on press: a soundboard should react immediately
}

void PadTile::mouseUp (const juce::MouseEvent&)
{
    pressed = false;
    repaint();
}

bool PadTile::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::spaceKey || k == juce::KeyPress::returnKey)
    {
        if (onPlay)
            onPlay();
        return true;
    }
    if (k == juce::KeyPress (juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier, 0)
        || k.getKeyCode() == juce::KeyPress::deleteKey)
    {
        if (onMenu)
            onMenu();
        return true;
    }
    return false;
}

std::unique_ptr<juce::AccessibilityHandler> PadTile::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (
        *this, juce::AccessibilityRole::button,
        juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this] { if (onPlay) onPlay(); })
                                    .addAction (juce::AccessibilityActionType::showMenu, [this] { if (onMenu) onMenu(); }));
}

//==============================================================================
SoundboardPanel::SoundboardPanel (SoundboardEngine& e, DialogHost& d) : engine (e), dialogs (d)
{
    addAndMakeVisible (card);
    addButton.setTooltip ("Add MP3, WAV, FLAC, OGG or AIFF files (or drag them onto this page)");
    addButton.onClick = [this] { chooseFiles(); };
    stopButton.setTooltip ("Stop every sound (Esc)");
    stopButton.onClick = [this] { engine.stopAll(); };
    card.addAndMakeVisible (addButton);
    card.addAndMakeVisible (stopButton);
    card.addAndMakeVisible (hint);
    favCaption.setColourRole ((int) Role::textSecondary);
    favHint.setColourRole ((int) Role::textSecondary);
    favHint.setText ("Star a sound to pin it here.");
    card.addAndMakeVisible (favCaption);
    card.addAndMakeVisible (favHint);
    viewport.setViewedComponent (&grid, false);
    viewport.setScrollBarsShown (true, false);
    card.addAndMakeVisible (viewport);
    rebuild();
}

SoundboardPanel::~SoundboardPanel() = default;

bool SoundboardPanel::isAudioFile (const juce::String& path)
{
    return juce::File (path).hasFileExtension ("wav;mp3;flac;ogg;aif;aiff");
}

void SoundboardPanel::addFiles (const juce::StringArray& paths)
{
    int added = 0, skipped = 0;
    for (const auto& p : paths)
    {
        if (! isAudioFile (p))
        {
            ++skipped;
            continue;
        }
        if (engine.addPad (juce::File (p)).empty())
            ++skipped;
        else
            ++added;
    }
    rebuild();
    if (skipped > 0)
        dialogs.message ("Some files were not added",
                         juce::String (skipped) + " file(s) were skipped: only WAV, MP3, FLAC, OGG and AIFF are supported, up to "
                             + juce::String (SoundboardEngine::kMaxPads) + " pads.");
}

void SoundboardPanel::chooseFiles()
{
    chooser = std::make_unique<juce::FileChooser> ("Add sounds", juce::File(), "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
    juce::Component::SafePointer<SoundboardPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr)
                                  return;
                              juce::StringArray paths;
                              for (const auto& f : fc.getResults())
                                  paths.add (f.getFullPathName());
                              safe->addFiles (paths);
                          });
}

void SoundboardPanel::relink (const std::string& id)
{
    chooser = std::make_unique<juce::FileChooser> ("Choose the file for this pad", juce::File(), "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
    juce::Component::SafePointer<SoundboardPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe, id] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr || fc.getResults().isEmpty())
                                  return;
                              if (auto pad = safe->engine.getPad (id))
                              {
                                  auto s = pad->settings;
                                  s.file = fc.getResult().getFullPathName();
                                  safe->engine.updatePad (s);
                                  safe->rebuild();
                              }
                          });
}

bool SoundboardPanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (isAudioFile (f))
            return true;
    return false;
}

void SoundboardPanel::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    addFiles (files);
    repaint();
}

void SoundboardPanel::triggerPad (int index)
{
    const auto pads = engine.getPads();
    if (index >= 0 && index < (int) pads.size())
        engine.play (pads[(size_t) index].settings.id);
}

void SoundboardPanel::rebuild()
{
    const auto pads = engine.getPads();
    std::vector<std::string> ids;
    for (auto& p : pads)
        ids.push_back (p.settings.id);

    if (ids != shownIds)
    {
        tiles.clear();
        for (size_t i = 0; i < pads.size(); ++i)
        {
            auto* t = tiles.add (new PadTile ((int) i + 1));
            const auto id = pads[i].settings.id;
            t->onPlay = [this, id] { engine.play (id); };
            t->onMenu = [this, id] { showPadMenu (id); };
            t->onFavorite = [this, id] { toggleFavorite (id); };
            grid.addAndMakeVisible (t);
        }
        shownIds = ids;
        resized();
    }
    for (size_t i = 0; i < pads.size(); ++i)
        tiles[(int) i]->setInfo (pads[i]);

    // Favorites row (in pad order).
    std::vector<std::string> favs;
    for (auto& p : pads)
        if (p.settings.favorite)
            favs.push_back (p.settings.id);
    if (favs != favIds)
    {
        favTiles.clear();
        for (const auto& id : favs)
        {
            int number = 99;
            for (size_t i = 0; i < pads.size(); ++i)
                if (pads[i].settings.id == id)
                    number = (int) i + 1;
            auto* t = favTiles.add (new PadTile (number));
            t->setCompact (true);
            t->onPlay = [this, id] { engine.play (id); };
            t->onMenu = [this, id] { showPadMenu (id); };
            card.addAndMakeVisible (t);
        }
        favIds = favs;
        resized();
    }
    for (int i = 0; i < favTiles.size(); ++i)
        for (auto& p : pads)
            if (p.settings.id == favIds[(size_t) i])
                favTiles[i]->setInfo (p);

    int ready = 0, playing = 0;
    for (auto& p : pads)
    {
        ready += p.state == SoundboardEngine::PadState::ready ? 1 : 0;
        playing += p.playing ? 1 : 0;
    }
    card.setSubtitle (pads.empty() ? juce::String ("Plays into your output with zero added latency")
                                   : juce::String (pads.size()) + (pads.size() == 1 ? " sound" : " sounds")
                                         + (playing > 0 ? ", " + juce::String (playing) + " playing" : juce::String())
                                         + ". Keys 1-9 and 0 play the first ten.");
    stopButton.setEnabled (engine.isAnyPlaying());
    hint.setVisible (pads.empty());
    hint.setText ("Drop MP3, WAV, FLAC, OGG or AIFF files here, or click Add sounds. Sounds up to 3 minutes; "
                  "each is converted to the device rate once, in the background (never on the live path).");
}

void SoundboardPanel::tick()
{
    rebuild();
}

void SoundboardPanel::toggleFavorite (const std::string& id)
{
    if (auto pad = engine.getPad (id))
    {
        auto s = pad->settings;
        s.favorite = ! s.favorite;
        engine.updatePad (s);
        rebuild();
    }
}

void SoundboardPanel::showPadMenu (const std::string& id)
{
    const auto pad = engine.getPad (id);
    if (! pad.has_value())
        return;
    juce::PopupMenu menu;
    menu.addItem (1, "Edit...");
    menu.addItem (6, pad->settings.favorite ? "Remove from Favorites" : "Add to Favorites");
    menu.addItem (2, "Relink file...");
    menu.addSeparator();
    const auto pads = engine.getPads();
    int index = 0;
    for (size_t i = 0; i < pads.size(); ++i)
        if (pads[i].settings.id == id)
            index = (int) i;
    menu.addItem (3, "Move earlier", index > 0);
    menu.addItem (4, "Move later", index + 1 < (int) pads.size());
    menu.addSeparator();
    menu.addItem (5, "Remove");
    juce::Component::SafePointer<SoundboardPanel> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, id, index] (int r)
    {
        if (safe == nullptr)
            return;
        if (r == 1) safe->editPad (id);
        if (r == 2) safe->relink (id);
        if (r == 3) safe->engine.movePad (id, index - 1);
        if (r == 4) safe->engine.movePad (id, index + 1);
        if (r == 6) safe->toggleFavorite (id);
        if (r == 5)
            safe->dialogs.confirm ("Remove this sound?", "The pad is removed from the soundboard. The audio file itself is not deleted.",
                                   "Remove", [safe, id] { if (safe != nullptr) { safe->engine.removePad (id); safe->rebuild(); } }, true);
        safe->rebuild();
    });
}

void SoundboardPanel::editPad (const std::string& id)
{
    const auto pad = engine.getPad (id);
    if (! pad.has_value())
        return;
    auto editor = std::make_unique<PadEditor> (engine, *pad);
    auto* raw = editor.get();
    if (getPadHotkey && setPadHotkey)
    {
        raw->enableHotkey (getPadHotkey (id));
        raw->hotkey.isKeyDown = isKeyDown;
        raw->hotkey.onListeningChanged = onHotkeyListening;
    }
    juce::Component::SafePointer<SoundboardPanel> safe (this);
    dialogs.show ("Edit sound", std::move (editor),
                  { { "Remove", PushButton::Kind::danger, [safe, id]
                      {
                          if (safe != nullptr)
                          {
                              safe->engine.removePad (id);
                              safe->rebuild();
                          }
                      } },
                    { "Cancel", PushButton::Kind::ghost, {} },
                    { "Save", PushButton::Kind::primary, [safe, raw, id]
                      {
                          if (safe != nullptr)
                          {
                              safe->engine.updatePad (raw->settings);
                              safe->rebuild();
                              if (raw->hotkeyChanged && safe->setPadHotkey)
                                  if (const auto problem = safe->setPadHotkey (id, raw->chord); problem.isNotEmpty())
                                      juce::MessageManager::callAsync ([safe, problem]
                                      {
                                          if (safe != nullptr)
                                              safe->dialogs.message ("Hotkey not set", problem + "\n\nThe other settings were saved.");
                                      });
                          }
                      } } });
}

void SoundboardPanel::paint (juce::Graphics& g)
{
    if (dragOver)
    {
        g.setColour (col (Role::accent).withAlpha (0.12f));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), metrics().radiusCard);
        g.setColour (col (Role::accent));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), metrics().radiusCard, 2.0f);
    }
}

void SoundboardPanel::resized()
{
    const auto& m = metrics();
    card.setBounds (getLocalBounds());
    auto titleRow = card.getTitleBounds();
    stopButton.setBounds (titleRow.removeFromRight (stopButton.getIdealWidth()).withSizeKeepingCentre (stopButton.getIdealWidth(), m.rowHeight));
    titleRow.removeFromRight (m.space2);
    addButton.setBounds (titleRow.removeFromRight (addButton.getIdealWidth()).withSizeKeepingCentre (addButton.getIdealWidth(), m.rowHeight));

    auto content = card.getContentBounds();
    // Favorites: pinned at the top.
    const bool showFavs = ! tiles.isEmpty();
    favCaption.setVisible (showFavs);
    favHint.setVisible (showFavs && favTiles.isEmpty());
    if (showFavs)
    {
        auto capLine = content.removeFromTop (m.captionHeight);
        favCaption.setBounds (capLine.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (Theme::get().mono (m.fontSmall, true), favCaption.getText()) + m.space4));
        favHint.setBounds (capLine);
        content.removeFromTop (m.space1);
        if (! favTiles.isEmpty())
        {
            const int fw = 168, fh = 48;
            const int perRow = juce::jmax (1, (content.getWidth() + m.space2) / (fw + m.space2));
            const int favRows = juce::jmin (2, (favTiles.size() + perRow - 1) / perRow);
            auto area = content.removeFromTop (favRows * (fh + m.space2));
            for (int i = 0; i < favTiles.size(); ++i)
            {
                favTiles[i]->setVisible (i < perRow * favRows);
                favTiles[i]->setBounds (area.getX() + (i % perRow) * (fw + m.space2), area.getY() + (i / perRow) * (fh + m.space2), fw, fh);
            }
        }
        content.removeFromTop (m.space2);
    }
    hint.setBounds (content.removeFromTop (tiles.isEmpty() ? m.inputHeight * 2 : 0));
    viewport.setBounds (content);

    const int width = content.getWidth() - viewport.getScrollBarThickness();
    const int cols = std::max (1, (width + m.space3) / (m.padMinWidth + m.space3));
    const int w = (width - (cols - 1) * m.space3) / cols;
    const int rows = (tiles.size() + cols - 1) / cols;
    grid.setSize (width, std::max (content.getHeight(), rows * (m.padHeight + m.space3)));
    for (int i = 0; i < tiles.size(); ++i)
        tiles[i]->setBounds ((i % cols) * (w + m.space3), (i / cols) * (m.padHeight + m.space3), w, m.padHeight);
}

} // namespace vc::ui
