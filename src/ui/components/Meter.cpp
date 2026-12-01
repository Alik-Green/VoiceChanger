#include "Meter.h"

#include "ui/theme/Theme.h"

namespace vc::ui {

namespace {
constexpr float releaseDbPerFrame = 0.7f;   // ~20 dB/s at 30 fps
constexpr int holdFramesTotal = 45;         // 1.5 s
} // namespace

Meter::Meter (Orientation o, bool s) : orientation (o), stereo (s)
{
    setInterceptsMouseClicks (true, false);
}

void Meter::Channel::push (float linear)
{
    const float db = LevelMeter::toDecibels (linear);
    displayDb = db > displayDb ? db : juce::jmax (db, displayDb - releaseDbPerFrame);
    if (db >= holdDb)
    {
        holdDb = db;
        holdFrames = holdFramesTotal;
    }
    else if (--holdFrames <= 0)
    {
        holdDb = juce::jmax (-100.0f, holdDb - releaseDbPerFrame * 1.5f);
    }
    if (linear >= 1.0f)
        clipped = true;
}

void Meter::tick()
{
    if (source == nullptr)
        return;
    const float l = source->left.readAndReset(), r = source->right.readAndReset();
    const auto before = std::make_tuple (left.displayDb, right.displayDb, left.holdDb, right.holdDb);
    left.push (stereo ? l : juce::jmax (l, r));
    right.push (r);
    if (before != std::make_tuple (left.displayDb, right.displayDb, left.holdDb, right.holdDb))
        repaint();
}

void Meter::setDemoLevels (float leftDb, float rightDb)
{
    left.displayDb = leftDb;
    right.displayDb = rightDb;
    left.holdDb = leftDb + 4.0f;
    right.holdDb = rightDb + 3.0f;
    repaint();
}

void Meter::mouseDown (const juce::MouseEvent&)
{
    left.clipped = right.clipped = false;
    repaint();
}

void Meter::paintBar (juce::Graphics& g, juce::Rectangle<float> r, const Channel& ch) const
{
    // Segmented LEDs (green to -12 dB, amber to -3 dB, red above), unlit
    // segments a dim version of their zone colour, like a hardware meter.
    const bool vertical = orientation == Orientation::vertical;
    g.setColour (col (Role::meterBackground));
    g.fillRoundedRectangle (r, 1.5f);
    const float length = vertical ? r.getHeight() : r.getWidth();
    const float thick = vertical ? r.getWidth() : r.getHeight();
    // Chunky, almost square blocks like a hardware LED ladder.
    const float seg = thick < 5.0f ? 3.0f : juce::jlimit (3.0f, 9.0f, juce::jmin (thick * 0.75f, length / 14.0f));
    const float gap = seg >= 6.0f ? 3.0f : seg >= 4.0f ? 2.0f : 1.0f;
    const int count = juce::jmax (1, (int) ((length + gap) / (seg + gap)));
    const float step = (length + gap) / (float) count;
    const float lit = proportion (ch.displayDb) * (float) count;
    const int holdSeg = ch.holdDb > floorDb ? juce::jlimit (0, count - 1, (int) (proportion (ch.holdDb) * (float) count)) : -1;
    const bool hc = Theme::get().mode() == theme::Mode::highContrast;
    for (int i = 0; i < count; ++i)
    {
        const float db = floorDb + (-floorDb) * ((float) i + 0.5f) / (float) count;
        const auto zone = db > -3.0f ? col (Role::danger) : db > -12.0f ? col (Role::warning) : col (Role::success);
        const bool on = (float) i < lit || i == holdSeg;
        g.setColour (on ? zone : zone.withAlpha (hc ? 0.22f : 0.12f));
        const float a = (float) i * step;
        auto cell = vertical ? juce::Rectangle<float> (r.getX(), r.getBottom() - a - (step - gap), thick, step - gap)
                             : juce::Rectangle<float> (r.getX() + a, r.getY(), step - gap, thick);
        g.fillRoundedRectangle (cell, juce::jmin (1.0f, (step - gap) * 0.3f));
    }
}

void Meter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    const bool vertical = orientation == Orientation::vertical;
    const float gap = 2.0f;

    if (showClip)
    {
        auto clipArea = vertical ? r.removeFromTop (5.0f) : r.removeFromRight (5.0f);
        r.removeFromTop (vertical ? gap : 0.0f);
        const bool clipped = left.clipped || right.clipped;
        g.setColour (clipped ? col (Role::danger) : col (Role::meterBackground));
        g.fillRoundedRectangle (clipArea, 1.5f);
    }

    juce::Rectangle<float> scaleArea;
    if (showScale && vertical)
    {
        scaleArea = r.removeFromRight ((float) scaleWidth);
        r.removeFromBottom (6.0f);   // room for the "-60" label
    }

    if (stereo)
    {
        auto a = vertical ? r.removeFromLeft ((r.getWidth() - gap) * 0.5f) : r.removeFromTop ((r.getHeight() - gap) * 0.5f);
        vertical ? r.removeFromLeft (gap) : r.removeFromTop (gap);
        paintBar (g, a, left);
        paintBar (g, r, right);
    }
    else
    {
        paintBar (g, r, left);
    }

    if (! scaleArea.isEmpty())
    {
        g.setFont (Theme::get().tiny());
        for (float db : { 0.0f, -6.0f, -12.0f, -18.0f, -24.0f, -36.0f, -48.0f, -60.0f })
        {
            const float y = r.getBottom() - r.getHeight() * proportion (db);
            g.setColour (col (Role::divider));
            g.fillRect (scaleArea.getX() + 1.0f, y, 3.0f, 1.0f);
            g.setColour (col (Role::textSecondary));
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (scaleArea.getX() + 5.0f, y - 6.0f,
                                                                           scaleArea.getWidth() - 5.0f, 12.0f),
                        juce::Justification::centredLeft, false);
        }
    }
}

//==============================================================================
juce::String Meter::describeLevels() const
{
    auto db = [] (const Channel& c)
    {
        return c.displayDb <= floorDb ? juce::String ("silent") : juce::String (juce::roundToInt (c.displayDb)) + " dB";
    };
    juce::String s = stereo ? "Left " + db (left) + ", right " + db (right) : db (left);
    if (left.clipped || (stereo && right.clipped))
        s << " (clipped)";
    return s;
}

namespace {
class MeterValue final : public juce::AccessibilityTextValueInterface
{
public:
    explicit MeterValue (const Meter& m) : meter (m) {}
    bool isReadOnly() const override { return true; }
    juce::String getCurrentValueAsString() const override { return meter.describeLevels(); }
    void setValueAsString (const juce::String&) override {}

private:
    const Meter& meter;
};
} // namespace

std::unique_ptr<juce::AccessibilityHandler> Meter::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (
        *this, juce::AccessibilityRole::progressBar, juce::AccessibilityActions(),
        juce::AccessibilityHandler::Interfaces { std::make_unique<MeterValue> (*this) });
}

} // namespace vc::ui
