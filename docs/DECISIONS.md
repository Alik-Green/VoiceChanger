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

## D7. Soundboard files stay where they are

- **Decision:** a pad stores the absolute path of the user's file; nothing is copied. Trim, fades,
  gain and loop are non-destructive settings in `soundboard.json` (app data folder). A moved
  file shows "File not found" with **Relink...** in the pad menu.
- **Alternatives:** copy every file into the app data folder (survives moves but silently
  duplicates possibly large files).
- **Revert:** copy in `SoundboardEngine::addPad (File)` and store the copy's path.

## D8. Soundboard resampling: offline windowed-sinc on a worker thread

- **Decision:** clips are decoded and resampled to the **device** rate on a worker thread
  (`src/dsp/OfflineResampler.h`, Kaiser-windowed sinc, measured in a test: a 30 kHz tone after
  96 → 48 kHz is at −101.9 dB). The audio thread only reads pre-rendered buffers, so the live
  voice path is never resampled (standing rule) and soundboard playback costs a copy + gain.
- **Alternatives:** real-time resampling per voice (adds CPU and allocation risk to the audio
  thread); `juce::LagrangeInterpolator` (aliasing well above the sinc result).
- **Revert:** replace `SoundboardEngine::convert`.

## D9. My Library file and read-only starter voices

- **Decision:** `library.json` (schema v1) in the app data folder holds the user's voices and the
  active voice id. The starter presets live in code (`VoiceLibrary::starterPresets()`), are
  read-only and are offered as "Save as new" / "Duplicate to edit". Loading the file is
  untrusted input: unknown effects and parameters are dropped, values clamped, names capped.
- **Alternatives:** write starters into the file on first run (lets users edit them, but
  updates to the starters would never reach existing users).
- **Revert:** make `builtin` false and seed them in `VoiceLibrary::load()`.

## D10. Starter preset values are untuned estimates

- **Decision:** besides Clean (no effects, zero latency), Deep Voice (−5 st + high-pass + low
  shelf + compressor), Chipmunk (+7 st), Subtle Shift (−2 st, formants preserved) and Off-pitch
  (+45 cents + light chorus) use the Lowest-latency pitch mode (20 ms, measured in CI). The values are **estimated** starting points; they will
  be retuned once the owner has listened to them.
- **Revert / tune:** edit `starterPresets()` in `src/graph/VoiceLibrary.cpp`.

## D11. Monitoring is a separate device fed by a wait-free bridge

- **Decision:** the monitor is a second `AudioDeviceManager`, opened output-only in a shared
  mode (Low Latency first, never Exclusive, never ASIO), on its own clock. The main callback
  copies its final output into a wait-free SPSC ring (`MonitorBridge::push`, a no-op while no
  monitor runs); the monitor callback reads it with a Catmull-Rom fractional reader whose step
  is `sourceRate / monitorRate × (1 + correction)`. A PI controller (Kp 0.6, Ki 0.08, on a fill
  EMA with τ 0.25 s, correction clamped to ±2000 ppm) holds the ring fill at a target of
  producer block + consumer block + 5 ms; every underrun raises the target (up to a cap), and
  a fill far above target (3 × target + 20 ms) is resynced. Fade-in on start, short fade-out on
  underrun. Measured in `test_monitor.cpp`: ±250/−400 ppm drift tracked within 40 ppm, fill
  within 0.2 ms of target, no allocation on either thread, TSan-clean concurrent run.
- **Why the voice path is untouched:** the main path keeps its single device and zero added
  latency; the monitor can only drop/repeat its own samples. A failing or unplugged monitor is
  closed and retried with back-off (2, 4, 8, 10 s) by `MonitorOutput::tick`; the preference
  (`settings.json` `"monitor"`, schema v6) is never changed by what happened.
- **Alternatives:** JUCE combined in/out of two devices (one callback, the driver would block
  the voice on the slower device); a fixed ratio without drift control (slowly under/overruns);
  higher-order or windowed-sinc resampling (more CPU; the monitor is a "hear yourself" signal).
- **Estimates:** the mic-to-ears figure is an estimate built from driver-reported latencies and
  the bridge target; it is not measured on hardware.
- **Revert:** remove the `monitorBridge.push` line in `AudioEngine`'s callback and the
  `MonitorOutput` member; the rest is inert.

## D12. Parallel paths are aligned per connection, at run time

- **Decision:** when two or more inputs of a node derive from the same source (fan-out, e.g. a
  dry path next to a pitch shifter), `CompiledPlan` gives each of those connections a delay line
  (allocated at compile time). Every block the plan recomputes each node's latency along the
  graph (skipped nodes count 0) and delays the faster connections by `max(peer latency) − own
  latency`. A change (bypass, pitch mode) crossfades between the old and new delay over 128
  samples. The applied delays are published per connection (`getAppliedAlignment`) and shown on
  the wires in the Graph editor ("+20 ms aligned").
- **Never aligned:** inputs that don't share a source (microphone vs soundboard are independent;
  delaying the soundboard would only add latency) and creative delay (Delay is
  intentional, `getCreativeDelaySamples`).
- **Why per block instead of per compile:** latencies change without a new plan (bypass, mode,
  flat EQ). Recomputing is a few integer operations per node.
- **Cost:** none for chains (no slots; the default voice stays a bit-exact passthrough, tested).
- **Revert:** skip slot creation in `CompiledPlan::compile`; `computeCompensationReport` remains.

## D13. Plan swaps fade out, then in, instead of crossfading

- **Decision:** a new plan takes over after the old one has faded out over ~3 ms (across several
  blocks if needed); the new one fades in over ~3 ms. Nodes shared by both plans (same id and
  type) are the same instances, so filters, delay lines and reverb tails continue.
- **Why not a true crossfade:** running both plans in one block would process shared nodes
  twice and corrupt their state (or need a clone of every node: double memory, reset tails). A
  ~6 ms dip on a structural edit is barely audible; value edits (knobs, node positions, on/off)
  don't swap at all (`GraphRuntime::setGraph` fast path). The engine self-test runs 10
  structural edits on a running device without a dropout.
- **NaN guard:** a block containing NaN or Inf is replaced by silence and counted (diagnostics
  "muted blocks"); it never reaches the device.

## D14. Never the raw microphone by accident; overload never removes effects

- **Decision:** if the saved voice can't be used at launch (unreadable or newer `graph.json`, an
  effect this version doesn't have, a custom graph that breaks the rules, values the nodes
  reject), the app runs the **fail-safe graph**: the default chain with the microphone
  *disconnected* (the soundboard still plays), shows a red banner with the reason and keeps the
  file as `graph.unusable.json`. Choosing any voice clears it. A missing pitch shifter must not
  reveal the user's real voice. Bypass is the only way to send the plain voice.
- **Editor rules (`GraphRules`):** a graph with errors (no Output, two Outputs, two Soundboards,
  an unavailable node, more than 64 nodes) is not applied: the previous graph keeps playing and
  the canvas says why. A microphone that doesn't reach the Output, and a dry path next to a
  disguising effect (pitch, robot), are *warnings* only (wet/dry blends are legitimate).
- **Overload:** `OverloadPolicy` (1 s average; 80 % = high; 95 % for 1.5 s, or 3 dropouts in 5 s
  at 70 %+, = overloaded; recovers below 75 % for 3 s) only classifies: the status bar says "CPU
  overloaded, increase buffer size" and diagnostics count the events. It never switches effects
  off: silently dropping a pitch shifter would reveal the user's voice, the same reason as above.

## D15. Global hotkeys: RegisterHotKey or polling, never a keyboard hook

- **Decision:** two ways a hotkey can listen, chosen per binding.
  - **Reserved** (default for toggles and voice / pad actions): Windows `RegisterHotKey` with
    `MOD_NOREPEAT` on a message-only window. The combination belongs to VoiceChanger while it runs,
    and `ERROR_HOTKEY_ALREADY_REGISTERED` tells us another app (or Windows) owns it: the row says so.
  - **Games still see the key** (default for push-to-talk / push-to-mute): `GetAsyncKeyState`
    polled every 5 ms on a background thread. The game still gets the key (its own push-to-talk
    on the same key works), mouse buttons 4 / 5 and single modifiers work, and nothing is
    intercepted. Conflicts can't be detected (by design every app sees the key), so typing keys
    get a warning.
- **No low-level hooks** (`WH_KEYBOARD_LL`): anti-cheat and antivirus tools flag them, and a slow
  hook delays every keystroke on the PC. Cost: keys can't be swallowed selectively, and hotkeys
  don't fire while an elevated app has the focus (UIPI), documented in the README.
- **Rules before registering** (`hotkeys::check`, unit-tested): plain typing keys can't be
  reserved (they'd stop typing in every app), left / right mouse never, F12 alone and Windows'
  own combinations (Alt+Tab, Ctrl+Alt+Del, Win+L, ...) are refused, duplicates are errors,
  Ctrl+Alt+letter warns about AltGr layouts, reserving one of the app's own in-window shortcuts
  warns that it now works everywhere. Errors disable only that binding.
- **Push-to-talk gate (`MicGate`)** sits on the microphone *before* the graph, not in it: the
  input meter still shows the mic (you can see it works), soundboard sounds are never gated, and
  with no push-to-talk configured it passes the device buffers through untouched (bit-exact
  tests unchanged, no cost). Ramps 5 ms open / 10 ms close, 150 ms release tail. The poll thread
  writes one atomic, so a busy UI can't delay talking. While the Settings field captures keys,
  every hotkey is released and a configured push-to-talk mic stays **closed** (never opens by
  accident).
- **Voice hotkeys never lose work:** if the live voice has unsaved changes, they are first saved
  in My Library as "<name> (unsaved)" (no confirmation dialog can be shown from a game).
- Stored in `settings.json` v7 as text (`"Ctrl+Shift+F9"`, `"Mouse 4"`), so the file is
  readable and hand-editable; unknown key text loads as "no key set".

## D16. An input takes one wire

- **Decision:** in the graph editor, connecting a wire to an input that already has one
  **replaces** it, as one undo step ("Replace connection"). If the new wire would close a loop,
  nothing changes (the old wire stays). Mixing is explicit: `add`, `blend` or the mixer.
- **Why:** silent summing surprised users (two effects into one input doubled the level, and it
  looked like a bug). An explicit mixing node also shows where levels are set.
- **Compatibility:** the engine still sums several wires, so graphs saved by earlier versions (or
  imported JSON) load and sound the same. `GraphRules` reports them as a **warning** ("several
  wires into one input"), not an error. Built-in templates and the blank graph use one wire per
  input (unit-tested).

## D17. Graph editor: add menu instead of a sidebar; category colours

- **Decision:** the node palette sidebar is gone. Nodes are added from one menu, opened by
  right-click or double-click on empty canvas (the node appears there) or the **Add node**
  toolbar button (the node appears in the middle of the view). The menu shows the recently added
  types first (up to three, this session), then one submenu per category; each row has the type's icon (tinted with its
  category colour), its name and a one-line description. Disabled "coming soon" types are shown
  greyed out.
- **Category colours:** every category has its own hue (`nodeHues` in the theme tokens, per
  theme), used for the node outline, its icon and the menu rows. Each hue has at least 3:1
  contrast against the node background (4.5:1 in High contrast) and the hues are distinct
  (unit-tested). Selection is an extra accent ring outside the outline, so the category stays
  visible while selected.
- **Why:** the sidebar took 210 px from the canvas for something used for a few seconds; a menu at
  the pointer puts the node where the user wants it.

## D18. New / Clear

- **Decision:** the Graph toolbar's **New** asks for **Clear** (Microphone → Output: 2 nodes, zero
  latency, no warnings; the soundboard is silent until its node is added) or **Simple chain**
  (microphone, soundboard, mixer, limiter, output). Both are ordinary, undoable document edits
  (Ctrl+Z brings the previous graph back), so no "are you sure" step is needed beyond the choice.

## D19. Parameter ranges with a centre

- **Decision:** `ParamDescriptor::withCentre (v)` puts `v` at the middle of the knob's travel, so a
  wide range stays usable: Gain −60…+36 dB with 0 dB at the centre; Delay up to **10 s** with
  500 ms at the centre. Other ranges widened: reverb pre-delay 500 ms,
  chorus rate 0.05–10 Hz, bitcrusher down-sampling 1/64, robot pitch 800 Hz, compressor make-up
  +36 dB, distortion output −36 dB, mixer levels +24 dB.
- Old saved values are inside the new ranges; values outside a range are clamped on load (tested).
- **Real-time cost:** a 10 s delay line is allocated in `prepare()` (not on the audio thread). Its
  clear is O(1) (`DelayLine::clearFast`: a "valid samples" counter instead of zeroing ~1.9 M
  floats on the audio thread).

## D20. Noise Reduction: STFT Wiener filter, ~11 ms, latency reported

- **Decision:** a `noise_reduction` effect ("Cleanup" category) for steady background noise.
  - STFT, frame N = 512 at 44.1/48 kHz (1024 at 88.2/96 kHz, 2048 at 192 kHz), hop N/4,
    sqrt-Hann analysis and synthesis windows. **Latency N − 1 samples** (10.6–11.6 ms),
    reported by `getLatencySamples()` and measured equal in CI at every rate. With Reduction at
    0 dB the output is an exact delayed copy.
  - Noise floor per bin: the average of the first 250 ms, then updated where the bin is below
    4x the estimate (400 ms time constant) and allowed to rise slowly elsewhere (3 dB/s), so it
    follows a fan speeding up but doesn't learn the voice.
  - Gain: Wiener `ξ / (1 + ξ)` with the decision-directed a-priori SNR (α = 0.985), clamped to
    the Reduction floor, smoothed across neighbouring bins and over time (3 ms attack, Release
    to close). One gain for both channels (no stereo image shift).
  - "Voice band only" adds 24 dB/oct high-pass at 100 Hz and 12 dB/oct low-pass at 9 kHz before
    the gain (crossfaded on change).
- **Measured (unit tests, 48 kHz):** steady noise −20 dB with the default 15 dB setting (the
  floor plus smoothing), a voice-like signal changes by < 0.1 dB; rumble below speech −32 dB in
  voice-band mode. CPU about the same as Pitch Shift "Lowest latency" (debug bench).
- **Why not a neural model (RNNoise-style voice isolation):** larger, needs a model file and its
  own latency/CPU tests; the "Neural Voice" slot stays "coming soon". The STFT approach is
  small, deterministic and testable, and handles the common case (fans, hiss, hum).

## D21. Phase 8 audit results

- **Noise Gate:** 6 dB hysteresis (opens at the threshold, closes 6 dB below it). A level hovering
  at the threshold used to chatter open / closed (audible "zipper"); a test drives a level that
  wanders ±2.5 dB around the threshold.
- **Chorus / Flanger and Robot:** the delay time (chorus ↔ flanger switch, depth) and the comb
  period (robot pitch) glide over ~20 ms. A switch used to jump the read position: a click of
  up to 0.3 on a 0.3 sine (now 1.3x the signal's own slope at most; tested with the fix
  reverted, all three checks fail).
- **Delay** already glided; **EffectNode** crossfade / tail hold, **LevelMeter** (bounded CAS,
  NaN-safe max) and the graph's per-connection alignment were reviewed without changes. A new
  test checks that alignment follows a **sample-rate change** (Noise Reduction's latency in
  samples doubles at 96 kHz).
- **Accessibility:** the custom segmented control (combo box role, value settable by name, Up /
  Down keys), text labels (static text) and meters (read-only level text) now expose
  accessibility handlers; status chips and pads already did.
- **UI text:** tooltips wrap and size to their text (none are cut off); long inspector lines show a
  short version with the full text as a tooltip; segmented controls wrap onto two rows instead of
  truncating labels. `juce::String (x, 0)` printed every digit ("10.6458 ms"); whole numbers are
  now rounded explicitly.

## D22. Delay: one echo by default

The Delay fed 35 % of its output back into the line by default, so a 5 s delay repeated the voice
every 5 s, each time quieter (reported as a bug: "it should play once"). Now:

- **Repeats** (the parameter id stays `feedback`, so files keep loading) defaults to **0 %**: one
  echo after Time. More repeats are opt-in; the tooltip says each repeat is that much quieter.
- **Old files:** graph.json v2 -> v3 and library.json v1 -> v2 reset a Delay whose repeats are
  *exactly* 35 % (the old default, which every saved Delay carried) to 0. A different value was
  chosen on purpose and is kept. The usual one-time `.vN.bak` backup is written.
- Tested: a 10 ms burst through a 500 ms Delay at defaults gives one echo and silence at 2x and
  3x the time; Repeats 50 % still gives a decaying second echo. The migration test covers both
  files and the "deliberate value is kept" case.

## D23. Triggers and actions ("if this happens, then do that")

- **A second kind of wire.** Trigger wires carry, per audio block, up to 32 events (sample offset
  + value; >= 0.5 = on). They are drawn dashed in the trigger hue; a trigger output
  only connects to a trigger input (GraphRules), so audio and events never mix by accident.
- **Detectors sit inline:** audio passes through unchanged (in place, zero latency) and a second
  output carries the events, so a detector can go anywhere in a chain. Level, Pitch (YIN-style
  detector), Voice Activity (RNNoise's VAD), Clap / Hit (spectral flux), Sound Match (D26),
  Keyword (D26).
- **Logic** nodes shape events: Trigger Delay, Hold, Toggle, Every Nth, Chance, Cooldown, Logic
  (and / or / xor / and-not / not), plus Button (manual) and Timer.
- **Actions:** audio ones act sample-accurately (Trigger Gate, Switch). App ones (Play Sound, App
  Action, Show Message) push an `AppAction` into a lock-free SPSC queue (256 entries; overflow is
  dropped and counted in diagnostics) and `AudioEngine::tick()` carries them out on the message
  thread, at most 256 per tick. So a sound starts up to ~35 ms after its trigger; good enough for
  "say X, play a sound", and it keeps file / UI work off the audio thread.
- **Play Sound** names a pad by id or, failing that, by name (case-insensitive), so a graph still
  works after the pads are rearranged. App actions reuse the hotkey code path (mute, bypass,
  next / previous voice).
- Triggers are graph-editor nodes (not in the Voice view's effect list): they need two kinds of
  ports. Templates ("Clap to play a sound", "Say a word to play a sound", "Robot when you
  squeak") and ready-made subgraphs ("Scream detector", ...) are in the add menu.

## D24. Subgraphs

- A **definition** (`subgraphs` in graph.json, schema v3) has its own nodes and wires plus
  **Subgraph Input / Output** nodes. Each one is a port (audio or trigger, with a name);
  ports are ordered top to bottom by the port node's position. A **Subgraph** node is an
  instance; edit the definition once and every instance changes.
- **Flattened before compiling** (GraphFlatten): instances are replaced by copies of their nodes
  with ids `<instance>/<inner id>`, so the executor, latency alignment and click-free plan swaps
  need no nesting and node state survives edits exactly as for top-level nodes. Depth is capped
  at 8; a definition that uses itself is an error shown on the node.
- **Editor:** Ctrl+G turns the selection into a subgraph (wires crossing the boundary become
  ports); Ctrl+Shift+G expands it; double-click or Enter opens it, and breadcrumbs / Esc go back.
  Undo covers the whole graph, not just the open scope.

## D25. Neural voice isolation: RNNoise 0.1.1, built from source

- **Why RNNoise:** small (its weights are compiled in), BSD-licensed, real-time on one core with
  no GPU, and it removes non-steady noise (keyboard, clicks, dogs, traffic) that the spectral
  filter of D20 can't learn. Larger models (DeepFilterNet, etc.) need ONNX runtimes and far more
  CPU; they can come later as an optional download.
- **Pinned** by tag commit and SHA-256 (cmake/ThirdPartyVoice.cmake). Built as a static C library
  with a tiny patch that adds `rnnoise_vc_reset()` (clears state without allocating), so the
  audio thread never calls `rnnoise_create` / `free`.
- RNNoise runs on 10 ms frames at 48 kHz. Other device rates go through a streaming resampler.
  Latency is fixed and reported: 959 samples at 48 kHz (20 ms), 950 at 44.1 kHz, 2038 at 96 kHz.
- Two ways in: the **Voice Isolation** node, and Noise Reduction's **Method** (Spectral / Neural /
  Both; Both adds the latencies). Measured on white noise: ~13 dB of reduction after ~1.5 s of
  settling; speech is kept.

## D26. Keyword and Sound Match triggers: offline, on-device

- **Keyword:** PocketSphinx 5.0.4 keyword spotting with its US-English model (dictionary +
  acoustic model only; the ~5 MB zip is embedded in the exe and unpacked once to
  `%APPDATA%/VoiceChanger/speech/`). **Nothing is sent anywhere**; a cloud service would add
  latency, cost and a privacy problem for a voice changer. The audio thread only resamples to
  16 kHz into a lock-free ring; recognition runs on the node's own worker thread. A detection
  arrives ~0.2-0.5 s after the word ends. Words not in the dictionary are reported in the
  inspector. Sensitivity maps 0..100 % to a `kws_threshold` of 1e-5..1e-50.
- **Sound Match:** compares live audio with a reference (a file or "Record reference", 2 s) as
  MFCC frames (16 kHz, 10 ms hop) using subsequence DTW (SPRING), which tolerates tempo changes
  and costs O(reference length) per frame. A pause-aware cost keeps silence from matching
  everything. Tested on PocketSphinx's sample recordings: the reference phrase fires exactly
  once with noise ~26 dB below it, other sentences never; at ~20 dB the reference still scores
  15+ points above the others.
- Both are tested on a handful of sample recordings only; tuning on the user's voice is in TODO.md.

## D27. Anti-alias for Distortion and Bitcrusher: opt-in 4x oversampling

- Clipping and bit-reduction create harmonics above Nyquist that fold back as inharmonic noise.
  An **Anti-alias** toggle runs the shaper at 4x the rate: linear-phase windowed-sinc filters
  (129 taps at the 4x rate, Blackman window, flat to ~17 kHz at 48 kHz) up and down, 32 device
  samples (0.7 ms at 48 kHz) of latency, reported to the
  graph so parallel paths stay aligned. Measured alias level on a hard-clipped 5 kHz tone:
  -19.4 dB -> -48.2 dB.
- **Default off:** the effects stay zero latency unless asked, matching the "every millisecond is
  visible" rule. The dry part of Mix is delayed by the same amount while oversampling, so Mix
  stays phase-coherent. Switching resets the filters (one short gap, no burst).

## D28. Granular pitch: pitch-synchronous splices

The Granular mode used two read taps half a window apart with triangular gains. On a steady tone
the taps' phase relation drifts, so the sum swelled and cancelled at the grain rate (~42 Hz):
5-7 dB of level wobble ("warble").

- Now one tap reads at the shifted rate; when it nears the end of its range a **splice** jumps it
  back by about one window. The new position is chosen by **normalised cross-correlation**
  (4 ms of signal, searched over 20 ms, coarse step 2 then +/-1) so the new grain starts in
  phase with the old one, and a short linear crossfade (window / 4) joins them. Silence falls
  back to the plain window jump.
- Latency is unchanged (window / 2 = 12 ms at the 24 ms window) and at 0 semitones the tap sits
  exactly there, so the reported latency stays exact.
- Measured level spread (10 ms RMS frames, steady 110 / 220 Hz tones; old -> new): +5 st 5.0 ->
  0.2 dB and 6.1 -> 0.2 dB; -5 st 5.4 -> 1.5 dB and 6.7 -> 0.7 dB; +12 st 1.3 -> 0.6 dB and
  1.7 -> 0.2 dB. The test fails 4 of 6 cases with the old code. Listening on real voices is
  still to do.

## D29. Keyword trigger: a second check on every detection

- PocketSphinx keyword spotting compares the keyword's score with a phone loop. The old default
  threshold (1e-27.5 at sensitivity 50) let almost any noise through: breathing, clicks, hum and
  room rumble all fired "hello".
- Sensitivity now maps to `threshold = 10^(20 - 0.5 x pct)` (1e-5 at 50 %), and every detection is
  checked again on the audio it matched (`src/nodes/KeywordVerify.h`): at least 4.5 frames per
  phone (spurious matches run ~3), voiced (autocorrelation with a local-peak requirement on
  mean-removed audio; speech 0.4-0.9, noise 0-0.2), at least 12 dB above the tracked noise floor
  (10th percentile) and above -55 dBFS. Rejections are counted in the node's readout ("heard N,
  ignored M noise").
- Tested on recorded speech (the word fires, other words don't) and on six synthetic noises
  (white, brown rumble, breathing, clicks, 50 Hz hum, hiss): 0 false triggers.

## D30. Channels: a graph per input / output channel; soundboard buses (graphs per channel superseded by D38)

- **Channels.** `in_1` / `out_1` are the main devices (Settings > Audio); up to 8 of each. Each
  has its own `GraphRuntime`. Extra channels own a shared-mode device (`ChannelInput` /
  `MonitorOutput`) on its own clock, joined to the main callback through a `MonitorBridge` (PI
  drift control, resampling). The main callback stays the clock master: per block it runs the
  input graphs in order (a Microphone -> Output input graph is skipped, bit-exact), renders the
  soundboard, runs `out_1` into the device and pushes every other output graph into its bridge.
  Extra channels add their bridge latency (shown per channel); the main path adds nothing.
- **Who hears what.** Every output graph's Microphone node hears `in_1` after its input graph; a
  Microphone node's `channel` property (`in_2`...) reads another input channel's processed audio
  for the same block (`InputChannelTable`). A missing / stopped channel reads silence, never
  another input.
- **Soundboard buses.** `SoundboardEngine::renderBus` renders only the voices of one bus. Bus 0
  is the soundboard mix: the engine renders it once per block (`SoundboardMix`) and every
  Soundboard node copies it (rendering per node would advance the voices once per graph). If no
  output graph has a Soundboard node, the mix is added to the main output, so pads, the pad
  editor preview and an unwired Play Sound are always heard. A Play Sound node gets a private bus;
  with its **Sound** output wired, the pads it starts play only out of that port (a per-graph
  send). Voices on a bus nobody renders for 64 blocks (the node was removed) are freed.
- Voice hotkeys and App Action triggers change `out_1`'s voice; the Voice view, My Library and the
  graph editor work on the channel picked in the Graph view. Channels persist in
  `channels.json` (schema 1) next to `graph.json`, which stays `out_1`'s graph (older versions
  keep working).
- Assigning running apps to channels was first declined, then wanted after all: see D32.

## D31. Standalone graphs, saved automatically (superseded by D38: one main graph)

- **Graphs are My Library entries** (`library.json`, unchanged schema 2). Every channel *runs*
  one (`Channel::libraryVoice`), and several channels can run the same graph. The graph editor
  has no input / output modes any more: its row picks which graph is edited and shows where it
  runs (**Use on...** assigns it). The Mixer's channel list picks each channel's graph.
- **Autosave.** Once a second (`AudioEngine::autosaveEdited`, in `tick()`), and at once before
  switching graph, channel or voice, the edited graph's snapshot (without the Mute switch) is
  compared with what was last saved. A user graph is updated in place. A starter is a read-only
  template, so its first edit becomes a new entry "My <name>" ("My voice" / "<channel> graph"
  for unsaved graphs), the channel switches to it and a toast says so. **Save as** copies to a
  new name and continues on the copy. There is no "Modified" state, no Save button and no
  "discard changes?" question; Ctrl+S saves at once. Undo stays per editing session.
- **Follow.** Other channels running a changed user graph re-apply it within a second
  (`followLibrary`), keeping their own mixer / limiter values.
- **Offline editing.** A graph no channel runs is edited on a private runtime (`scratch`, empty
  `NodeContext`: its triggers can't act) that the audio thread never touches; the message thread
  pumps a few silent blocks after each change so parameter values and the plan settle. The editor
  says "Not running on any channel". Assigning it to a channel continues the edit live there.
- **Soundboard row gone from the Mixer.** Pads are mixed per channel by the graph (Soundboard
  node / Play Sound sends, D30); the Mixer shows the channel list instead.
- Hotkeys: voice hotkeys assign to `out_1`; the edited graph is autosaved first, so nothing is
  lost (it used to be kept as "<name> (unsaved)").

## D32. Input sends and apps as input channels (like SteelSeries Sonar) (app channels superseded by D35)

- **Sends.** An input channel can be mixed into any output channel after that output's graph
  (`Channel::sendMask`, one bit per output slot, read by the audio thread; summed before the
  output's bridge / device). This is Sonar's model: Game / Chat / Media channels mixed into your
  headphones and your stream. The main microphone is still heard through the Microphone node.
- **How Sonar does it:** its channels are virtual playback *devices* (a driver), and it moves each
  app to one with Windows' per-app output device setting (the hidden `IAudioPolicyConfig`
  interface that Settings > Volume mixer and EarTrumpet use). We can't create devices (that needs
  a signed kernel driver), so the app's sound is **captured** instead: WASAPI process loopback
  (`ActivateAudioInterfaceAsync` with `AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK`, include the
  process tree, Windows 10 2004+) records one app and its child processes on whatever device it
  plays. `ChannelInput` treats a device named `app:<exe>` as such a source; packets go through the
  same `MonitorBridge` as a device (the capture has its own clock). An app that isn't running is
  retried every few seconds and picked up when it starts; a quiet app sends no packets (not an
  error).
- **Not heard twice.** "Mute app in Windows" (on by default for app channels) mutes the app's
  sessions in the Windows volume mixer (`ISimpleAudioVolume`); process loopback still records a
  muted app (tested by OBS users). It is re-applied every 2 s (new sessions start unmuted) and
  undone when switched off, when the source changes, when the channel is removed and on exit. As
  an alternative the row menu can move the app itself to another device with the
  `IAudioPolicyConfig` per-app default (Sonar's mechanism; EarTrumpet's interface layout, 21H2+
  and downlevel IIDs).
- `channels.json` gains optional `sends` and `muteApp` per input channel (schema stays 1).
- Not done: per-app capture on Windows older than 10 2004 (the menu says so).

## D33. The virtual microphone's name

- A microphone called "VoiceChanger Mic" out of the box would need our own audio driver: a
  kernel-mode (WDM/AVStream) driver that must be EV-signed and attested by Microsoft. That can't
  be built or signed in this project's CI, and an unsigned / test-signed driver needs test mode.
  Open-source virtual drivers exist but are beta and test-signed only.
- Instead the app keeps using VB-CABLE and **renames its recording endpoint**, which is what
  Windows' own Sound settings > Rename does: `PKEY_Device_DeviceDesc` in the endpoint's property
  store. Discord, OBS and games then list "VoiceChanger Mic (VB-Audio Virtual Cable)". Writing it
  needs administrator rights, so the app starts itself elevated with `--rename-endpoint <id>
  <name>` (one UAC prompt), which writes the name and exits. The original name is remembered in
  `virtual-mic.json` to restore it.
- The Mixer shows the routing on the main output's row: "plays into CABLE Input; in Discord, OBS
  or games choose <recording side> as the microphone", or that the output is not a virtual cable.
  The cable's recording side is found by its device interface name (exactly one match, else none).

## D34. System tray

- Closing the window hides it and keeps the app (and the voice) running in the tray
  (`juce::SystemTrayIconComponent`, icon drawn in code). Click = open; right-click = Open, Mute
  mic, Bypass effects, Quit. A notice explains it the first time. Settings > General >
  "Keep running in the system tray" turns it off (then closing quits).

## D35. Apps are assigned to channels; Master; take over (replaces D32's app channels; take over always on since D38)

- **Model (like SteelSeries Sonar).** Every app belongs to one channel. Apps that aren't on a
  channel belong to **Master**, a real channel row: volume, meter, graph, playback device. The
  v0.5 model (an app as its own input channel with sends) is gone: the Mixer's rows are channels,
  each with an *apps* box, and apps are dragged between rows.
- **How, without a driver.** Sonar installs virtual sound cards per category and lets Windows
  route each app there (per-app default device). We can't create devices (see D33), so an app on
  a channel is **recorded** with WASAPI process loopback (D32's `ProcessCapture`, Windows 10
  2004+) and **muted in Windows** (`ISimpleAudioVolume`; wrong: loopback records after the mute, see D39), so
  it is only heard through VoiceChanger. Each recorded app is a *tap* (max 16): a `ChannelInput`
  on `app:<exe>` feeding its own `MonitorBridge`, pulled once per device block.
- **Through the channel's graph.** A tap is mixed into the graph *input* of its channel: for an
  input channel before its graph (with its device), for an output channel together with the
  microphone (in_1) its graph hears. So an app on *Main output* goes through your voice graph
  into the virtual mic; on *Headphones* through that channel's graph.
- **Master.** The last output slot (`id "master"`), always present, can't be removed or be a
  send target; its graph's input is only its apps (default graph: pass-through). While take over
  is off Master's apps play normally through Windows and nothing is recorded.
- **Take over all audio** (Master row toggle). Every playing app that isn't on a channel is
  recorded into Master and muted in Windows; Master plays on its own device (the first real
  output: not the main output, not a virtual cable, unless chosen). An app on a channel with
  "also play normally" also goes to Master then. Off: Master's taps close and the apps are
  unmuted. Muted exes are listed in `muted-apps.json` (next to `graph.json`): deleted on a clean
  exit (everything unmuted), and a start that finds it unmutes them first (crash safety).
- **Per-channel volume** (-60..+12 dB, after the graph and the sends; ramped, bit-exact at 0 dB)
  and meter (after the volume). For the microphone channel the strip's mute is the mic mute.
- **Rescan** of playing apps every 2 s (`apps::list()`); an assigned app that isn't running is
  shown dimmed on its channel and picked up when it starts.
- **Persistence.** `channels.json` (schema still 1) gains per-channel `gainDb` / `muted` and a top
  level `apps: [{exe, channel, alsoMaster}]` and `takeOver`. A v0.5 file's app input channel
  becomes a route to its first send (default the main output) with `alsoMaster = !muteApp`.
- **Tests.** `vc-test-tone*.exe` are built-in fake apps on every platform (a 440 Hz tone through
  the real `ChannelInput` / bridge path, nothing muted in Windows): engine self-test 8e assigns
  one to a channel, checks its signal arrives after the graph, moves it, turns take over on and
  off, relaunches, and checks the muted list is cleared on quit.

## D36. Studio theme and the Mixer layout

- The look follows a hardware mixer (the user's reference): neutral charcoal greys
  (`window #141416`, `panel #1C1C1F`, `raised #252529`), **segmented LED meters** (green below
  -12 dB, amber to -3 dB, red above; unlit segments are a dim version of their zone), vertical
  faders with a light **cap and a red (accent) line**, bold monospace caps labels ("IN 01"), and a
  red default accent ("Studio red", `#E5484D`). The selected channel row has a red outline and a
  faint red tint. All of it is tokens; the WCAG contrast tests still cover every mode and accent.
- Settings files without `ui.style` switch the old default accent (blue) to red once, so existing
  users see the new look; a deliberately chosen accent is kept.
- The **Voice view is removed**: effects are graph nodes, edited in the Graph view (one place, one
  inspector). Ctrl+1..3 switch Mixer / Soundboard / Graph; a saved "voice" workspace opens the
  Mixer.
- The Graph view has **one bar**: Graph menu, graph picker, Undo / Redo, Use on, Save as, where it
  runs, saved state.

## D37. Soundboard favorites and icons

- `PadSettings` gains `favorite` and `icon` (soundboard.json stays schema 1; missing = not a
  favorite, automatic icon). Starred pads are repeated as compact tiles in a **Favorites** row at
  the top of the Soundboard (pad order; keys 1-0 keep following the grid).
- **Icons are embedded**, not fetched: 60 Lucide icons (ISC licence; lucide-static 1.85.0 pinned by
  sha256 in `scripts/gen-pad-icons.py`, which generates `PadIconData.h`) drawn with JUCE's SVG
  parser and recoloured. A free icon API would need network access at runtime and break offline
  use. With no icon chosen, `autoPadIcon()` picks one from words in the pad's name ("Air horn" ->
  megaphone, "Applause" -> hand; whole words, word starts from 4 letters), else a sound icon.
- **18 colours**: the six v0.5 hues (existing pads keep their look) plus twelve stronger studio
  colours.

## D38. One main graph; Sources and Outputs in the Mixer

The user found the v0.6 channels confusing ("what is the difference between main output and
master?"): an output channel ran a graph, Master was another output that did nothing until *Take
over all audio*, and every channel had its own graph picker. Now:

- **One main graph runs everything.** Channel nodes (type `input`, text property `channel`) on the
  left: `in_1` the microphone .. `in_8`, `master`, app channels `app_2` .. `app_8`. Output nodes
  (`output`, property `output` = `out_1` .. `out_8`) on the right. Everything in between is effects
  and subgraphs, which nest. There are no standalone graphs any more: My Library graphs, templates
  and imported files become **subgraph definitions** in the main graph.
- **The voice is a subgraph** with the fixed id `voice` (Microphone -> Voice -> out_1 by default).
  Picking a library voice, a voice hotkey or a voice trigger replaces its definition
  (`maingraph::setVoice`); if the user deleted it, a new one is put between the mic and `out_1`.
  "Save to My Library" turns a subgraph definition back into a standalone library graph.
- **Rules.** Output nodes only at the top level (a subgraph is reusable, so where it is heard is
  decided outside it). Channel and Soundboard nodes may appear several times and inside subgraphs.
  Wires into one output are **summed** (`OutputTable`: the first Output node copies, later ones
  add). No Output, or an unwired source, is a warning, not an error.
- **Audio path per block.** Taps (apps, extra inputs; each after its channel volume) -> the
  `InputChannelTable` (16 source slots) -> the soundboard mix rendered once -> the graph -> the
  `OutputTable` (8 output buffers) -> each output's volume and device. Without a Soundboard node in
  the graph the soundboard is added to `out_1`, so pads are always heard. Nothing new allocates or
  locks on the audio thread.
- **Mixer = Sources and Outputs.** Sources: Microphone, Master and the app channels. One
  Microphone by default; more inputs are in *Add channel > More inputs*. Outputs: `out_1` (named
  "Virtual mic" when it is a cable) and those the user adds. Each source row has **Heard on**
  buttons, one per output: a button is a direct wire in the main graph (`maingraph::setDirectRoute`).
  A route through other nodes is shown as *(effects)* and opens the Graph view. There is **no
  effects picker on rows**: effects live in the main graph only. A new app channel starts empty
  and copies Master's routes.
- **Apps always run through VoiceChanger** (Sonar-style; the D35 *Take over* switch is gone):
  every app that plays sound is in Master from the first start unless assigned to an app channel.
  An app is captured (and muted in Windows) only while its channel **reaches an output**, so a
  source heard nowhere leaves its apps alone. Quitting or removing a channel gives the apps back
  (removed channel: back to Master); `muted-apps.json` still restores them after a crash.
  `setRunApps(false)` turns capturing off entirely.
- **Fresh install.** Master plays on the main output when that is a real device. When it is the
  virtual cable, a second output "Headphones" on the default playback device is added for Master
  (apps must not go into the virtual mic unasked).
- **Persistence.** `graph.json` holds the main graph. `channels.json` schema 2:
  `{schemaVersion, runApps, channels[{id, name, device?, gainDb?, muted?}], apps[{exe, channel}]}`.
  A schema 1 file (v0.4 - v0.6) is migrated once (`migrateLegacy`): the old `graph.json` is kept as
  `graph.v0.6.json`, the main output's graph becomes the Voice subgraph, each extra output's graph
  a subgraph between the mic and that output, the mic's own graph a subgraph after the mic.
  Apps go back to Master, and Master's old device becomes a "Headphones" output.
- **Fail-safe** is unchanged in spirit: a saved graph that can't run is copied to
  `graph.unusable.json` and the microphone's wires are removed (the raw voice is never sent).
  Picking a voice connects the mic again.
- **Tests.** vc_tests `main_graph_*` (ids and slots, default wiring and routes, library voices as
  definitions and `setVoice`, several sources into several outputs with summing). Engine self-test
  8c (channels and routes), 8d (Voice subgraph, library, the v0.6 migration from a hand-written
  schema 1 file) and 8e (apps in Master / Media, not routed = not captured, run apps off, removing a
  channel).

## D39. Apps are turned down, not muted; Send-to checkboxes; program names

User report on v0.7.0 (SteelSeries Sonar, Helium browser): with Master sent to the headphones
nothing was heard and Master's meter stayed flat; turning the route off brought the sound back
(Windows playing the app normally, not VoiceChanger).

- **Cause.** Windows' process loopback records an app *after* its volume in the Windows volume
  mixer: a muted (or 0-volume) app records silence. Since D32 VoiceChanger muted every app it
  recorded, so it recorded silence. Our Linux tests use the built-in test-tone app, which skips
  Windows entirely, so they couldn't see it. (Confirmed independently by the peresmeshnik project,
  which measured the same on a Windows CI runner and ducks instead.)
- **Fix.** A recorded app is turned **down** to `AppBoost::kTurnDown` = 0.001 (-60 dB: inaudible on
  its own device) and its recording boosted by 1000. Windows mixes in 32-bit float and we capture
  float, so the boosted recording equals the original. Older versions' mutes are undone on the way
  (`setAppTurnedDown` unmutes). The volume before is remembered and given back on release; a
  leftover 0.001 (a crash) is given back as full volume.
- **Safety.** A stream that isn't turned down yet (a new tab, the first moments) would come out
  60 dB too loud. A turned-down app can't record louder than 0.0015, so any louder packet is passed
  at unity gain for 0.3 s and the app is turned down again at once (`ProcessCapture::takeLoud`).
  The worst case, a very quiet untouched stream, is bounded below +4 dBFS. Unit-tested
  (`app_boost_*`).
- **Which process.** Two programs can share a file name (Chrome and Helium are both chrome.exe), so
  the captured process tree is now the one with an **active audio session**, walked up to its
  root, instead of the first chrome.exe found.
- **Names.** Apps show the program's own name from its version resource (FileDescription, else
  ProductName): "Helium", not "chrome". Remembered in channels.json for apps that aren't running.
- **Mixer.** The *Heard on* buttons were read as "red = muted". They are **Send to** checkboxes
  now (ticked = plays there), and the line under them says what happens ("Not sent anywhere, so
  VoiceChanger leaves its apps alone" / "Its apps play through VoiceChanger"). App lights: green =
  sound arriving now (a per-app peak from the audio thread), green ring = recorded but silent, grey
  = playing normally through Windows.
- **Migration.** An old output without a device isn't migrated any more (it played nowhere and
  became a confusing "Choose a device" row).


## D40. Control wires, stereo and 3D (HRTF) nodes, creative nodes

User request after v0.7.1: "add lots more nodes": a sound only in the left ear, a sound from a
chosen direction (HRTF), the direction picked by the pitch of the voice, detecting where a sound
comes from, making directions clearer, "and loads of other graphs".

- **Control wires.** A third port kind, `PortKind::control`, next to audio and trigger. A control
  value is a number per sample (a direction in degrees, a pitch in Hz, a level), written into both
  channels of an ordinary graph buffer, so the plan, latency alignment and subgraph ports needed
  no new buffer type. Drawn as square pink ports and wires. An input port with no wire is marked
  `AudioView::connected = false` by the plan, and the node falls back to its own knob ("Direction
  (unwired)"). NaN / inf on a control input reads as "unwired"; nodes with feedback state reset
  themselves when a NaN gets in (`control::guard`), so nothing ever sticks.
- **Why not modulate parameters directly?** Parameters are atomics set from the message thread;
  per-sample modulation from another node would need a second path into every effect. Explicit
  control inputs on the nodes that need them (3D Panner, Doppler, Pan, Controlled Volume, Sweep
  Filter, LFO rate) keep every node's behaviour visible in the graph and testable on its own.
- **HRTF.** The MIT KEMAR dummy-head set (normal pinna, 710 directions, elevation -40..90), read
  from libmysofa's copy of the SOFA file by `scripts/make-hrtf-data.py` (pinned commit and SHA
  256), diffuse-field equalised (so the panner doesn't colour the sound), converted to minimum
  phase plus a separate onset delay (interaural time difference) and stored as 128-tap int16
  tables in `src/dsp/HrtfData.cpp` (~430 KB of source, ~180 KB in the exe). Only the left ear is
  stored; the right ear at azimuth a is the left ear at -a. `HrtfSet::forRate` resamples once per
  device rate (off the audio thread). The data is free to use with the authors cited: the credit
  is in README and THIRD_PARTY_LICENSES.txt.
- **3D Panner.** Blends the 2 x 2 nearest measured directions (aligned responses, so no comb
  filtering), glides the direction
  (angle-aware: 170 -> -170 goes the short way), crossfades between old and new responses every 32
  samples and fractional-delays each ear, so moving sounds don't click. Distance: 1/r loudness and
  a gentle air low-pass. Zero latency (minimum phase).
- **Direction Detector.** For binaural sound (game audio on headphones, a dummy-head recording):
  GCC-PHAT gives the time difference between the ears, per-band level differences are compared
  with the same HRTF table's, and the best-matching direction wins, with a confidence. For a
  plain stereo mix (pan pots, no time difference) the level balance is mapped through the pan law.
  Two ears can't tell front from back reliably, so the default answer is -90..90; "Guess front /
  back too" also lets the directions behind compete, told apart only by their band levels
  (unreliable, labelled as a guess). Unit-tested by panning
  noise through the HRTF and detecting it again (within 15 degrees).
- **Direction Enhancer.** Four bands (complementary splits that add back up exactly); in each, the
  level difference between the ears is multiplied (Amount 100-400 %, limited to Max boost) and the
  side signal can be widened, with the bass optionally kept centred. 100 % is the input unchanged
  (tested). It sharpens level cues only; it can't create directions that aren't in the mix.
- **Other nodes.** Stereo: Pan, Left / Right (only left ear, swap, mono, ...), Stereo Split / Join
  (L/R or M/S), Headphone Crossfeed. Control: Value, LFO, Envelope / Pitch Follower, Map Range,
  Math, Smooth, Trigger to Value, Sample & Hold, Random, Value Trigger, Controlled Volume, Sweep
  Filter, Tone Generator. Dynamics: Ducker (side-chain input), Auto Level, Transient Shaper,
  Expander, Multiband Compressor. Creative: Crossover (3 outputs), Exciter, Octaver, Reverse
  (latency = slice length, reported as a creative delay, never aligned), Granular, Looper (record
  while on / toggle / overdub, 30 s), Doppler (delay = distance / speed of sound, so pitch follows
  the distance's rate of change), Spectral Freeze. All allocate in prepare() only and are fuzzed
  with NaN / inf / random parameters at 44.1 and 96 kHz.
- **Not done (TODO).** Auto-tune (pitch correction to a scale), formant shifter, convolution
  reverb with user impulse responses.

## D41. One VoiceChanger switch; the Soundboard is a main-graph input

User request: "remove the SEND TO buttons altogether and have one toggle for VoiceChanger in
general: off, it sends no sound to your headphones and lets the apps do it; on, it stops all other
sound and processes everything". And: "move Soundboard to be one of the inputs on the main graph
instead of a node you can place anywhere; all soundboard sound should go through it".

- **The switch** reuses the saved `runApps` flag (channels.json, so old files keep their choice).
  **On**: every app that plays sound is recorded and turned down (D39), regardless of whether its
  channel is wired anywhere: an unwired channel is therefore *silent*, which is what "it stops all
  other sound" asks for. **Off**: no app is recorded (Windows plays them normally) and the engine
  writes silence to every output except OUT 01 (`outputsLive`), so VoiceChanger adds nothing to
  the headphones while the virtual mic keeps working. Before, a channel not sent anywhere was left
  alone even with take-over on; with one global switch that per-channel rule would make "on" not
  mean "everything goes through VoiceChanger", so it was dropped.
- **Where.** A power button in the Mixer bar, a *VoiceChanger ON / OFF* chip at the right of the
  top bar (always visible, in every workspace) and a tray menu item. The Send-to checkboxes are
  gone: routing is the Graph view's wires only. Each Mixer row keeps a read-only *Heard on* line
  (click: open the Graph view); with the switch off, output rows say that nothing plays there
  until it's turned on.
- **Soundboard input.** An `input` node with `channel = "soundboard"` (id `soundboard`) renders the
  engine's once-per-block soundboard mix (bus 0: every pad played from the Soundboard page,
  hotkeys and unwired Play Sound nodes). It is created by default (wired to OUT 01, so the virtual
  mic hears the soundboard as before) and is **fixed**: it can't be deleted at the top level of the
  main graph. Re-wire it to send the soundboard elsewhere or through effects; leave it unwired to
  mute it.
- **Migration** (`maingraph::ensureSoundboardInput`, on load). Old Soundboard nodes at the top
  level are replaced by the input with their wires kept; Soundboard nodes inside subgraphs (every
  older voice had one before its mixer) are removed and the input is wired to the outputs those
  subgraphs reached, so nothing goes quiet. Duplicate inputs are merged. Voices and templates no
  longer contain a Soundboard node. The `soundboard_source` type stays registered ("Internal",
  hidden from the add menu) so old files still load, and the engine's fallback (mix the soundboard
  into OUT 01 when no graph reads it) covers graphs set from code.
- **Why not keep the node?** Two places that played the soundboard meant two copies (or none)
  depending on where it was placed, and the Mixer couldn't say where the soundboard is heard. An
  input is shown like every other channel.
