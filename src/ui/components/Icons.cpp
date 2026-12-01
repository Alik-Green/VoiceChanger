#include "Icons.h"

namespace vc::ui {

namespace {

using P = juce::Path;
constexpr float pi = juce::MathConstants<float>::pi;

struct Shape
{
    P stroke;   // stroked with rounded caps
    P fill;     // filled
};

void line (P& p, float x1, float y1, float x2, float y2)
{
    p.startNewSubPath (x1, y1);
    p.lineTo (x2, y2);
}

void arc (P& p, float cx, float cy, float r, float a0, float a1)
{
    p.addCentredArc (cx, cy, r, r, 0.0f, a0, a1, true);
}

Shape build (Icon icon)
{
    Shape s;
    auto& k = s.stroke;
    auto& f = s.fill;

    switch (icon)
    {
        case Icon::none: break;

        case Icon::mic:
        case Icon::micOff:
            k.addRoundedRectangle (9.0f, 3.0f, 6.0f, 11.0f, 3.0f);
            arc (k, 12.0f, 11.0f, 6.0f, pi * 0.5f, pi * 1.5f);
            line (k, 12.0f, 17.0f, 12.0f, 21.0f);
            line (k, 8.5f, 21.0f, 15.5f, 21.0f);
            if (icon == Icon::micOff)
                line (k, 4.0f, 4.0f, 20.0f, 20.0f);
            break;

        case Icon::speaker:
            k.startNewSubPath (4.0f, 9.5f);
            k.lineTo (8.0f, 9.5f);
            k.lineTo (12.5f, 5.5f);
            k.lineTo (12.5f, 18.5f);
            k.lineTo (8.0f, 14.5f);
            k.lineTo (4.0f, 14.5f);
            k.closeSubPath();
            arc (k, 13.0f, 12.0f, 4.0f, pi * 0.25f, pi * 0.75f);
            arc (k, 13.0f, 12.0f, 7.5f, pi * 0.25f, pi * 0.75f);
            break;

        case Icon::power:
            arc (k, 12.0f, 13.0f, 7.5f, pi * 0.22f, pi * 1.78f);
            line (k, 12.0f, 3.5f, 12.0f, 11.5f);
            break;

        case Icon::eq:
            for (int i = 0; i < 3; ++i)
            {
                const float x = 6.0f + 6.0f * (float) i;
                line (k, x, 4.0f, x, 20.0f);
            }
            f.addEllipse (3.5f, 12.5f, 5.0f, 5.0f);
            f.addEllipse (9.5f, 6.0f, 5.0f, 5.0f);
            f.addEllipse (15.5f, 10.0f, 5.0f, 5.0f);
            break;

        case Icon::wand:
            line (k, 4.5f, 19.5f, 14.5f, 9.5f);
            line (k, 17.0f, 3.5f, 17.0f, 7.5f);
            line (k, 15.0f, 5.5f, 19.0f, 5.5f);
            line (k, 20.0f, 11.0f, 20.0f, 13.0f);
            line (k, 19.0f, 12.0f, 21.0f, 12.0f);
            line (k, 10.0f, 3.5f, 10.0f, 5.5f);
            line (k, 9.0f, 4.5f, 11.0f, 4.5f);
            break;

        case Icon::grid:
            for (int y = 0; y < 2; ++y)
                for (int x = 0; x < 2; ++x)
                    k.addRoundedRectangle (4.0f + 9.0f * (float) x, 4.0f + 9.0f * (float) y, 7.0f, 7.0f, 1.8f);
            break;

        case Icon::graph:
            k.addRoundedRectangle (3.0f, 9.0f, 6.0f, 6.0f, 1.5f);
            k.addRoundedRectangle (15.0f, 3.5f, 6.0f, 6.0f, 1.5f);
            k.addRoundedRectangle (15.0f, 14.5f, 6.0f, 6.0f, 1.5f);
            k.startNewSubPath (9.0f, 12.0f);
            k.cubicTo (12.0f, 12.0f, 12.0f, 6.5f, 15.0f, 6.5f);
            k.startNewSubPath (9.0f, 12.0f);
            k.cubicTo (12.0f, 12.0f, 12.0f, 17.5f, 15.0f, 17.5f);
            break;

        case Icon::gear:
        {
            for (int i = 0; i < 8; ++i)
            {
                const float a = (float) i * pi / 4.0f;
                line (k, 12.0f + std::cos (a) * 6.5f, 12.0f + std::sin (a) * 6.5f,
                      12.0f + std::cos (a) * 9.0f, 12.0f + std::sin (a) * 9.0f);
            }
            k.addEllipse (5.5f, 5.5f, 13.0f, 13.0f);
            k.addEllipse (9.5f, 9.5f, 5.0f, 5.0f);
            break;
        }

        case Icon::plus:
            line (k, 12.0f, 5.0f, 12.0f, 19.0f);
            line (k, 5.0f, 12.0f, 19.0f, 12.0f);
            break;

        case Icon::play:
            f.startNewSubPath (7.5f, 5.0f);
            f.lineTo (19.0f, 12.0f);
            f.lineTo (7.5f, 19.0f);
            f.closeSubPath();
            break;

        case Icon::stop:
            f.addRoundedRectangle (6.0f, 6.0f, 12.0f, 12.0f, 2.0f);
            break;

        case Icon::loop:
            arc (k, 12.0f, 12.0f, 7.0f, pi * 0.15f, pi * 1.65f);
            f.startNewSubPath (13.0f, 2.5f);
            f.lineTo (17.5f, 5.0f);
            f.lineTo (13.0f, 8.0f);
            f.closeSubPath();
            break;

        case Icon::more:
            for (int i = 0; i < 3; ++i)
                f.addEllipse (4.5f + 6.0f * (float) i, 10.5f, 3.0f, 3.0f);
            break;

        case Icon::menu:
            for (int i = 0; i < 3; ++i)
                line (k, 4.5f, 6.5f + 5.5f * (float) i, 19.5f, 6.5f + 5.5f * (float) i);
            break;

        case Icon::search:
            k.addEllipse (4.0f, 4.0f, 11.0f, 11.0f);
            line (k, 13.5f, 13.5f, 19.5f, 19.5f);
            break;

        case Icon::chevronDown:
            k.startNewSubPath (6.5f, 9.5f);
            k.lineTo (12.0f, 15.0f);
            k.lineTo (17.5f, 9.5f);
            break;

        case Icon::chevronRight:
            k.startNewSubPath (9.5f, 6.5f);
            k.lineTo (15.0f, 12.0f);
            k.lineTo (9.5f, 17.5f);
            break;

        case Icon::star:
        case Icon::starFilled:
        {
            P star;
            star.addStar ({ 12.0f, 12.5f }, 5, 4.0f, 9.0f, 0.0f);
            if (icon == Icon::starFilled) f = star; else k = star;
            break;
        }

        case Icon::close:
            line (k, 6.0f, 6.0f, 18.0f, 18.0f);
            line (k, 18.0f, 6.0f, 6.0f, 18.0f);
            break;

        case Icon::folder:
            k.startNewSubPath (3.5f, 7.0f);
            k.lineTo (3.5f, 18.5f);
            k.lineTo (20.5f, 18.5f);
            k.lineTo (20.5f, 8.5f);
            k.lineTo (11.5f, 8.5f);
            k.lineTo (9.5f, 5.5f);
            k.lineTo (3.5f, 5.5f);
            k.closeSubPath();
            break;

        case Icon::waveform:
        {
            const float h[] = { 3, 7, 12, 6, 15, 9, 4, 11, 5 };
            for (int i = 0; i < 9; ++i)
            {
                const float x = 3.5f + 2.1f * (float) i;
                line (k, x, 12.0f - h[i] * 0.5f, x, 12.0f + h[i] * 0.5f);
            }
            break;
        }

        case Icon::trigger:
            // Radar: a dot with two rings ("listening for something").
            f.addEllipse (10.0f, 10.0f, 4.0f, 4.0f);
            arc (k, 12.0f, 12.0f, 5.5f, -pi * 0.35f, pi * 0.35f);
            arc (k, 12.0f, 12.0f, 5.5f, pi * 0.65f, pi * 1.35f);
            arc (k, 12.0f, 12.0f, 9.0f, -pi * 0.3f, pi * 0.3f);
            arc (k, 12.0f, 12.0f, 9.0f, pi * 0.7f, pi * 1.3f);
            break;

        case Icon::bell:
            k.startNewSubPath (5.0f, 17.0f);
            k.lineTo (19.0f, 17.0f);
            k.lineTo (17.5f, 14.5f);
            k.lineTo (17.5f, 10.0f);
            k.cubicTo (17.5f, 3.0f, 6.5f, 3.0f, 6.5f, 10.0f);
            k.lineTo (6.5f, 14.5f);
            k.closeSubPath();
            arc (k, 12.0f, 18.5f, 2.2f, pi * 0.55f, pi * 1.45f);
            break;

        case Icon::subgraph:
            // A box holding two linked nodes.
            k.addRoundedRectangle (3.0f, 4.0f, 18.0f, 16.0f, 3.0f);
            k.addRoundedRectangle (6.5f, 8.0f, 4.0f, 4.0f, 1.0f);
            k.addRoundedRectangle (13.5f, 12.0f, 4.0f, 4.0f, 1.0f);
            line (k, 10.5f, 10.0f, 13.5f, 14.0f);
            break;

        case Icon::sine:
            k.startNewSubPath (3.0f, 12.0f);
            k.cubicTo (6.0f, 3.0f, 9.0f, 3.0f, 12.0f, 12.0f);
            k.cubicTo (15.0f, 21.0f, 18.0f, 21.0f, 21.0f, 12.0f);
            break;

        case Icon::denoise:
        {
            // Voice in the middle, the noise either side squashed to dots.
            const float h[] = { 1, 1, 5, 12, 16, 10, 4, 1, 1 };
            for (int i = 0; i < 9; ++i)
            {
                const float x = 3.5f + 2.1f * (float) i;
                line (k, x, 12.0f - h[i] * 0.5f, x, 12.0f + h[i] * 0.5f);
            }
            break;
        }

        case Icon::clock:
            k.addEllipse (3.5f, 3.5f, 17.0f, 17.0f);
            k.startNewSubPath (12.0f, 7.0f);
            k.lineTo (12.0f, 12.0f);
            k.lineTo (15.5f, 14.0f);
            break;

        case Icon::warning:
            k.startNewSubPath (12.0f, 3.5f);
            k.lineTo (21.0f, 19.5f);
            k.lineTo (3.0f, 19.5f);
            k.closeSubPath();
            line (k, 12.0f, 9.5f, 12.0f, 13.5f);
            f.addEllipse (11.0f, 15.5f, 2.0f, 2.0f);
            break;

        case Icon::check:
            k.startNewSubPath (5.0f, 12.5f);
            k.lineTo (10.0f, 17.0f);
            k.lineTo (19.0f, 7.0f);
            break;

        case Icon::palette:
            k.startNewSubPath (12.0f, 20.5f);
            k.cubicTo (6.5f, 20.5f, 3.5f, 16.5f, 3.5f, 12.0f);
            k.cubicTo (3.5f, 7.0f, 7.5f, 3.5f, 12.5f, 3.5f);
            k.cubicTo (17.0f, 3.5f, 20.5f, 6.5f, 20.5f, 10.5f);
            k.cubicTo (20.5f, 13.5f, 18.0f, 14.5f, 16.0f, 14.5f);
            k.lineTo (14.5f, 14.5f);
            k.cubicTo (13.0f, 14.5f, 12.5f, 16.0f, 13.3f, 17.2f);
            k.cubicTo (14.2f, 18.6f, 13.6f, 20.5f, 12.0f, 20.5f);
            f.addEllipse (7.0f, 10.0f, 2.6f, 2.6f);
            f.addEllipse (9.5f, 6.0f, 2.6f, 2.6f);
            f.addEllipse (14.5f, 6.5f, 2.6f, 2.6f);
            break;

        case Icon::trash:
            line (k, 4.0f, 6.5f, 20.0f, 6.5f);
            k.startNewSubPath (9.0f, 6.5f);
            k.lineTo (9.5f, 3.5f);
            k.lineTo (14.5f, 3.5f);
            k.lineTo (15.0f, 6.5f);
            k.startNewSubPath (6.0f, 6.5f);
            k.lineTo (7.0f, 20.5f);
            k.lineTo (17.0f, 20.5f);
            k.lineTo (18.0f, 6.5f);
            break;

        case Icon::copy:
            k.addRoundedRectangle (8.5f, 8.5f, 11.0f, 11.0f, 2.0f);
            k.startNewSubPath (15.5f, 8.5f);
            k.lineTo (15.5f, 6.5f);
            k.quadraticTo (15.5f, 4.5f, 13.5f, 4.5f);
            k.lineTo (6.5f, 4.5f);
            k.quadraticTo (4.5f, 4.5f, 4.5f, 6.5f);
            k.lineTo (4.5f, 13.5f);
            k.quadraticTo (4.5f, 15.5f, 6.5f, 15.5f);
            k.lineTo (8.5f, 15.5f);
            break;

        case Icon::edit:
            k.startNewSubPath (4.5f, 19.5f);
            k.lineTo (5.5f, 15.0f);
            k.lineTo (15.5f, 5.0f);
            k.lineTo (19.0f, 8.5f);
            k.lineTo (9.0f, 18.5f);
            k.closeSubPath();
            break;

        case Icon::info:
            k.addEllipse (3.5f, 3.5f, 17.0f, 17.0f);
            line (k, 12.0f, 11.0f, 12.0f, 16.5f);
            f.addEllipse (11.0f, 7.0f, 2.0f, 2.0f);
            break;

        case Icon::reset:
            arc (k, 12.0f, 12.0f, 7.5f, -pi * 0.35f, pi * 1.35f);
            f.startNewSubPath (3.5f, 4.0f);
            f.lineTo (9.5f, 4.5f);
            f.lineTo (5.0f, 9.5f);
            f.closeSubPath();
            break;

        case Icon::keyboard:
            k.addRoundedRectangle (2.5f, 6.0f, 19.0f, 12.0f, 2.0f);
            for (int i = 0; i < 5; ++i)
                f.addRectangle (5.0f + 3.0f * (float) i, 9.0f, 1.6f, 1.6f);
            line (k, 7.5f, 14.5f, 16.5f, 14.5f);
            break;

        case Icon::layers:
            k.startNewSubPath (12.0f, 4.0f);
            k.lineTo (20.5f, 8.5f);
            k.lineTo (12.0f, 13.0f);
            k.lineTo (3.5f, 8.5f);
            k.closeSubPath();
            k.startNewSubPath (3.5f, 12.5f);
            k.lineTo (12.0f, 17.0f);
            k.lineTo (20.5f, 12.5f);
            k.startNewSubPath (3.5f, 16.0f);
            k.lineTo (12.0f, 20.5f);
            k.lineTo (20.5f, 16.0f);
            break;

        case Icon::bolt:
            f.startNewSubPath (13.5f, 2.5f);
            f.lineTo (5.5f, 13.5f);
            f.lineTo (11.0f, 13.5f);
            f.lineTo (10.0f, 21.5f);
            f.lineTo (18.5f, 10.0f);
            f.lineTo (12.8f, 10.0f);
            f.closeSubPath();
            break;

        case Icon::headphones:
            arc (k, 12.0f, 13.0f, 8.0f, -pi * 0.5f, pi * 0.5f);
            k.addRoundedRectangle (3.5f, 13.0f, 4.0f, 7.0f, 1.5f);
            k.addRoundedRectangle (16.5f, 13.0f, 4.0f, 7.0f, 1.5f);
            break;

        case Icon::arrowUp:
            line (k, 12.0f, 19.0f, 12.0f, 5.0f);
            k.startNewSubPath (6.5f, 10.5f);
            k.lineTo (12.0f, 5.0f);
            k.lineTo (17.5f, 10.5f);
            break;

        case Icon::arrowDown:
            line (k, 12.0f, 5.0f, 12.0f, 19.0f);
            k.startNewSubPath (6.5f, 13.5f);
            k.lineTo (12.0f, 19.0f);
            k.lineTo (17.5f, 13.5f);
            break;
    }
    return s;
}

} // namespace

void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour c, float strokeScale)
{
    if (icon == Icon::none || area.isEmpty())
        return;

    // Cache built shapes (message thread only).
    static std::map<Icon, Shape> cache;
    auto it = cache.find (icon);
    if (it == cache.end())
        it = cache.emplace (icon, build (icon)).first;

    const float size = juce::jmin (area.getWidth(), area.getHeight());
    const auto box = area.withSizeKeepingCentre (size, size);
    const auto t = juce::AffineTransform::scale (size / 24.0f).translated (box.getX(), box.getY());

    g.setColour (c);
    if (! it->second.stroke.isEmpty())
        g.strokePath (it->second.stroke,
                      juce::PathStrokeType (juce::jmax (1.2f, 1.75f * size / 24.0f * strokeScale),
                                            juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                      t);
    if (! it->second.fill.isEmpty())
        g.fillPath (it->second.fill, t);
}

} // namespace vc::ui
