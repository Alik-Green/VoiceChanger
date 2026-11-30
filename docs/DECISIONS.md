# Decisions

These are choices made without waiting for the owner. Under the standing rule, they use the most
conservative option. Each entry gives the alternatives and how to revert.

Some things still need explicit approval and stay **off** until then:

- GPL/AGPL dependencies (other than JUCE itself, already accepted);
- the Steinberg ASIO SDK;
- low-level keyboard hooks;
- anything that downloads or runs code at runtime.

---

## D1. UI font: system Segoe UI (no bundled font)

- **Decision:** text uses the system UI font: Segoe UI on Windows, the platform default elsewhere
  (`Theme::uiTypefaceName()`). No font files ship in the exe.
- **Why:**
  - No licence to track and no extra MB.
  - It matches Windows 11.
  - Segoe UI hints well at small sizes on every Windows DPI.
- **Alternatives:**
  - Inter (OFL-1.1) bundled via `juce_add_binary_data`. Pros: same look on every OS, tabular
    figures. Cons: +300 KB, OFL notice needed.
  - Segoe UI Variable (Windows 11 only; Windows 10 falls back).
- **Revert / change:** set `Metrics::fontFamily` in `ThemeTokens.h`. For a bundled font, embed the
  TTF and load it with `Typeface::createSystemTypefaceFor`, then return it from `Theme::font()`.
  Add the licence to `THIRD_PARTY_LICENSES.txt`.

## D2. Icons: drawn in code (no icon set)

- **Decision:** every icon is original geometry on a 24-unit grid in
  `src/ui/components/Icons.cpp`, drawn with `juce::Path`.
- **Why:**
  - No dependency or licence.
  - Icons recolour with the theme and scale crisply at any DPI.
  - They are easy to tweak.
- **Alternatives:**
  - Lucide (ISC) or Tabler (MIT) SVGs embedded as binary data and parsed with
    `Drawable::createFromSVG`.
  - Fluent UI System Icons (MIT) for a closer Windows 11 match.
- **Revert / change:** add the SVGs and their licence, and implement `drawIcon()` by looking up
  a `Drawable` per `Icon` value. Call sites don't change.

## D3. No new runtime dependencies for the design system

- **Decision:** Phase 1 (tokens, themes, components, dark title bar, DPI, UI size) uses only
  JUCE and the Win32 API that is already linked:
  - `DwmSetWindowAttribute` for the dark title bar;
  - `Desktop::setGlobalScaleFactor` for UI size.
- **Alternatives:**
  - A web UI (WebView2), which would mean a runtime plus a second toolchain.
  - Third-party JUCE look-and-feel libraries.
- **Revert:** not applicable. Nothing to remove.

## D4. UI size choices: 90 / 100 / 125 / 150 %

- **Decision:** UI size is a segmented control with four steps, applied with
  `Desktop::setGlobalScaleFactor` on top of the Windows display scale. Settings accept 0.75–2.0.
- **Alternatives:** a free slider (fiddly, and it rescales the window on every drag step).
- **Revert:** edit `SettingsPanel::uiScaleChoices()`.

## D5. Feedback report: device names kept, personal names removed

- **Decision:** "Copy feedback report" (Settings > General) keeps audio device names, because
  they are needed to diagnose latency. It removes or replaces:
  - the user's home folder, which becomes `%USERPROFILE%` (with back- or forward slashes, any
    case);
  - the Windows account name, the full user name and the computer name;
  - possessive names in device names ("Alex's AirPods" becomes "<name>'s AirPods").

  The logic is in `src/core/Redact.h` and unit-tested.
- **Alternatives:** drop device names entirely. This is safer but makes many reports useless.
- **Revert:** edit `redactPersonal()`.

## D6. Screenshots in CI come from the Windows build

- **Decision:** the `ui-screenshots` artifact is rendered by the MSVC release exe on the
  Windows runner (`--screenshot`, offscreen, no audio device). The fonts are the real Segoe UI.
- **Alternatives:** a Linux UI build. This needs X11 headers that the optional sysroot script
  provides. Per the standing rule, CI must not depend on that script.
- **Revert:** delete the "UI screenshots" steps in `.github/workflows/ci.yml`.
