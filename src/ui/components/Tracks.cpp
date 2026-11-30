#include "Tracks.h"

#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
juce::String fmtDb (double db)
{
    if (db <= -59.95)
        return "-inf dB";
    return (db > 0.05 ? "+" : "") + juce::String (db, 1) + " dB";
}
} // namespace

RowHeader::RowHeader (juce::String n, Icon i, Role c) : name (std::move (n)), icon (i), colourRole (c)
{
    mute.setClickingTogglesState (true);
    mute.setOnColourRole ((int) Role::danger);
    addAndMakeVisible (mute);
    levelMeter.setShowScale (false);
    addAndMakeVisible (levelMeter);
    level.formatter = fmtDb;
    level.setDoubleClickReturnValue (true, 0.0);
    level.onValueChange = [this] { levelText.setText (fmtDb (level.getValue())); };
    levelText.setText (fmtDb (0.0));
    levelText.setJustification (juce::Justification::centredRight);
    addAndMakeVisible (level);
    addAndMakeVisible (levelText);
}

void RowHeader::setAccessory (juce::Component* c)
{
    accessory = c;
    level.setVisible (c == nullptr);
    levelText.setVisible (c == nullptr);
    if (c != nullptr)
        addAndMakeVisible (c);
    resized();
}

void RowHeader::setMeterUnavailable (const juce::String& why)
{
    meterNote = why;
    levelMeter.setAlpha (why.isEmpty() ? 1.0f : 0.35f);
    levelMeter.setTooltip (why);
}

void RowHeader::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    const auto& m = t.m();
    auto r = getLocalBounds().toFloat().reduced ((float) m.space1);
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (r, m.radiusCard);
    if (selected)
    {
        g.setColour (col (Role::accent));
        g.drawRoundedRectangle (r.reduced (m.focusRingWidth * 0.5f), m.radiusCard, m.focusRingWidth);
    }
    // Colour tab on the left edge.
    g.setColour (col (colourRole));
    g.fillRoundedRectangle (r.withWidth ((float) m.space1).reduced (0.0f, (float) m.space3), (float) m.space1 * 0.5f);

    auto top = contentArea().removeFromTop (m.rowHeight);
    if (mute.isVisible())
        top.removeFromRight (m.iconButton + m.space1);
    drawIcon (g, icon, top.removeFromLeft ((int) m.iconMedium).toFloat().withSizeKeepingCentre (m.iconMedium, m.iconMedium),
              col (Role::textSecondary));
    top.removeFromLeft (m.space2);
    g.setColour (col (Role::text));
    g.setFont (t.body (true));
    g.drawFittedText (name, top.removeFromTop (subtitle.isEmpty() ? m.rowHeight : m.rowHeight / 2 + 2),
                      juce::Justification::centredLeft, 1, 1.0f);
    if (subtitle.isNotEmpty())
    {
        g.setColour (col (Role::textSecondary));
        g.setFont (t.small());
        g.drawFittedText (subtitle, top, juce::Justification::centredLeft, 1, 1.0f);
    }
}

juce::Rectangle<int> RowHeader::contentArea() const
{
    // Name row + meter + fader, vertically centred in tall rows.
    const auto& m = metrics();
    const int h = m.rowHeight * 2 + m.space1 * 2 + m.space3;
    auto r = getLocalBounds().reduced (m.space4, m.space3);
    return r.withSizeKeepingCentre (r.getWidth(), juce::jmin (r.getHeight(), h));
}

void RowHeader::resized()
{
    const auto& m = metrics();
    auto r = contentArea();
    auto top = r.removeFromTop (m.rowHeight);
    if (mute.isVisible())
        mute.setBounds (top.removeFromRight (m.iconButton));
    r.removeFromTop (m.space1);
    levelMeter.setBounds (r.removeFromTop (m.space3));
    r.removeFromTop (m.space1);
    auto f = r.removeFromTop (m.rowHeight);
    if (accessory != nullptr)
    {
        accessory->setBounds (f);
        return;
    }
    levelText.setBounds (f.removeFromRight (m.labelColumn / 2));
    level.setBounds (f);
}

//==============================================================================
ClipBlock::ClipBlock (juce::String t, Role r, float shift) : title (std::move (t)), role (r), hueShift (shift)
{
    setInterceptsMouseClicks (false, false);
}

void ClipBlock::paint (juce::Graphics& g)
{
    const auto& th = Theme::get();
    const auto& m = th.m();
    const bool light = th.mode() == theme::Mode::light;
    const auto hue = col (role).withRotatedHue (hueShift);
    const float header = (float) (m.captionHeight + m.space1);
    auto r = getLocalBounds().toFloat().reduced (m.divider);
    const auto fill = light ? hue.withSaturation (hue.getSaturation() * m.clipSatLight).withBrightness (m.clipFillLight)
                            : hue.withSaturation (hue.getSaturation() * m.clipSatDark).withBrightness (m.clipFillDark);
    const auto ink = light ? hue.withBrightness (0.45f) : hue.withSaturation (hue.getSaturation() * 0.6f).withBrightness (0.92f);

    if (dashed)
    {
        juce::Path p;
        p.addRoundedRectangle (r, th.m().radiusControl);
        juce::Path dashedPath;
        const float dashes[] = { 5.0f, 4.0f };
        juce::PathStrokeType (1.2f).createDashedStroke (dashedPath, p, dashes, 2);
        g.setColour (col (Role::divider).brighter (0.2f));
        g.fillPath (dashedPath);
    }
    else
    {
        g.setColour (fill);
        g.fillRoundedRectangle (r, th.m().radiusControl);
        // Title strip, like a clip header.
        g.setColour (ink.withAlpha (0.18f));
        g.fillRoundedRectangle (r.withHeight (header), th.m().radiusControl);
    }

    auto content = r.reduced ((float) m.space3, 0.0f);
    g.setColour (dashed ? col (Role::textSecondary) : ink);
    g.setFont (th.small (true));
    g.drawFittedText (title, content.removeFromTop (header).toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);

    if (waveSeed != 0 && content.getHeight() > (float) m.space3)
    {
        juce::Random rnd (waveSeed);
        juce::Path wave;
        const float mid = content.getCentreY(), amp = content.getHeight() * 0.42f;
        const int n = (int) content.getWidth() / 2;
        float env = 0.3f;
        for (int i = 0; i <= n; ++i)
        {
            env = juce::jlimit (0.08f, 1.0f, env + (rnd.nextFloat() - 0.5f) * 0.25f);
            const float a = amp * env * (0.4f + 0.6f * rnd.nextFloat());
            const float x = content.getX() + (float) i * 2.0f;
            wave.addRectangle (x, mid - a, 1.2f, a * 2.0f);
        }
        g.setColour (ink.withAlpha (0.85f));
        g.fillPath (wave);
    }
    else if (body.isNotEmpty())
    {
        g.setColour (dashed ? col (Role::textSecondary) : ink.withAlpha (0.9f));
        g.setFont (th.body());
        g.drawFittedText (body, content.reduced (0.0f, (float) m.space2).toNearestInt(), juce::Justification::topLeft, 4, 1.0f);
    }
}

//==============================================================================
TrackRow::TrackRow (RowHeader& h, juce::Component& c) : header (h), content (c)
{
    addAndMakeVisible (header);
    addAndMakeVisible (content);
}

void TrackRow::paint (juce::Graphics& g)
{
    g.setColour (col (Role::divider));
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
}

void TrackRow::resized()
{
    auto r = getLocalBounds().withTrimmedBottom (1);
    header.setBounds (r.removeFromLeft (metrics().trackHeaderWidth));
    content.setBounds (r.reduced (metrics().space2, metrics().space1));
}

} // namespace vc::ui
