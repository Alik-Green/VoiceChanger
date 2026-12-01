# Roadmap and TODO

Status legend: **[ ]** open, **[~]** in progress, **[x]** done.

## Stage 2 plan

Each phase gets its own commit set, green CI and a `v0.2.0-alpha.N` prerelease. Priorities as in
Stage 1: latency, then real-time safety, then build/release, then features, then UI polish.

| # | Phase | Content | Status |
|---|---|---|---|
| 0 | Hardware fixes + groundwork | Mic fix (`v0.1.0-alpha.4`, confirmed on hardware). Schema versions and migrations for every JSON file. Fast shared mode as the default. Settings dialog with Audio / General tabs. **Equalizer as a normal voice effect** (catalogue, chain, graph node; graph schema v2) | [x] |
| 1 | Design system + window shell | Tokens for every colour / font / size (views hard-code none, see [DESIGN.md](DESIGN.md)), three themes + accent, LookAndFeel, status bar with priority layout, side meter strip, Mixer rows that fill the height, dark title bar, per-monitor DPI + UI size (90–150 %), focus rings, `--screenshot`, CI `ui-screenshots` artifact (Windows), **Copy feedback report** (redacted), benchmark JSON artifact, [TESTING.md](TESTING.md), [DECISIONS.md](DECISIONS.md). Screenshot STOP replaced by self-review (owner, 2026-11-30) | [x] `v0.2.0-alpha.3` |
| 1b | Pitch worst case | Reduce Signalsmith worst-block spikes; p50/p99/max per mode at 48/96 kHz x 64/128/256; per-mode "minimum recommended buffer" in the UI from measured p99 + headroom. Done: `splitComputation` with 20 % shorter blocks (same latency), p99 down 5-10x; minimum buffer measured on the user's PC | [x] `v0.2.0-alpha.4` |
| 2 | Views + soundboard + library | **Required:** My Library + starter presets (Deep Voice, Chipmunk, Subtle Shift, Off-pitch). Also: remaining views, full soundboard (pads, waveform thumbnails, non-destructive trim/fades, resampling to the device rate), EQ view, Devices, Settings, workspaces, catalogue with search + categories, in-app shortcuts, `IPitchShifter` extraction. Done: soundboard engine + pads view + pad editor, My Library strip, catalogue dialog, shortcuts (F1), `IPitchShifter` | [x] `v0.2.0-alpha.5` |
| 3 | Effects | Shipped early in `v0.2.0-alpha.1` (Stage 2 Part B): Gain, Gate, Compressor, Delay, Reverb, Chorus/Flanger, Distortion, Bitcrusher, Robot; pitch "Fast (granular)"; per-effect latency / no-allocation / NaN / CPU tests | [x] |
| 4 | Monitoring | Optional second output (SPSC ring + drift compensation), safe on failure and replug, >30 ms warning. Done: `MonitorBridge` (wait-free ring, PI drift control, Catmull-Rom resampling, measured in tests), `MonitorOutput` (own shared-mode device, back-off + replug), Settings > Monitor tab, Monitor toolbar chip (Ctrl+H), mic-to-ears estimate in the latency card / report / diagnostics, settings schema v6, [D11](DECISIONS.md), TESTING E2 | [x] `v0.2.0-alpha.6` |
| 5 | Graph engine | Fan-out, `add`/`gain`/`delay`, per-path latency, alignment, crossfaded state-preserving swaps, Graph Voices, fail-safe (never the raw mic unless Bypass), CPU overload policy, templates. Done: per-connection latency alignment in `CompiledPlan` (follows bypass / mode changes with a 128-sample crossfade, mic vs soundboard never aligned, creative delay never compensated), faded plan swaps (3 ms out + 3 ms in, every node runs once per block and keeps its state), value-only edits without a swap, NaN/Inf blocks muted, `Blend` + `Time offset` nodes, `GraphRules`, six templates, graph voices in My Library (starter "Harmony"), custom topologies persisted as they are, fail-safe graph for an unusable `graph.json` (mic disconnected), `OverloadPolicy` (classifies, never drops effects), [D12-D14](DECISIONS.md), TESTING E3 | [x] `v0.2.0-alpha.7` |
| 6 | Graph editor | Canvas, palette with search (incl. disabled "Neural Voice (coming soon)"; replaced by the add menu in `v0.2.0`, [D17](DECISIONS.md)), wires, undo/redo, inspector, JSON import/export. Done: `GraphEditor` (drag / connect / re-wire / delete, zoom + pan, context menus, keyboard), `GraphDocument` (undo/redo, gestures, import/export, arrange; unit-tested), live apply with rule errors shown on the canvas, alignment badges on wires, the Voice view's inspector, templates menu, Save voice, Voice view lists custom graphs | [x] `v0.2.0-alpha.7` |
| 7 | Global hotkeys | `RegisterHotKey` + `GetAsyncKeyState` (no low-level hooks), conflict detection. Done: 10 actions (push to talk / mute, mute, bypass, monitor, stop sounds, next / previous / specific voice, specific pad), exclusive (registered, "taken" detected) or pass-through (polled every 5 ms, games still see the key; mouse 4/5, single modifiers), rules with explanations (typing keys, reserved Windows combos, F12, AltGr, duplicates, overlaps, in-app shortcut takeovers, removed targets), `MicGate` before the graph (5 ms / 10 ms ramps, 150 ms release tail, soundboard not gated, closed while keys are captured), Settings > Hotkeys tab with key capture, settings schema v7, voice hotkeys keep unsaved changes, [D15](DECISIONS.md), TESTING E4 | [x] `v0.2.0-alpha.8` |
| 8 | Audit + docs | Latency report, Stage 1 carry-overs (gate, chorus, robot, EffectNode crossfade/tail hold, LevelMeter, GraphRuntime multi-rate review), accessibility handlers for custom controls, backlog below, `v0.2.0`. Done: [LATENCY.md](LATENCY.md) (generated by `vc_bench --latency`), gate hysteresis, chorus / robot glides, alignment across rate changes tested, accessibility for segmented controls / labels / meters, tooltip and label fit, [D21](DECISIONS.md), TESTING E5. Added on request: **Noise Reduction** ([D20](DECISIONS.md)), one wire per input ([D16](DECISIONS.md)), add menu + category colours ([D17](DECISIONS.md)), New / Clear ([D18](DECISIONS.md)), wider ranges incl. 10 s delay ([D19](DECISIONS.md)) | [x] `v0.2.0` |

**Risks:** real-device latency, DPI scaling and global hotkeys can't be checked in CI; plan swaps
under load (TSan covers the logic, not the hardware); a second output device's clock drift.

**Cut first if time runs short** (from the end): global hotkeys, then monitoring polish, then
graph templates. Cuts get reported, and nothing ships half-finished.

## Later: multi-channel routing (requested, not scheduled)

### Several output channels, each with its own chain and device

Today there's one voice: mic → effects → one output. Wanted: several **output channels**, each
with its own effect chain and its own (virtual) output device. For example:

- Channel "Discord": mic → Equalizer only → virtual device A (picked as the mic in Discord)
- Channel "Game": mic → heavy effects (pitch, robot, …) → virtual device B (picked in game chat)

Notes for the design:

- The graph already supports fan-out from one input. What's missing is **multiple output nodes
  bound to different devices**.
- Every extra device has its own clock. Run one device as the master (callback-direct, zero added
  latency). Feed the others through SPSC rings with drift compensation, the same as the
  monitoring work in Stage 2 Part C. That adds latency on the secondary outputs: measure it and
  show it per channel.
- Virtual devices: VB-Cable offers one cable for free and more in paid packs; other options are
  VoiceMeeter or SteelSeries Sonar's virtual devices. Writing our own virtual audio driver is out
  of scope, because it needs kernel-mode signing.
- The soundboard needs a per-channel send (e.g. sounds into Discord but not into the game).
- UI: one row per channel in the Mixer, with its own chain in the Voice view.

### Several input channels with per-app assignment

Wanted: input channels such as **Media**, **Chat** and **Games**, and the ability to assign each
running app that makes sound to one of them, each channel with its own processing and level.

Notes for the design:

- Needs **per-application capture**. Options:
  - WASAPI **process loopback** (`ActivateAudioInterfaceAsync` with
    `AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK`, Windows 10 2004 / build 19041+). It captures
    one process tree, or everything except one.
  - Ask the user to point each app at a different virtual device (works everywhere, but takes
    manual setup).
- Listing "apps that are making sound": the `IAudioSessionManager2` session enumeration.
- Loopback capture runs on the system mixer clock, so it needs the same drift handling as above.
- Anti-cheat: process loopback is a documented user-mode API (no hooks or injection), which keeps
  it acceptable. Still, check before shipping.
- Privacy: capturing other apps' audio needs a clear on-screen indicator.

## Smaller TODOs

- [~] Investigate the user's 125 ms slowest UI frame and the 658 ms device open when changing
      the output (alpha.4 diagnostics). `v0.3.0`: the "slowest UI frame" included the engine's
      housekeeping tick (soundboard loading, settings saves, the device watchdog's reopen), so a
      device change showed up as a slow UI frame. Diagnostics now report UI work and the engine tick
      separately, name the slowest tick phase, and break every device open into close / driver
      open / check. The 658 ms is most likely the driver's own start-up (our code around
      `initialise()` is trivial); **confirm with the user's new `--diagnostics` output**.
- [x] Fallbacks are never remembered as the preference (`v0.2.0-alpha.2`, settings schema v5).
- [x] Generic auto-generated inspector for effects without a custom editor (Phase 3 effects).
- [~] 48 kHz vs 96 kHz latency (user report: 40 ms at 48 kHz, 10 ms at 96 kHz). Hypothesis: the
      devices' Windows format is 96 kHz, so Low Latency Mode can't open at 48 kHz and plain
      Windows Audio is used. "Auto (device rate)" + the read-only probe shipped in
      `v0.2.0-alpha.2`; **verify with the user's `--diagnostics` output**.
- [x] Soundboard: resample clips to the device rate on load and on rate change (`v0.2.0-alpha.5`,
      off the audio thread, windowed-sinc, see D8).
- [x] Voice presets (Deep Voice, Chipmunk, Subtle Shift, Off-pitch) + My Library (`v0.2.0-alpha.5`).
      The starter values are **estimated** starting points, not tuned on real voices yet.
- [x] Graph editor: marquee selection (Shift / Ctrl + drag on empty canvas; Shift adds), copy / paste between
      graphs (Ctrl+C / X / V, Ctrl+D duplicates, via the clipboard), minimap (top-right when the graph is bigger than the view; click or
      drag to move the view), parameter changes as undo steps (one per knob drag) (`v0.3.0`).
- [x] Overload policy: the status bar offers "use a larger buffer..." when it reports Overloaded;
      clicking asks first, then switches to the next size that at least doubles the buffer (`v0.3.0`).
- [x] Soundboard: per-pad hotkeys. Global ones in Settings > Hotkeys ("Play sound", Phase 7); in-app
      keys 1-9/0. The pad editor has its own "Hotkey" field too (`v0.3.0`).
- [x] Pitch (Signalsmith) CPU was bursty (worst 64-sample block at 96 kHz: 85 % Balanced, 180 %
      Best quality). Fixed in Phase 1b (`v0.2.0-alpha.4`): split computation, same latency.
- [x] Granular pitch: pitch-synchronous splices (cross-correlation picks where the next grain
      starts) replace the fixed two-tap grains; level wobble on steady tones fell from 5-7 dB to
      under 1.6 dB (D28, `v0.3.0`). Same 12 ms latency. Still needs listening on real voices.
- [x] Distortion / Bitcrusher: opt-in "Anti-alias" (4x oversampling, default off, 32 samples =
      0.7 ms at 48 kHz, reported; aliasing -19 dB -> -48 dB) (D27, `v0.3.0`).
- [x] Noise Reduction: "Method" = Spectral / Neural (RNNoise) / Both, plus a separate Voice
      Isolation node (D25, `v0.3.0`). Measured ~13 dB on white noise with RNNoise 0.1.1.
- [x] Graph editor: a node search field in the add menu ("Search..." at the top, or Ctrl+F / "/" on
      the canvas); parameter changes as undo steps (`v0.3.0`).
- [x] Delay played its echo again and again (35 % feedback by default). Default is now one echo;
      "Repeats" is opt-in, and old files reset exactly the old default (D22, `v0.3.0`).
- [x] Triggers ("when this happens, do that"), action nodes and subgraphs (D23, D24, `v0.3.0`).
- [ ] Keyword trigger: tune on real voices (synthetic tests only); consider a larger model or
      a grammar per keyword list if false triggers are common.
- [ ] Sound match trigger: tune the default sensitivity on real recordings.
- [x] Phase 8 audit: gate hysteresis, chorus / robot click-free changes, accessibility handlers,
      latency report (`v0.2.0`, D21).
