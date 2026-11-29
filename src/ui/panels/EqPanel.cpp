#include "EqPanel.h"

#include "ui/theme/Theme.h"

#include <cmath>
#include <cstring>

namespace vc::ui {

namespace {

juce::String fmtHz (double hz)
{
    return hz >= 1000.0 ? juce::String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : juce::String ((int) std::round (hz)) + " Hz";
}

juce::String fmtDb (double db)
{
    return (db > 0.0 ? "+" : "") + juce::String (db, 1) + " dB";
}

juce::String id (int band, const char* field)
{
    return juce::String (ParametricEqNode::bandPrefix (band)) + "_" + field;
}

bool hasGain (int b) { return b != ParametricEqNode::hpf; }
bool hasQ (int b) { return b >= ParametricEqNode::peak1 && b <= ParametricEqNode::peak3; }

const char* shortName (int b)
{
    static const char* n[] = { "HP", "LS", "1", "2", "3", "HS" };
    return n[b];
}

} // namespace

//==============================================================================
juce::Rectangle<float> EqCurve::plotArea() const
{
    return getLocalBounds().toFloat().reduced (1.0f).withTrimmedLeft (34.0f).withTrimmedBottom (20.0f).withTrimmedTop (8.0f).withTrimmedRight (10.0f);
}

float EqCurve::xForFreq (float f) const
{
    const auto r = plotArea();
    return r.getX() + r.getWidth() * std::log (f / minHz) / std::log (maxHz / minHz);
}

float EqCurve::freqForX (float x) const
{
    const auto r = plotArea();
    return minHz * std::pow (maxHz / minHz, juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth()));
}

float EqCurve::yForDb (float db) const
{
    const auto r = plotArea();
    return r.getCentreY() - db / rangeDb * r.getHeight() * 0.5f;
}

float EqCurve::dbForY (float y) const
{
    const auto r = plotArea();
    return juce::jlimit (-rangeDb, rangeDb, (r.getCentreY() - y) / (r.getHeight() * 0.5f) * rangeDb);
}

juce::Point<float> EqCurve::handlePos (int band) const
{
    const float f = node->getParameter (id (band, "freq").toStdString());
    const float g = hasGain (band) ? node->getParameter (id (band, "gain").toStdString()) : 0.0f;
    return { xForFreq (f), yForDb (g) };
}

int EqCurve::bandAt (juce::Point<float> p) const
{
    if (node == nullptr)
        return -1;
    int best = -1;
    float bestD = 14.0f;
    for (int b = 0; b < ParametricEqNode::numBands; ++b)
    {
        const float d = handlePos (b).getDistanceFrom (p);
        if (d < bestD)
        {
            bestD = d;
            best = b;
        }
    }
    return best;
}

void EqCurve::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto bounds = getLocalBounds().toFloat();
    g.setColour (col (Role::window));
    g.fillRoundedRectangle (bounds, t.m().radiusControl);

    const auto r = plotArea();
    g.setFont (t.font (10.5f));

    for (float f : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f })
    {
        const float x = xForFreq (f);
        g.setColour (col (Role::divider).withAlpha (0.6f));
        g.fillRect (x, r.getY(), 1.0f, r.getHeight());
        g.setColour (col (Role::textSecondary));
        const auto label = f >= 1000.0f ? juce::String ((int) (f / 1000.0f)) + "k" : juce::String ((int) f);
        g.drawText (label, juce::Rectangle<float> (x - 20.0f, r.getBottom() + 3.0f, 40.0f, 14.0f), juce::Justification::centred);
    }
    for (float db : { -24.0f, -12.0f, 0.0f, 12.0f, 24.0f })
    {
        const float y = yForDb (db);
        g.setColour (db == 0.0f ? col (Role::textSecondary).withAlpha (0.5f) : col (Role::divider).withAlpha (0.6f));
        g.fillRect (r.getX(), y, r.getWidth(), 1.0f);
        g.setColour (col (Role::textSecondary));
        g.drawText ((db > 0 ? "+" : "") + juce::String ((int) db), juce::Rectangle<float> (0.0f, y - 7.0f, 30.0f, 14.0f),
                    juce::Justification::centredRight);
    }

    if (node == nullptr)
        return;

    const bool bypassed = node->isBypassed();
    const auto accent = bypassed ? col (Role::textDisabled) : col (Role::accent);

    juce::Path curve, fill;
    const int n = juce::jmax (64, (int) r.getWidth() / 2);
    for (int i = 0; i <= n; ++i)
    {
        const float x = r.getX() + r.getWidth() * (float) i / (float) n;
        const float db = juce::jlimit (-rangeDb - 6.0f, rangeDb + 6.0f, (float) node->responseDb (freqForX (x)));
        const float y = juce::jlimit (r.getY(), r.getBottom(), yForDb (db));
        if (i == 0)
        {
            curve.startNewSubPath (x, y);
            fill.startNewSubPath (x, yForDb (0.0f));
        }
        else
            curve.lineTo (x, y);
        fill.lineTo (x, y);
    }
    fill.lineTo (r.getRight(), yForDb (0.0f));
    fill.closeSubPath();

    g.setColour (accent.withAlpha (0.14f));
    g.fillPath (fill);
    g.setColour (accent);
    g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    for (int b = 0; b < ParametricEqNode::numBands; ++b)
    {
        const auto p = handlePos (b);
        const bool on = node->getParameter (id (b, "on").toStdString()) >= 0.5f;
        const bool sel = b == selectedBand, hov = b == hoverBand;
        const float rad = sel || hov ? 9.5f : 8.0f;
        auto circle = juce::Rectangle<float> (rad * 2.0f, rad * 2.0f).withCentre (p);
        if (on && ! bypassed)
        {
            g.setColour (accent);
            g.fillEllipse (circle);
            g.setColour (col (Role::accentText));
        }
        else
        {
            g.setColour (col (Role::panel));
            g.fillEllipse (circle);
            g.setColour (col (Role::textSecondary));
            g.drawEllipse (circle.reduced (0.75f), 1.5f);
        }
        g.setFont (t.font (9.5f, true));
        g.drawText (shortName (b), circle, juce::Justification::centred);
        if (sel)
        {
            g.setColour (col (Role::text));
            g.drawEllipse (circle.expanded (2.5f), 1.2f);
        }
    }
}

void EqCurve::mouseMove (const juce::MouseEvent& e)
{
    const int b = bandAt (e.position);
    if (b != hoverBand)
    {
        hoverBand = b;
        setMouseCursor (b >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void EqCurve::mouseDown (const juce::MouseEvent& e)
{
    dragBand = bandAt (e.position);
    if (dragBand >= 0)
    {
        selectedBand = dragBand;
        if (onBandSelected)
            onBandSelected (dragBand);
        repaint();
    }
}

void EqCurve::mouseDrag (const juce::MouseEvent& e)
{
    if (node == nullptr || dragBand < 0)
        return;
    const auto p = e.position;
    node->setParameter (id (dragBand, "freq").toStdString(), freqForX (p.x));
    if (hasGain (dragBand))
        node->setParameter (id (dragBand, "gain").toStdString(), std::round (dbForY (p.y) * 10.0f) / 10.0f);
    if (node->getParameter (id (dragBand, "on").toStdString()) < 0.5f)
        node->setParameter (id (dragBand, "on").toStdString(), 1.0f);
    repaint();
}

void EqCurve::mouseUp (const juce::MouseEvent&)
{
    dragBand = -1;
}

void EqCurve::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (node == nullptr)
        return;
    if (const int b = bandAt (e.position); b >= 0)
    {
        const auto key = id (b, "on").toStdString();
        node->setParameter (key, node->getParameter (key) >= 0.5f ? 0.0f : 1.0f);
        repaint();
    }
}

void EqCurve::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const int b = bandAt (e.position) >= 0 ? bandAt (e.position) : selectedBand;
    if (node == nullptr || b < 0 || ! hasQ (b))
        return;
    const auto key = id (b, "q").toStdString();
    node->setParameter (key, node->getParameter (key) * std::pow (1.15f, w.deltaY * 4.0f));
    repaint();
}

//==============================================================================
EqBandStrip::EqBandStrip (int b) : band (b), enable (ParametricEqNode::bandName (b))
{
    enable.onClick = [this]
    {
        if (node != nullptr)
            node->setParameter (id (band, "on").toStdString(), enable.getToggleState() ? 1.0f : 0.0f);
        if (onSelect)
            onSelect();
    };
    addAndMakeVisible (enable);

    freq = std::make_unique<Knob> ("Freq", 20.0, 20000.0, 1000.0);
    freq->setSkewForCentre (632.0);
    freq->setFormatter (fmtHz);
    freq->onChange = [this] (double v) { if (node) node->setParameter (id (band, "freq").toStdString(), (float) v); };
    addAndMakeVisible (*freq);

    if (hasGain (band))
    {
        gain = std::make_unique<Knob> ("Gain", -24.0, 24.0, 0.0, 0.1);
        gain->setFormatter (fmtDb);
        gain->onChange = [this] (double v) { if (node) node->setParameter (id (band, "gain").toStdString(), (float) v); };
        addAndMakeVisible (*gain);
    }
    if (hasQ (band))
    {
        q = std::make_unique<Knob> ("Q", 0.1, 18.0, 1.0, 0.01);
        q->setSkewForCentre (1.0);
        q->setFormatter ([] (double v) { return juce::String (v, 2); });
        q->onChange = [this] (double v) { if (node) node->setParameter (id (band, "q").toStdString(), (float) v); };
        addAndMakeVisible (*q);
    }
}

void EqBandStrip::bind (std::shared_ptr<ParametricEqNode> n)
{
    node = std::move (n);
    if (node != nullptr)
    {
        // Double-click resets to the node's own defaults.
        for (const auto& d : node->getParameterDescriptors())
        {
            if (d.id == id (band, "freq").toStdString()) freq->slider().setDoubleClickReturnValue (true, d.defaultValue);
            if (gain && d.id == id (band, "gain").toStdString()) gain->slider().setDoubleClickReturnValue (true, d.defaultValue);
            if (q && d.id == id (band, "q").toStdString()) q->slider().setDoubleClickReturnValue (true, d.defaultValue);
        }
    }
    syncFromNode();
}

void EqBandStrip::syncFromNode()
{
    if (node == nullptr)
        return;
    auto sync = [this] (Knob* k, const char* field)
    {
        if (k != nullptr && ! k->slider().isMouseButtonDown())
            k->setValue (node->getParameter (id (band, field).toStdString()));
    };
    sync (freq.get(), "freq");
    sync (gain.get(), "gain");
    sync (q.get(), "q");
    const bool on = node->getParameter (id (band, "on").toStdString()) >= 0.5f;
    enable.setToggleState (on, juce::dontSendNotification);
    for (auto* k : { freq.get(), gain.get(), q.get() })
        if (k != nullptr)
            k->setAlpha (on ? 1.0f : 0.55f);
}

void EqBandStrip::paint (juce::Graphics& g)
{
    const auto& t = Theme::get();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (col (Role::panel));
    g.fillRoundedRectangle (r, t.m().radiusCard);
    g.setColour (selected ? col (Role::accent) : col (Role::divider));
    g.drawRoundedRectangle (r, t.m().radiusCard, selected ? 1.5f : t.m().divider);
}

void EqBandStrip::resized()
{
    auto r = getLocalBounds().reduced (metrics().space2);
    enable.setBounds (r.removeFromTop (28));
    r.removeFromTop (metrics().space2);
    std::vector<Knob*> knobs;
    for (auto* k : { freq.get(), gain.get(), q.get() })
        if (k != nullptr)
            knobs.push_back (k);
    // Stack vertically when narrow, otherwise share the row.
    const int each = r.getHeight() / 3;
    for (auto* k : knobs)
        k->setBounds (r.removeFromTop (each).reduced (0, 2));
}

//==============================================================================
EqPanel::EqPanel (DialogHost& d) : dialogs (d)
{
    which.onChange = [this] (int i) { showEq (i); };
    addAndMakeVisible (which);

    bypass.setTooltip ("Bypass this EQ. A bypassed EQ (or one with every band off) is skipped entirely: bit-exact, zero latency.");
    bypass.setOnColourRole ((int) Role::warning);
    bypass.onClick = [this]
    {
        if (auto n = current())
            n->setBypassed (bypass.getToggleState());
        curve.repaint();
    };
    addAndMakeVisible (bypass);

    reset.onClick = [this]
    {
        dialogs.confirm ("Reset " + juce::String (shown == 0 ? "input" : "output") + " EQ?",
                         "All six bands go back to their defaults (off, flat).", "Reset", [this]
                         {
                             if (auto n = current())
                             {
                                 for (const auto& d : n->getParameterDescriptors())
                                     n->setParameter (d.id, d.defaultValue);
                                 n->setBypassed (false);
                             }
                             tick();
                         });
    };
    addAndMakeVisible (reset);

    latencyNote.setColourRole ((int) Role::success);
    latencyNote.setTip ("Minimum-phase IIR filters: no lookahead, no buffering. The EQ never adds latency.");
    addAndMakeVisible (latencyNote);

    curve.onBandSelected = [this] (int b) { selectBand (b); };
    addAndMakeVisible (curve);

    for (int b = 0; b < ParametricEqNode::numBands; ++b)
    {
        strips[(size_t) b] = std::make_unique<EqBandStrip> (b);
        strips[(size_t) b]->onSelect = [this, b] { selectBand (b); };
        addAndMakeVisible (*strips[(size_t) b]);
    }
    selectBand (selectedBand);
}

void EqPanel::setNodes (std::shared_ptr<ParametricEqNode> input, std::shared_ptr<ParametricEqNode> output)
{
    inputEq = std::move (input);
    outputEq = std::move (output);
    showEq (shown);
}

void EqPanel::showEq (int i)
{
    shown = juce::jlimit (0, 1, i);
    which.setSelectedIndex (shown, juce::dontSendNotification);
    curve.setNode (current());
    for (auto& s : strips)
        s->bind (current());
    lastHash = 0;
    tick();
}

void EqPanel::selectBand (int b)
{
    selectedBand = b;
    curve.setSelectedBand (b);
    for (int i = 0; i < ParametricEqNode::numBands; ++i)
        strips[(size_t) i]->setSelected (i == b);
}

void EqPanel::tick()
{
    auto n = current();
    if (n == nullptr)
        return;
    // Cheap change detection over all parameter values + bypass.
    juce::uint64 h = n->isBypassed() ? 1469598103934665603ull : 7ull;
    for (const auto& d : n->getParameterDescriptors())
    {
        const float v = n->getParameter (d.id);
        juce::uint32 bits;
        std::memcpy (&bits, &v, sizeof (bits));
        h = (h ^ bits) * 1099511628211ull;
    }
    if (h == lastHash)
        return;
    lastHash = h;
    bypass.setToggleState (n->isBypassed(), juce::dontSendNotification);
    for (auto& s : strips)
        s->syncFromNode();
    curve.repaint();
}

void EqPanel::paint (juce::Graphics&) {}

void EqPanel::resized()
{
    const auto& m = metrics();
    auto r = getLocalBounds();
    auto header = r.removeFromTop (34);
    which.setBounds (header.removeFromLeft (juce::jmin (header.getWidth() / 2, which.getIdealWidth())));
    header.removeFromLeft (m.space3);
    latencyNote.setBounds (header.removeFromLeft (110));
    reset.setBounds (header.removeFromRight (reset.getIdealWidth()));
    header.removeFromRight (m.space2);
    bypass.setBounds (header.removeFromRight (bypass.getIdealWidth()));

    r.removeFromTop (m.space3);
    const int stripH = juce::jlimit (200, 300, r.getHeight() / 2);
    auto bands = r.removeFromBottom (stripH);
    r.removeFromBottom (m.space3);
    curve.setBounds (r);

    const int w = (bands.getWidth() - (ParametricEqNode::numBands - 1) * m.space2) / ParametricEqNode::numBands;
    for (auto& s : strips)
    {
        s->setBounds (bands.removeFromLeft (w));
        bands.removeFromLeft (m.space2);
    }
}

} // namespace vc::ui
