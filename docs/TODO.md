# Roadmap and TODO

Status legend: **[ ]** open, **[~]** in progress, **[x]** done.

## Stage 2 plan

Each phase gets its own commit set, green CI and a `v0.2.0-alpha.N` prerelease. Priorities as in
Stage 1: latency, then real-time safety, then build/release, then features, then UI polish.

| # | Phase | Content | Status |
|---|---|---|---|
| 0 | Hardware fixes + groundwork | Mic fix (`v0.1.0-alpha.4`, confirmed on hardware). Schema versions and migrations for every JSON file. Fast shared mode as the default. Settings dialog with Audio / General tabs. **Equalizer as a normal voice effect** (catalogue, chain, graph node; graph schema v2) | [x] |
| 1 | Design system + window shell | Tokens, LookAndFeel, app menu, status chips (latency, CPU/dropouts), side strip with master fader, UI scale 75–200 %, focus rings, tooltips with shortcuts, accessibility handlers, `--screenshots` at 100 % and 150 %, CI `ui-screenshots` artifact. **Then STOP for screenshot feedback** | [ ] |
| 2 | Views + soundboard UI | Mixer / Voice / Soundboard / Graph views, cached waveform thumbnails, non-destructive trim and fades in pad JSON | [ ] |
| 3 | Effects | Gain, Gate, Compressor, Delay, Reverb, Chorus/Flanger, Distortion, Bitcrusher, Robot; pitch "Fast (granular)" mode; per-effect latency / no-allocation / NaN / CPU tests | [ ] |
| 4 | Monitoring | Optional second output (SPSC ring + drift compensation), safe on failure and replug, >30 ms warning | [ ] |
| 5 | Graph engine | Fan-out, `add`/`gain`/`delay`, per-path latency, alignment, crossfaded state-preserving swaps, Graph Voices, fail-safe (never the raw mic unless Bypass), CPU overload policy, templates | [ ] |
| 6 | Graph editor | Canvas, palette with search (incl. disabled "Neural Voice (coming soon)"), wires, undo/redo, inspector, JSON import/export | [ ] |
| 7 | Global hotkeys | `RegisterHotKey` + `GetAsyncKeyState` (no low-level hooks), conflict detection | [ ] |
| 8 | Audit + docs | Latency report, `v0.2.0` | [ ] |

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

- [ ] Investigate the user's 125 ms slowest UI frame and the 658 ms device open when changing
      the output (alpha.4 diagnostics).
- [x] Fallbacks are never remembered as the preference (`v0.2.0-alpha.2`, settings schema v5).
- [x] Generic auto-generated inspector for effects without a custom editor (Phase 3 effects).
- [~] 48 kHz vs 96 kHz latency (user report: 40 ms at 48 kHz, 10 ms at 96 kHz). Hypothesis: the
      devices' Windows format is 96 kHz, so Low Latency Mode can't open at 48 kHz and plain
      Windows Audio is used. "Auto (device rate)" + the read-only probe shipped in
      `v0.2.0-alpha.2`; **verify with the user's `--diagnostics` output**.
- [ ] Soundboard: resample clips to the device rate on load and on rate change (Phase 2, full
      soundboard). The rate audit found no other rate-dependent code left.
- [ ] Voice presets (Deep Voice, Chipmunk, Subtle Shift, Off-pitch) + My Library (Phase 4 / Part A).
- [ ] Pitch (Signalsmith) CPU is bursty: in a release build (measured in the sandbox, not on the
      user's PC) the worst 64-sample block at 96 kHz took 85 % (Balanced) and 180 % (Best quality)
      of the block period, while the average is under 4 %. Small buffers at 96 kHz could drop out.
      Spread the FFT work across blocks or process in a fixed internal block (Phase 8, or earlier
      if it shows up on hardware).
- [ ] Granular pitch: pitch-synchronous grain placement to reduce the ~42 Hz grain modulation
      (wobble on steady tones). Phase 8 backlog.
- [ ] Distortion / Bitcrusher: opt-in "Anti-alias" (low-latency oversampling, default off, with
      its latency reported honestly). Phase 8 backlog.
