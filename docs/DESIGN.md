# Design system: how to restyle VoiceChanger

Every visual decision lives in **theme tokens**. Views (`src/ui/MainComponent.cpp`,
`src/ui/panels/*`) and components (`src/ui/components/*`) don't hard-code colours,
font sizes or layout sizes. They read them from the theme. To restyle the app, change
tokens and rebuild. You don't need to touch views.

```
src/ui/theme/ThemeTokens.h/.cpp   tokens (GUI-free, unit-tested): Palette, Metrics, accents
src/ui/theme/Theme.h/.cpp         singleton: col(Role), metrics(), fonts, hover/pressed helpers
src/ui/theme/VcLookAndFeel.*      maps tokens onto JUCE widgets (popups, scrollbars, focus rings)
src/ui/components/*               the design system's components (buttons, chips, meters, ...)
```

## Colours (palette)

`theme::Palette` in `ThemeTokens.h` has one field per role. Each mode builds its own palette in
`ThemeTokens.cpp`: `darkPalette()`, `lightPalette()` and `highContrastPalette()`.

| Role | Used for |
|---|---|
| `window`, `panel`, `raised`, `hover` | Surfaces from back to front |
| `divider` | Hairlines, card borders |
| `text`, `textSecondary`, `textDisabled` | Text hierarchy |
| `accent`, `accentText` | Selection, primary buttons. `accentText` is chosen for contrast automatically |
| `success`, `warning`, `danger` | Status (meters, chips, banners). The light-mode values are tuned to WCAG AA as text |
| `focusRing` | Keyboard focus (yellow in high contrast) |
| `meterLow/Mid/High`, `meterBackground` | Level meters |
| `trackMic`, `trackSoundboard`, `trackOutput` | Track identity: row tabs, clip blocks (one set for dark, one for light) |
| `scrim`, `shadow` | Modal backdrop, drop shadows (colours with alpha) |
| `brandA/B/C` | The brand gradient ("add" button) |
| `onColour`, `onColourOutline` | Handles and icons drawn on saturated colour (colour picker, gradient) |

In code, use `col (Role::panel)`. A new role means four small edits: the field in `Palette`, the
value in `makeTokens`, the enum entry in `Theme.h` and the `case` in `Theme::c()`.

**Graph node colours** (`Palette::nodeHues`, one per `NodeHue`: io, eq, mix, source, dynamics,
pitch, utility, space, modulation, character, cleanup, neural) colour node outlines, node icons and
the add-menu rows. `nodeHueFor (category)` maps a registry category to its hue (unknown →
io). A new node category needs a `NodeHue` entry, a value per theme in `makeTokens`, and a line in
`nodeHueFor`. Tests require at least 3:1 contrast against `panel` (4.5:1 in high contrast) and
distinct hues within a theme.

**Tooltips** wrap at 340 px (or the screen width) and the box is measured with the same text
layout that draws it, so long tooltips are never cut off (`VcLookAndFeel::getTooltipBounds`).

**Clip blocks** tint the track hue. The `Metrics` values `clipFillDark/Light` (brightness) and
`clipSatDark/Light` (saturation multiplier) control how strong the tint is.

## Accent

- **Presets:** `accentPresets()` in `ThemeTokens.cpp` (id, display name, dark value, light
  value). Add or remove presets there. The Settings > General swatches update automatically.
- **Custom accent:** the user picks any colour. `makeTokens` nudges it towards white or black until
  it has at least 3:1 contrast against `panel` (7:1 in high contrast).
- **Default custom colour:** `theme::defaultCustomAccent`.

## Shape (radii, strokes)

These live in `Metrics`:

- `radiusControl` (6): buttons, inputs, clip blocks.
- `radiusCard` (10): cards, dialogs, row headers.
- `radiusPill`.
- `divider` (1, or 1.5 in high contrast).
- `focusRingWidth`.

Flat corners everywhere: set both radii to 0.

## Spacing

There is one scale: `space0`–`space6` = 2 / 4 / 8 / 12 / 16 / 24 / 32 px. Insets, gaps and paddings use
only these values. To make the whole app denser or looser, change the scale.

## Typography

- **Family:** `Metrics::fontFamily`. Empty means the system UI font (**Segoe UI** on Windows; see
  `docs/DECISIONS.md`). `fontFamilyMono` is used for reports, and empty means the platform
  monospace font.
- **Sizes:** `fontTiny` 10.5, `fontSmall` 12, `fontBody` 13.5, `fontTitle` 16, `fontDisplay` 22.
- **In code:** `Theme::get().small()`, `body()`, `title()`, `display()`, `tiny()` and `mono()`. Don't
  call `font (12.0f)` with a literal size.

## Layout sizes

These are also in `Metrics`. All values are in px at 100 % UI size.

| Group | Tokens |
|---|---|
| Controls | `rowHeight`, `inputHeight`, `iconButton`, `captionHeight`, `labelColumn`, `iconSmall/Medium/Large` |
| Window shell | `windowWidth/Height` (initial size), `topBarHeight`, `statusBarHeight`, `sideStripWidth` (master meters), `brandWidth`, `bannerHeight`, `chipWidth`, `meterWidth` |
| Dialogs | `dialogMinWidth`, `dialogTitleHeight`, `dialogFooterHeight`, `settingsWidth`, `settingsBodyHeight`, `tabsHeight` |
| Mixer | `trackHeaderWidth`, `trackRowMin/Max` (rows share the height between these), `mixerSidePanelMin/Max`, `latencyCardMax` |
| Voice | `chainRowHeight`, `chainEndpointHeight`, `chainConnectorGap`, `knobWidth`, `knobHeight` |
| Graph | `graphInspectorWidth`, `graphNodeWidth/Height`, `graphGrid` (snap and dot grid), `graphPortRadius`, `graphPortHit`, `graphWireWidth`, `graphZoomMin/Max`, `graphFitMinZoom` (Fit stops here on wide graphs, pan for the rest), `graphMinTextPx` (node text never gets smaller than this when zoomed out) |
| Soundboard | `padMinWidth`, `padHeight`, `padNumberBadge`, `padHueStep` (pad colours are hues of the accent palette), `padEditorWidth`, `padEditorWaveHeight`, `trimHandleWidth` |
| My Library | `libraryStripHeight`, `libraryChipMaxWidth` |
| Effect catalogue | `catalogueWidth`, `catalogueHeight`, `catalogueRowHeight` |

## UI size and DPI

- **Windows DPI:** JUCE is per-monitor DPI aware. Every token is in logical pixels, so the app is
  sharp at 100–200 % Windows scaling.
- **UI size (Settings > General):** 90 / 100 / 125 / 150 %. This calls
  `Desktop::setGlobalScaleFactor`, which multiplies every token on top of the Windows scale.
  Screenshots always render at 100 %.

## Modes

The three modes are **Dark**, **Light** and **High contrast**. High contrast uses white dividers, a
yellow focus ring and accents pushed to 7:1 contrast.

To add a fourth mode:

1. Add a palette function.
2. Add a `Mode` value.
3. Add its id to `modeId` and `modeFromId`.
4. Add a segment to the theme control in `SettingsPanel`.

## Checking a restyle

```
cmake --build build/linux-ui && ./build/linux-ui/VoiceChanger_artefacts/Debug/VoiceChanger --screenshot /tmp/shots
```

This writes every workspace in every mode, plus the dialogs, as PNGs. CI does the same on every PR
and uploads them as the **`ui-screenshots`** artifact, so you can review a restyle without
Windows. A copy of the current set lives in [screenshots/](screenshots/README.md); after a visible
change run `python3 scripts/update-screenshots.py /tmp/shots` and commit the result. `tests/test_persistence.cpp` checks the token defaults and the contrast rules.

## Rules for new UI code

- No `juce::Colour (0x...)`, `Colours::...`, literal font sizes or literal pixel sizes in views. Use
  `col (Role::...)`, `Theme::get().body()` and `metrics().space3`.
- New visual concepts get a token first, then a component in `src/ui/components`, then use in views.
- Every interactive component needs a title (`setTitle`) for screen readers and keyboard focus
  (`setWantsKeyboardFocus`). The focus ring is drawn by `VcLookAndFeel`.
