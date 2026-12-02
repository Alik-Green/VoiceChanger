#include "ThemeTokens.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vc::theme {

namespace {

constexpr Argb rgb (std::uint32_t v) noexcept { return 0xFF000000u | v; }

int channel (Argb c, int shift) noexcept { return (int) ((c >> shift) & 0xFFu); }

Argb pack (int a, int r, int g, int b) noexcept
{
    auto cl = [] (int v) { return (std::uint32_t) std::clamp (v, 0, 255); };
    return (cl (a) << 24) | (cl (r) << 16) | (cl (g) << 8) | cl (b);
}

Palette darkPalette()
{
    Palette p {};
    // "Studio" charcoal (v0.6): neutral greys like hardware, LED green / amber / red.
    p.window = rgb (0x141416);
    p.panel = rgb (0x1C1C1F);
    p.raised = rgb (0x252529);
    p.hover = rgb (0x2E2E33);
    p.divider = rgb (0x2F2F35);
    p.text = rgb (0xEDEDEF);
    p.textSecondary = rgb (0x9C9CA4);
    p.textDisabled = rgb (0x5A5A62);
    p.success = rgb (0x34C759);
    p.warning = rgb (0xF5B800);
    p.danger = rgb (0xFF5A52);
    p.meterBackground = rgb (0x0E0E10);
    return p;
}

Palette lightPalette()
{
    Palette p {};
    p.window = rgb (0xF3F4F7);
    p.panel = rgb (0xFFFFFF);
    p.raised = rgb (0xF7F8FA);
    p.hover = rgb (0xE9EBF0);
    p.divider = rgb (0xDADDE4);
    p.text = rgb (0x1B1D22);
    p.textSecondary = rgb (0x5F6572);
    p.textDisabled = rgb (0xA4A9B3);
    p.success = rgb (0x0F7B4A);   // AA (>= 4.5:1) as text on every light surface
    p.warning = rgb (0x8F5B00);
    p.danger = rgb (0xC42B2B);
    p.meterBackground = rgb (0xE4E6EB);
    return p;
}

Palette highContrastPalette()
{
    Palette p {};
    p.window = rgb (0x000000);
    p.panel = rgb (0x0A0A0A);
    p.raised = rgb (0x161616);
    p.hover = rgb (0x2A2A2A);
    p.divider = rgb (0xFFFFFF);
    p.text = rgb (0xFFFFFF);
    p.textSecondary = rgb (0xE0E0E0);
    p.textDisabled = rgb (0x9A9A9A);
    p.success = rgb (0x4CFF9F);
    p.warning = rgb (0xFFD34D);
    p.danger = rgb (0xFF6B6B);
    p.meterBackground = rgb (0x000000);
    return p;
}

} // namespace

const std::vector<AccentPreset>& accentPresets()
{
    static const std::vector<AccentPreset> presets {
        { "red", "Studio red", rgb (0xE5484D), rgb (0xC42B2B) },
        { "blue", "Blue", rgb (0x5B8CFF), rgb (0x2F6BEB) },
        { "violet", "Violet", rgb (0x9B7BFF), rgb (0x7048E8) },
        { "teal", "Teal", rgb (0x2EC4B6), rgb (0x0B7A70) },
        { "green", "Green", rgb (0x4CC771), rgb (0x17773A) },
        { "orange", "Orange", rgb (0xFF9548), rgb (0xA84E0C) },
        { "pink", "Pink", rgb (0xFF6FAE), rgb (0xC9387A) },
    };
    return presets;
}

Tokens makeTokens (Mode mode, const std::string& accentId, Argb customAccent)
{
    Tokens t;
    t.mode = mode;
    t.colours = mode == Mode::light ? lightPalette() : mode == Mode::highContrast ? highContrastPalette() : darkPalette();

    Argb accent = 0;
    for (const auto& a : accentPresets())
        if (a.id == accentId)
            accent = mode == Mode::light ? a.light : a.dark;

    if (accent == 0 && accentId == "custom")
        accent = customAccent | 0xFF000000u;
    t.accentId = accent != 0 ? accentId : "red";
    if (accent == 0)
        accent = mode == Mode::light ? accentPresets()[0].light : accentPresets()[0].dark;

    if (mode == Mode::highContrast)
    {
        // Keep the hue but guarantee strong contrast against black.
        while (contrastRatio (accent, t.colours.panel) < 7.0)
            accent = mix (accent, rgb (0xFFFFFF), 0.15f);
    }
    else
    {
        // Custom accents that vanish into the background are nudged.
        const Argb towards = mode == Mode::light ? rgb (0x000000) : rgb (0xFFFFFF);
        for (int i = 0; i < 10 && contrastRatio (accent, t.colours.panel) < 3.0; ++i)
            accent = mix (accent, towards, 0.15f);
    }

    t.colours.accent = accent;
    t.colours.accentText = readableOn (accent);
    t.colours.focusRing = mode == Mode::highContrast ? rgb (0xFFFF00) : withAlpha (accent, 0.85f);
    t.colours.meterLow = t.colours.success;
    t.colours.meterMid = t.colours.warning;
    t.colours.meterHigh = t.colours.danger;

    // Track identity hues: same hue in every mode, tuned for contrast.
    if (mode == Mode::light)
    {
        t.colours.trackMic = rgb (0x6D5BD9);
        t.colours.trackSoundboard = rgb (0xC9701F);
        t.colours.trackOutput = rgb (0x16878F);
    }
    else
    {
        t.colours.trackMic = rgb (0x8B7CF6);
        t.colours.trackSoundboard = rgb (0xF59E5B);
        t.colours.trackOutput = rgb (0x4FC3C9);
    }
    t.colours.scrim = withAlpha (rgb (0x000000), mode == Mode::light ? 0.28f : 0.5f);
    t.colours.shadow = withAlpha (rgb (0x000000), mode == Mode::light ? 0.12f : 0.25f);
    t.colours.brandA = rgb (0xFF5D5D);
    t.colours.brandB = rgb (0x3DD68C);
    t.colours.brandC = rgb (0x5B8CFF);
    t.colours.onColour = rgb (0xFFFFFF);
    t.colours.onColourOutline = withAlpha (rgb (0x000000), 0.5f);

    // Node category hues: one base hue per category, nudged per mode until it
    // reads against the panel (3:1, 4.5:1 in high contrast).
    {
        constexpr std::array<Argb, (std::size_t) NodeHue::count> base {
            0xFF98A2B3u,   // io: slate
            0xFF5B8CFFu,   // eq: blue
            0xFF4FC3C9u,   // mix: teal
            0xFFF59E5Bu,   // source: orange (soundboard)
            0xFFF2C14Eu,   // dynamics: amber
            0xFFA98BFAu,   // pitch: violet
            0xFF8FB7A2u,   // utility: sage
            0xFF5CB8F2u,   // space: sky
            0xFFF07BB8u,   // modulation: pink
            0xFFFF6B6Bu,   // character: red
            0xFF3DD68Cu,   // cleanup: green
            0xFFC792EAu,   // neural: lavender
            0xFFC8E05Au,   // trigger: lime (events, detectors)
            0xFFFF8F6Bu,   // action: coral (does something in the app)
            0xFFD9C3A5u,   // subgraph: sand
            0xFFE879F9u,   // control: fuchsia (value wires, D40)
            0xFF818CF8u    // spatial: indigo (3D sound, stereo)
        };
        const double need = mode == Mode::highContrast ? 4.5 : 3.0;
        const Argb towards = mode == Mode::light ? rgb (0x000000) : rgb (0xFFFFFF);
        for (std::size_t i = 0; i < base.size(); ++i)
        {
            Argb c = base[i];
            if (mode == Mode::light)
                c = mix (c, rgb (0x000000), 0.18f);   // light mode: deeper shades read better on white
            for (int k = 0; k < 12 && contrastRatio (c, t.colours.panel) < need; ++k)
                c = mix (c, towards, 0.12f);
            t.colours.nodeHues[i] = c;
        }
    }

    if (mode == Mode::highContrast)
    {
        t.metrics.divider = 1.5f;
    }
    return t;
}

NodeHue nodeHueFor (const std::string& c) noexcept
{
    if (c == "EQ") return NodeHue::eq;
    if (c == "Mix") return NodeHue::mix;
    if (c == "Source") return NodeHue::source;
    if (c == "Dynamics") return NodeHue::dynamics;
    if (c == "Pitch") return NodeHue::pitch;
    if (c == "Utility") return NodeHue::utility;
    if (c == "Space") return NodeHue::space;
    if (c == "Modulation") return NodeHue::modulation;
    if (c == "Character") return NodeHue::character;
    if (c == "Cleanup") return NodeHue::cleanup;
    if (c == "Effect") return NodeHue::neural;
    if (c == "Trigger") return NodeHue::trigger;
    if (c == "Action") return NodeHue::action;
    if (c == "Subgraph") return NodeHue::subgraph;
    if (c == "Control") return NodeHue::control;
    if (c == "Spatial" || c == "Stereo") return NodeHue::spatial;
    return NodeHue::io;
}

const char* modeId (Mode m) noexcept
{
    switch (m)
    {
        case Mode::light: return "light";
        case Mode::highContrast: return "high_contrast";
        case Mode::dark: break;
    }
    return "dark";
}

Mode modeFromId (const std::string& id) noexcept
{
    if (id == "light") return Mode::light;
    if (id == "high_contrast") return Mode::highContrast;
    return Mode::dark;
}

double relativeLuminance (Argb c) noexcept
{
    auto lin = [] (int v)
    {
        const double s = v / 255.0;
        return s <= 0.04045 ? s / 12.92 : std::pow ((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin (channel (c, 16)) + 0.7152 * lin (channel (c, 8)) + 0.0722 * lin (channel (c, 0));
}

double contrastRatio (Argb a, Argb b) noexcept
{
    const double la = relativeLuminance (a), lb = relativeLuminance (b);
    return (std::max (la, lb) + 0.05) / (std::min (la, lb) + 0.05);
}

Argb mix (Argb a, Argb b, float t) noexcept
{
    auto m = [t] (int x, int y) { return (int) std::lround (x + (y - x) * t); };
    return pack (m (channel (a, 24), channel (b, 24)), m (channel (a, 16), channel (b, 16)),
                 m (channel (a, 8), channel (b, 8)), m (channel (a, 0), channel (b, 0)));
}

Argb withAlpha (Argb c, float alpha) noexcept
{
    return (c & 0x00FFFFFFu) | ((std::uint32_t) std::clamp ((int) std::lround (alpha * 255.0f), 0, 255) << 24);
}

Argb readableOn (Argb background) noexcept
{
    // Prefer a soft black; fall back to pure black when that is what it takes to
    // reach AA (4.5:1). max(white, pure black) is >= 4.58:1 for ANY colour.
    const Argb white = rgb (0xFFFFFF), softBlack = rgb (0x111216), black = rgb (0x000000);
    const double w = contrastRatio (white, background);
    const double sb = contrastRatio (softBlack, background);
    if (w >= sb)
        return w >= 4.5 || w >= contrastRatio (black, background) ? white : black;
    return sb >= 4.5 ? softBlack : black;
}

bool parseHex (const std::string& s, Argb& out) noexcept
{
    std::string h = s;
    if (! h.empty() && h[0] == '#')
        h.erase (0, 1);
    if (h.size() != 6)
        return false;
    std::uint32_t v = 0;
    for (char ch : h)
    {
        v <<= 4;
        if (ch >= '0' && ch <= '9') v |= (std::uint32_t) (ch - '0');
        else if (ch >= 'a' && ch <= 'f') v |= (std::uint32_t) (ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') v |= (std::uint32_t) (ch - 'A' + 10);
        else return false;
    }
    out = 0xFF000000u | v;
    return true;
}

std::string toHex (Argb c)
{
    char buf[8];
    std::snprintf (buf, sizeof (buf), "#%06X", (unsigned) (c & 0xFFFFFFu));
    return buf;
}

} // namespace vc::theme
