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
    const float rad = juce::jmin (2.0f, juce::jmin (r.getWidth(), r.getHeight()) * 0.5f);
    g.setColour (col (Role::meterBackground));
    g.fillRoundedRectangle (r, rad);

    const bool vertical = orientation == Orientation::vertical;
    const float p = proportion (ch.displayDb);
    if (p > 0.0f)
    {
        auto lit = vertical ? r.withTop (r.getBottom() - r.getHeight() * p) : r.withWidth (r.getWidth() * p);
        // Gradient across the three zones, positioned by dB so colours are stable.
        const auto start = vertical ? r.getBottomLeft() : r.getTopLeft();
        const auto end = vertical ? r.getTopLeft() : r.getTopRight();
        juce::ColourGradient grad (col (Role::success), start, col (Role::danger), end, false);
        grad.addColour (proportion (-12.0f), col (Role::success));
        grad.addColour (proportion (-6.0f), col (Role::warning));
        grad.addColour (proportion (-3.0f), col (Role::warning));
        grad.addColour (proportion (-1.0f), col (Role::danger));
        g.setGradientFill (grad);
        g.fillRoundedRectangle (lit, rad);
    }

    if (ch.holdDb > floorDb)
    {
        const float hp = proportion (ch.holdDb);
        g.setColour (ch.holdDb > -1.0f ? col (Role::danger) : col (Role::text).withAlpha (0.75f));
        if (vertical)
            g.fillRect (r.getX(), r.getBottom() - r.getHeight() * hp - 1.0f, r.getWidth(), 1.5f);
        else
            g.fillRect (r.getX() + r.getWidth() * hp - 1.0f, r.getY(), 1.5f, r.getHeight());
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
