#pragma once

// Design tokens. GUI-free (plain 0xAARRGGBB integers) so the palette logic,
// persistence and contrast rules are unit-tested in vc_core. The UI layer
// converts them to juce::Colour. Nothing in the UI may hard-code a colour,
// radius or spacing value: everything comes from here.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace vc::theme {

using Argb = std::uint32_t;

enum class Mode { dark, light, highContrast };

/** Node category hues (Graph editor node outlines and icons, the add-node
    menu). One per registry category (NodeRegistry: "IO", "EQ", ...). */
enum class NodeHue { io, eq, mix, source, dynamics, pitch, utility, space, modulation, character, cleanup, neural,
                     trigger, action, subgraph, control, spatial, count };

/** Registry category name -> hue ("Internal" / unknown -> io). */
NodeHue nodeHueFor (const std::string& category) noexcept;

/** Colour roles. */
struct Palette
{
    Argb window, panel, raised, hover, divider;
    Argb text, textSecondary, textDisabled;
    Argb accent, accentText;      // accentText = text drawn ON the accent colour
    Argb success, warning, danger;
    Argb focusRing;
    Argb meterLow, meterMid, meterHigh, meterBackground;
    // Track identity colours (Mixer rows, clip blocks, chain cards)
    Argb trackMic, trackSoundboard, trackOutput;
    Argb scrim;                   // modal backdrop (with alpha)
    Argb shadow;                  // drop shadows (with alpha)
    Argb brandA, brandB, brandC;  // the "add effect" gradient + brand mark
    Argb onColour;                // icons/handles drawn on top of saturated colour (gradients, the colour picker)
    Argb onColourOutline;         // outline that keeps a handle visible on light colours
    // Node category hues, indexed by NodeHue (>= 3:1 against the panel in every mode)
    std::array<Argb, (std::size_t) NodeHue::count> nodeHues {};
};

/**
    Shape, spacing, typography and layout tokens (px at 100 % UI scale; the UI
    scale setting multiplies everything). Views take every size from here, so a
    restyle is a token change (see docs/DESIGN.md).
*/
struct Metrics
{
    // Shape
    float radiusControl = 6.0f;
    float radiusCard = 10.0f;
    float radiusPill = 999.0f;     // fully rounded (chips, badges)
    float divider = 1.0f;
    float focusRingWidth = 1.5f;

    // Spacing scale
    int space0 = 2, space1 = 4, space2 = 8, space3 = 12, space4 = 16, space5 = 24, space6 = 32;

    // Typography (family: "" = system UI font, Segoe UI on Windows)
    std::string fontFamily;
    std::string fontFamilyMono;    // "" = platform monospace
    float fontTiny = 10.5f, fontSmall = 12.0f, fontBody = 13.5f, fontTitle = 16.0f, fontDisplay = 22.0f;

    // Icons
    float iconSmall = 14.0f, iconMedium = 18.0f, iconLarge = 26.0f;

    // Controls
    int rowHeight = 28;            // standard control height
    int inputHeight = 30;          // text fields, dropdowns
    int iconButton = 28;           // square icon buttons
    int captionHeight = 18;        // small caps captions above a control
    int labelColumn = 120;         // form label column width

    // Window shell
    int windowWidth = 1180, windowHeight = 760, windowMinWidth = 900, windowMinHeight = 600;
    int topBarHeight = 52;
    int statusBarHeight = 30;
    int sideStripWidth = 150;      // master strip (meters + master fader)
    int brandWidth = 170;
    int bannerHeight = 56;
    int chipWidth = 92;            // top-bar toggle chips
    int meterWidth = 26;

    // Dialogs
    int dialogMinWidth = 360, dialogTitleHeight = 56, dialogFooterHeight = 64, dialogButtonMinWidth = 96;
    int settingsWidth = 640, settingsBodyHeight = 600, tabsHeight = 34;

    // Mixer
    int trackHeaderWidth = 260;
    int trackRowMin = 104, trackRowMax = 210;
    // Clip blocks: tinted fill = track hue with saturation x clipSat* and HSV value clipFill*
    float clipFillDark = 0.27f, clipFillLight = 0.97f;
    float clipSatDark = 0.6f, clipSatLight = 0.2f;
    int mixerSidePanelMin = 220, mixerSidePanelMax = 320, latencyCardMax = 380;

    // Voice
    int chainColumnMin = 280, chainColumnMax = 360;
    int chainRowHeight = 54, chainEndpointHeight = 30, chainConnectorGap = 10;
    int knobWidth = 92, knobHeight = 104;
    int eqBandStripMin = 200, eqBandStripMax = 300;

    // Soundboard: pad tiles (colour = soundboard track hue rotated by colour index x padHueStep)
    int padMinWidth = 172, padHeight = 112, padNumberBadge = 18;
    float padHueStep = 0.11f;
    int padEditorWidth = 580, padEditorWaveHeight = 150, trimHandleWidth = 10;

    // Library strip (Voice view) and effect catalogue
    int libraryStripHeight = 40, libraryChipMaxWidth = 180;
    int catalogueWidth = 560, catalogueHeight = 480, catalogueRowHeight = 50;

    // Graph
    float graphNodeWidth = 132.0f, graphNodeHeight = 56.0f, graphGrid = 24.0f;
    int graphInspectorWidth = 300;
    float graphPortRadius = 5.5f, graphPortHit = 11.0f, graphWireWidth = 1.8f, graphZoomMin = 0.35f, graphZoomMax = 1.6f, graphMinTextPx = 9.0f,
          graphFitMinZoom = 0.55f;   // Fit never shrinks nodes below this (wide graphs: pan for the rest)
};

/** Initial value of the custom accent picker. */
constexpr Argb defaultCustomAccent = 0xFF5B8CFFu;

struct AccentPreset
{
    std::string id, name;
    Argb dark, light;    // tuned per base mode
};

/** Built-in accents: studio red (default), blue, violet, teal, green, orange, pink. */
const std::vector<AccentPreset>& accentPresets();

/** Full set of tokens for a mode + accent. `customAccent` is used when accentId == "custom". */
struct Tokens
{
    Mode mode = Mode::dark;
    std::string accentId = "red";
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
