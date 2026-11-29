#pragma once

// Design tokens. GUI-free (plain 0xAARRGGBB integers) so the palette logic,
// persistence and contrast rules are unit-tested in vc_core. The UI layer
// converts them to juce::Colour. Nothing in the UI may hard-code a colour,
// radius or spacing value: everything comes from here.

#include <cstdint>
#include <string>
#include <vector>

namespace vc::theme {

using Argb = std::uint32_t;

enum class Mode { dark, light, highContrast };

/** Colour roles. */
struct Palette
{
    Argb window, panel, raised, hover, divider;
    Argb text, textSecondary, textDisabled;
    Argb accent, accentText;      // accentText = text drawn ON the accent colour
    Argb success, warning, danger;
    Argb focusRing;
    Argb meterLow, meterMid, meterHigh, meterBackground;
};

/** Shape and spacing tokens (px at 100% scale). */
struct Metrics
{
    float radiusControl = 6.0f;
    float radiusCard = 10.0f;
    float divider = 1.0f;
    int space1 = 4, space2 = 8, space3 = 12, space4 = 16, space5 = 24;
    int rowHeight = 28;            // standard control height
    int trackHeaderWidth = 260;
    float fontSmall = 12.0f, fontBody = 13.5f, fontTitle = 16.0f, fontDisplay = 22.0f;
};

struct AccentPreset
{
    std::string id, name;
    Argb dark, light;    // tuned per base mode
};

/** Built-in accents: blue (default), violet, teal, green, orange, pink. */
const std::vector<AccentPreset>& accentPresets();

/** Full set of tokens for a mode + accent. `customAccent` is used when accentId == "custom". */
struct Tokens
{
    Mode mode = Mode::dark;
    std::string accentId = "blue";
    Palette colours {};
    Metrics metrics {};
};

Tokens makeTokens (Mode mode, const std::string& accentId, Argb customAccent = 0xFF5B8CFF);

const char* modeId (Mode m) noexcept;           // "dark", "light", "high_contrast"
Mode modeFromId (const std::string& id) noexcept; // unknown -> dark

// --- colour maths (used by tests and by the UI for hover/pressed states) ---
double relativeLuminance (Argb c) noexcept;
double contrastRatio (Argb a, Argb b) noexcept;     // WCAG 2.x, 1..21
Argb mix (Argb a, Argb b, float t) noexcept;          // linear blend in sRGB space
Argb withAlpha (Argb c, float alpha) noexcept;
/** Best readable text colour (near-white or near-black) for a background. */
Argb readableOn (Argb background) noexcept;

/** "#RRGGBB" <-> Argb (alpha forced to FF). Returns false on bad input. */
bool parseHex (const std::string& s, Argb& out) noexcept;
std::string toHex (Argb c);

} // namespace vc::theme
