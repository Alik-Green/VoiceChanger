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

RowHeader::RowHeader (juce::String n, Icon i, juce::Colour c) : name (std::move (n)), icon (i), colour (c)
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
    auto r = getLocalBounds().toFloat().reduced (4.0f);
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (r, t.m().radiusCard);
    if (selected)
    {
        g.setColour (col (Role::accent));
        g.drawRoundedRectangle (r.reduced (0.75f), t.m().radiusCard, 1.5f);
    }
    // Colour tab on the left edge.
    g.setColour (colour);
    g.fillRoundedRectangle (r.withWidth (4.0f).reduced (0.0f, 10.0f), 2.0f);

    auto top = getLocalBounds().reduced (16, 10).removeFromTop (28);
    if (mute.isVisible())
        top.removeFromRight (34);
    drawIcon (g, icon, top.removeFromLeft (18).toFloat().withSizeKeepingCentre (17.0f, 17.0f), col (Role::textSecondary));
    top.removeFromLeft (8);
    g.setColour (col (Role::text));
    g.setFont (t.body (true));
    g.drawFittedText (name, top.removeFromTop (subtitle.isEmpty() ? 28 : 16), juce::Justification::centredLeft, 1, 1.0f);
    if (subtitle.isNotEmpty())
    {
        g.setColour (col (Role::textSecondary));
        g.setFont (t.small());
        g.drawFittedText (subtitle, top, juce::Justification::centredLeft, 1, 1.0f);
    }
}

void RowHeader::resized()
{
    auto r = getLocalBounds().reduced (16, 10);
    auto top = r.removeFromTop (28);
    if (mute.isVisible())
        mute.setBounds (top.removeFromRight (28));
    r.removeFromTop (6);
    levelMeter.setBounds (r.removeFromTop (10));
    r.removeFromTop (6);
    auto f = r.removeFromTop (26);
    if (accessory != nullptr)
    {
        accessory->setBounds (f);
        return;
    }
    levelText.setBounds (f.removeFromRight (58));
    level.setBounds (f);
}

//==============================================================================
ClipBlock::ClipBlock (juce::String t, juce::Colour c) : title (std::move (t)), hue (c)
{
    setInterceptsMouseClicks (false, false);
}

void ClipBlock::paint (juce::Graphics& g)
{
    const auto& th = Theme::get();
    const bool light = th.mode() == theme::Mode::light;
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    const auto fill = light ? hue.withSaturation (hue.getSaturation() * 0.45f).withBrightness (0.97f)
                            : hue.withSaturation (hue.getSaturation() * 0.55f).withBrightness (0.36f);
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
        g.fillRoundedRectangle (r.withHeight (22.0f), th.m().radiusControl);
    }

    auto content = r.reduced (10.0f, 0.0f);
    g.setColour (dashed ? col (Role::textSecondary) : ink);
    g.setFont (th.small (true));
    g.drawFittedText (title, content.removeFromTop (22.0f).toNearestInt(), juce::Justification::centredLeft, 1, 1.0f);

    if (waveSeed != 0 && content.getHeight() > 12.0f)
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
        g.drawFittedText (body, content.reduced (0.0f, 6.0f).toNearestInt(), juce::Justification::topLeft, 4, 1.0f);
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
    content.setBounds (r.reduced (metrics().space2, 4));
}

} // namespace vc::ui
