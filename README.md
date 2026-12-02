# VoiceChanger

A low-latency desktop voice changer and soundboard for Windows, written in C++20 with
[JUCE](https://juce.com) 8 and CMake.

![The Mixer: Microphone, Master (every app) and a Media channel as sources; the virtual mic and headphones as outputs](docs/screenshots/dark_mixer.png)

![The Graph view: one main graph, channels on the left, outputs on the right](docs/screenshots/dark_graph_channels.png)

**Screenshots of every view, theme and dialog:** [docs/screenshots](docs/screenshots/README.md).

> **Status: `v0.7.1`.** The microphone runs through a node graph inside the audio
> callback with **zero added latency** when no latency-adding effect is on. There are 27 voice effects
> (including a 4-mode pitch shifter, noise reduction and neural **voice isolation**), **triggers**
> ("say a word / clap / go above a pitch → play a sound, mute, switch voice"), reusable
> **subgraphs**, automatic device and rate selection with explained
> fallbacks, a themeable UI (Dark, Light, High contrast; accent; UI size), and a one-click
> feedback report, a soundboard (pads, trim, fades, loop, resampled to the device rate off the
> audio thread), **My Library** with starter voices and an optional **monitor** output to hear
> yourself on headphones, and a **graph editor** for voices with parallel paths (automatically
> latency-aligned), and **global hotkeys** (push-to-talk, mute, voice switching) that work while
> you are in a game.
>
> Docs: [testing checklist](docs/TESTING.md) · [latency report](docs/LATENCY.md) ·
> [design system / restyling](docs/DESIGN.md) · [decisions](docs/DECISIONS.md) · [backlog](docs/TODO.md)

**Latency comes first.** In Tier A (Bypass, or EQ only) the app adds **zero** algorithmic latency:
total latency is just the audio device's own buffering. Voice effects (Tier B) add measured,
reported latency that you can choose.

---

## Download and run

1. Open the [Releases](https://github.com/Alik-Green/VoiceChanger/releases) page.
2. Download `VoiceChanger.exe`, or `VoiceChanger-<version>-win64.zip`, which also contains this
   README and the third-party licences. Check the file against `SHA256SUMS.txt`:
   `Get-FileHash VoiceChanger.exe -Algorithm SHA256`
3. Run `VoiceChanger.exe`. You don't need to install anything: it is a single exe with the
   C++ runtime linked in statically.

**Windows SmartScreen warning:** the exe is **not code-signed**, so on first run Windows may show
"Windows protected your PC". Click **More info → Run anyway**. You only have to do this once per
version.

### Using it as a microphone in Discord, OBS, etc.

This app does **not** install a virtual audio driver. To route its output into other apps:

1. Install [VB-Cable](https://vb-audio.com/Cable/) (free) and reboot if asked.
2. In VoiceChanger → **Settings** (gear icon) → **Audio**: set **Microphone** to your real microphone and **Output** to
   **CABLE Input (VB-Audio Virtual Cable)**.
3. In Discord/OBS, choose **CABLE Output (VB-Audio Virtual Cable)** as the microphone.

On first launch the app picks VB-Cable as the output automatically if it finds it. If it can't
find a virtual cable, it **starts with the mic muted** to avoid speaker feedback.

The **Mixer** shows the routing on the *OUT 01* row (the virtual mic) ("plays into CABLE Input; in Discord
choose ... as the microphone"). **Name the mic...** there renames the cable's recording side, for
example to *VoiceChanger Mic*, which is then what Discord, OBS and games list (Windows asks for
administrator rights once; [D33](docs/DECISIONS.md) explains why this isn't a driver of our own).

### Channels and apps (like SteelSeries Sonar)

The **Mixer** has two lists ([D38](docs/DECISIONS.md)):

- **Sources**: your *Microphone*, **Master** and any *app channels* you add. Every app that
  plays sound starts in Master. Add an app channel (**Add channel > App channel**, e.g. "Media")
  and **drag Chrome onto it**: all of Chrome's sound then goes through that channel, with its own
  volume and meter. Drag it back to Master to undo.
- **Outputs**: *OUT 01* (usually the virtual mic, see above) and any you add, e.g. *Headphones*.
  Each has a device and a volume.

**The VoiceChanger switch** (the power button in the Mixer bar, the *VoiceChanger* chip in the top
bar and the tray menu) decides who plays your apps ([D41](docs/DECISIONS.md)):

- **On**: VoiceChanger records every app that plays sound (Windows 10 version 2004 or later),
  turns it down in the Windows volume mixer so you don't hear it twice (it shows at 0 there; see
  [D39](docs/DECISIONS.md) for why it isn't muted) and plays it **only through the main graph**. A
  channel that isn't wired to an output in the Graph view is silent.
- **Off**: VoiceChanger leaves every app alone (Windows plays them as usual) and sends nothing to
  your headphones or other outputs. Your voice still goes to the virtual mic.

Where a channel plays is decided only by the wires in the **Graph** view (by default *Master ->
Headphones*); each row's *Heard on* line says where it ends up and opens the Graph view. On an
app, a green light means its sound is coming through VoiceChanger right now, a green ring that it
is recorded but silent, grey that it plays normally. Quit, and every app gets its volume back
(even after a crash, the next start gives it back). More microphones, line ins or cables are in
**Add channel > More inputs**.

### System tray

Closing the window keeps VoiceChanger running in the system tray, so your voice keeps working.
Click the tray icon to open the window again, right-click for Mute mic, Bypass and **Quit**.
Settings > General turns this off.

### Hearing yourself (monitor)

With the output going to a virtual cable you hear nothing yourself. **Settings → Monitor**
sends the same signal (voice + soundboard) to a second device, e.g. your headphones: pick the
device, turn **Monitor on** (or use the **Monitor** toolbar button / **Ctrl+H**) and set its level.

- It runs on the second device's own clock. The app measures the clock difference and corrects
  it with a small drift buffer (and resamples if that device can't run at the main rate). This
  only affects the monitor: the main output is never delayed or resampled for it.
- The panel shows an **estimated** mic-to-ears latency (main input + effects + drift buffer +
  the monitor's driver-reported output latency) and warns above 30 ms.
- Exclusive mode is never used for the monitor, so the headphones stay usable by other apps.

### Global hotkeys (push-to-talk, mute, switch voice)

**Settings → Hotkeys** sets keys that work while another app (a game, Discord) has the focus:
push to talk, push to mute, mute on/off, bypass on/off, monitor on/off, stop all sounds,
next / previous voice, a specific voice, or a specific soundboard pad. Click **Add hotkey**,
choose the action, click the keys field and press the keys (Esc cancels, Backspace clears), or
start with **Add suggested keys** (Ctrl+Shift+F8–F11: no game or Windows uses them by default).

- By default the keys are **reserved** for VoiceChanger while it runs (Windows `RegisterHotKey`):
  other apps don't get them, and a combination another app already owns is reported in red.
- **Games still see the key** (default for push-to-talk / push-to-mute): VoiceChanger only reads
  the key state, so a game's own push-to-talk on the same key keeps working. Mouse buttons 4 / 5
  and a single key such as Left Shift work only this way. Conflicts can't be detected here.
- **Push to talk**: while configured, your voice is sent only while the key is held (plus 150 ms
  so word endings aren't cut); soundboard sounds still play. The mic track and the Hotkeys tab
  show whether the mic is open.
- No keyboard hook is installed (anti-cheat friendly). Typing keys without Ctrl/Alt, F12,
  Alt+Tab-style Windows combinations and duplicates are refused with an explanation.
- A voice hotkey never loses work: unsaved changes to the current voice are first kept in
  My Library as "<name> (unsaved)".
- Hotkeys don't reach VoiceChanger while an app running **as administrator** has the focus
  (Windows blocks that), unless VoiceChanger runs as administrator too.
  The main output device can't also be the monitor.
- If the device fails or is unplugged, the voice keeps running; the monitor retries with
  back-off and comes back when the device is plugged in again. Your choice is kept.

> ⚠️ **Not yet tested with VB-Cable:** we don't yet know which WASAPI device modes (Exclusive / Low
> Latency / Shared) work with VB-Cable. This needs testing on a real machine.

### Command line

| Flag | Purpose |
|---|---|
| `--version` | Print the version and exit |
| `--selftest` | Offline self-test: no window, no audio device. Exits 0 on pass, 1 on fail. Prints a report |
| `--list-device-modes` | List the audio device modes compiled into this build (opens no device) |
| `--engine-selftest` | Device-handling scenarios against simulated Windows devices (no hardware; your settings are untouched). Exits 0 on pass |
| `--diagnostics [--json-out <file>]` | Read-only device probe + the open plan for your saved preference, as text and JSON. **No window, no audio stream, writes no settings** |
| `--diagnostics-live` | Open the saved/default audio devices for ~4 s and print a device + microphone-health report (no window) |
| `--screenshot <dir>` | Render every workspace in each theme to PNGs offscreen, for UI review. Opens no device and writes no settings |

`VoiceChanger.exe` is a GUI app. When piping its output in PowerShell, use
`.\VoiceChanger.exe --selftest | Out-String` so the shell waits for it.

### Reporting a problem

Open **Settings → General → Copy feedback report** and paste the result into a GitHub issue. It
contains the app and Windows versions, the audio diagnostics, a settings summary and the last
warnings and errors. Your Windows user name, full name, PC name and home folder are removed
automatically. Audio device names are kept, because they are needed to diagnose latency. The
step-by-step hardware checklist is in [docs/TESTING.md](docs/TESTING.md).

### Troubleshooting: no microphone sound

Choose the microphone in the **Microphone** row of the Mixer view: the **Records from** dropdown is
always visible there. The line under it shows what the app detects, and a red banner explains any
problem:

| What the app says | Usual cause and fix |
|---|---|
| *The microphone is sending pure silence* | Windows is blocking microphone access. Open **Settings → Privacy & security → Microphone**, turn on **Microphone access** and **Let desktop apps access your microphone**. Also check any mute switch on the mic or headset |
| *The selected input is not a microphone* | A virtual cable ("CABLE Output") or **Stereo Mix** is selected. These are silent unless something plays into them. Pick your real mic (they're labelled "not a microphone" in the list) |
| *No microphone selected* | Choose one in the dropdown. If the list is empty, check that the mic is plugged in and enabled in **Settings → System → Sound → Input** |
| *The audio device stopped responding* | Another app may hold the device in exclusive mode, or it was unplugged. Try **Windows Audio** (shared) as the Device mode in Settings → Audio |
| *Muted to prevent feedback* | On first launch without a virtual cable the mic starts muted. Click **Unmute** in the banner (use headphones) or pick an output in Settings → Audio |

On first launch the app now prefers your Windows default microphone, but skips virtual cables and
Stereo Mix in favour of a real input.

If the chosen **Device mode** can't open your devices (Low Latency and Exclusive Mode need the
mic and output to share a sample rate, and Exclusive can't share a device with apps like
SteelSeries Sonar), the app switches to **Windows Audio** (shared) and says why in Settings → Audio. It never swaps your microphone for a
different one, except temporarily while a saved headset is unplugged or asleep. It switches back
when the headset returns.

To report a problem, click **Copy diagnostics** (in the banner or in Settings → Audio) and paste the
text. Or run `.\VoiceChanger.exe --diagnostics-live | Out-String`. It lists the device mode, the selected
devices, input channels, callback count, input health, the last input peak, the mute state and
every available device. For latency questions, use **Settings → Audio → Why this latency? → Copy
report**, or `.\VoiceChanger.exe --diagnostics | Out-String` (no stream opened).

---

## Latency

### What the app shows

The bottom bar breaks latency down into parts:

| Part | Source |
|---|---|
| Input | **Reported by the driver** (`AudioIODevice::getInputLatencyInSamples`). For WASAPI, JUCE reports the stream latency plus one buffer |
| App | Algorithmic latency of the app's processing graph (critical path). **0 in Tier A** |
| Output | **Reported by the driver** (`getOutputLatencyInSamples`) |
| Total | Sum of the above, in ms and samples |

Driver-reported values **can be inexact**. Latency that the app **cannot see** includes:

- the virtual cable (VB-Cable) buffering;
- the receiving app (Discord, OBS) and its own buffering and network jitter buffer;
- extra buffering or drift correction inside the driver when **input and output are different
  devices**. Separate devices run on separate clocks, so they drift apart over time.

The tier indicator reads **"Zero app latency"** in Tier A, and **"+X ms from effect"** when a voice
effect is active. Every effect's latency at every sample rate, and how each number is checked, is
in the [latency report](docs/LATENCY.md).

### Device mode ("Device mode" selector)

JUCE 8 exposes three WASAPI modes as separate device types, and all three are compiled into the
release build (CI checks this with `--list-device-modes`):

| Mode | Notes |
|---|---|
| Windows Audio (Low Latency Mode) | **Default.** Shared mode with `IAudioClient3` small engine periods (Windows 10+, driver-dependent). Other apps keep using the devices |
| Windows Audio | Plain shared mode, the fallback. Uses the Windows engine period (~10 ms) and ignores the buffer size. Opens almost anything |
| Windows Audio (Exclusive Mode) | Opt-in. Bypasses the Windows mixer, but **locks the device** so Discord, Sonar or games can't use it |

The default is **Auto (lowest latency)**: Low Latency Mode, then plain Windows Audio. Exclusive is
never picked automatically. You can choose any mode explicitly.

**Preference vs actual (since `v0.2.0-alpha.2`).** What you choose (mode, devices, sample rate) is
saved as your *preference*. If it can't open, the next option is used **for this session only**;
the fallback and its reason (including JUCE's error text) are shown in the status bar tooltip and
in Settings → Audio → *Why this latency?*. The preference is retried on every launch, on every
device / mode / rate change, when the Windows device list changes, and when a device's Windows
format changes (re-checked every ~5 s while a rate fallback is active). `settings.json` keeps
what opened last under `lastOpened`, for information only. Settings schema v5 resets an older
saved mode and rate to Auto once, because older versions saved fallbacks as if you had chosen them.

### Sample rate: Auto (device rate)

**Auto (device rate)** is the default. Before opening, the app reads each selected device's
Windows mix format (rate, channels, bit depth) with a read-only probe. It opens no stream.

- **Both devices at the same rate** (and at or below *Max auto rate*): it opens at that rate, so
  Low Latency Mode can work without any rate conversion.
- **Different rates**: JUCE runs mic and output at one rate, and Low Latency Mode only opens at
  each device's own Windows rate. So the app opens plain Windows Audio at one device's native
  rate, and Windows converts the other one. The app does **no** resampling of its own. It names
  the odd device, shows each device's rate, and tells you which Windows setting fixes it
  (*Sound settings → device → Format*, or *Control Panel → Sound → Properties → Advanced → Default
  Format*).
- **Above Max auto rate** (48 / 96 / 192 kHz, default 96): treated like a mismatch.
- **Probe unavailable**: 48 kHz, Low Latency tried first, and the reason is shown.

The probe reads the following (anything it can't read is reported as unavailable, not guessed):

- friendly name and endpoint ID;
- the mix format;
- the shared-mode engine periods (`IAudioClient3::GetSharedModeEnginePeriod`: default,
  fundamental, min, max);
- the device periods;
- the exclusive-mode rates the driver accepts;
- whether the device looks virtual (by name: Sonar, VB-Audio, Voicemeeter…).

It uses only documented Windows SDK interfaces. It never changes Windows settings.

The 48 vs 96 kHz difference seen on the HS80 + Sonar setup is still a **hypothesis**. The probe
output (*Copy report* or `--diagnostics`) is how it gets checked.

Every effect is tested at 44.1 / 48 / 88.2 / 96 / 192 kHz in CI (**measured in CI**). The tests
check three things at each rate:

- latency in ms is the same as at 48 kHz;
- no NaN;
- the Tier A chain is exactly 0 samples.

They also check that time-based parameters (delay time, EQ frequency, compressor attack,
bitcrusher rate) mean the same thing at every rate.

### Buffer size

Buffer sizes go down to 32 samples, if the device offers them. With **Auto** on (the default), the
app opens the smallest available buffer. If dropouts appear, it steps up one size at a time, and
keeps the first size that runs for a few seconds without dropouts. The dropout counter combines:

- discontinuities that the WASAPI driver flags on the input stream;
- callbacks that overran their time budget (JUCE's load measurer).

Some output underruns may not be reported by the driver. The bottom bar warns you while the buffer
is underrunning.

### Threading and priority

- The mic → output path runs **directly in the device callback**. There is no FIFO, no block
  accumulation, no resampling and no thread hop. The live path runs at the device sample rate
  (48 kHz by default).
- JUCE's WASAPI backend runs the audio thread at high priority and registers it with **MMCSS
  "Pro Audio"** (`AvSetMmThreadCharacteristicsW`). We verified this in the JUCE source rather than
  assuming it.
- At startup the app opts out of **Windows power throttling (EcoQoS)**, so audio keeps full
  priority when the window is minimised or in the background.
- The audio thread never allocates, locks, does file I/O or logs. CI enforces this with an
  allocation guard.

### What CI can and cannot prove

CI runners have **no audio hardware**. CI measures and tests algorithmic latency, bit-exactness,
processing correctness, real-time allocation safety and CPU cost.
**Real device latency, WASAPI behaviour and glitch-free playback are UNTESTED until the exe is run on
a real Windows machine.**

---

## Building from source

Requirements: CMake ≥ 3.25 and Ninja. On Windows you also need Visual Studio 2022 (or newer) with
the C++ workload, and you must build from an **x64 Native Tools / Developer** prompt. On Linux
(core library and tests only) you need GCC ≥ 11 or Clang ≥ 14, plus pkg-config.

All dependencies are downloaded by CMake `FetchContent`. Each one is pinned to an exact commit and
verified by SHA-256.

```bash
# Windows: full app + tests (static CRT /MT, /O2)
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
build\windows-release\VoiceChanger_artefacts\Release\VoiceChanger.exe --selftest

# Linux: vc_core + tests only (no GUI, no X11/ALSA needed)
cmake --preset linux-release        # or linux-debug, linux-asan, linux-tsan
cmake --build --preset linux-release
ctest --preset linux-release
```

### Layout

```
src/core    vc_core: Tier A passthrough, meters, latency maths, settings JSON, self-test
src/app     main, audio device engine, platform tuning (EcoQoS), console output
src/ui      theme (design tokens, live Theme, VcLookAndFeel), components (Meter, Knob,
            Fader, ToggleChip, SegmentedControl, Card, RowHeader, Dropdown, Dialog, Toast,
            vector icons), panels (Voice chain, EQ inspector, Settings with Audio/General tabs, Graph editor), MainComponent
tests/      CTest suite (Linux + Windows), allocation guard
scripts/    CI helpers (exe verification, licence file generator)
```

`vc_core` has **no GUI or audio-device dependencies**. The Linux CI job builds it with
`VC_BUILD_APP=OFF`, so the build fails if GUI or device code ever leaks into it.

### CI and releases

- `.github/workflows/ci.yml` runs on every PR and on pushes to `main`:
  - Linux core tests in Release, ASan+UBSan and TSan builds;
  - a Windows MSVC Release build that runs CTest, the headless self-test, `--version` and
    `--list-device-modes`, plus a static-CRT check, then uploads the exe as a workflow artifact.
- `.github/workflows/release.yml` runs when a `v*` tag is pushed. It builds, tests and self-tests
  the exe, and only then publishes a GitHub Release with `VoiceChanger.exe`,
  `VoiceChanger-<version>-win64.zip` and `SHA256SUMS.txt`. Tags that contain a hyphen
  (e.g. `v0.1.0-alpha.1`) are published as pre-releases.

---

## ASIO (off by default)

The CMake option `VC_ENABLE_ASIO` is **OFF**, and released builds contain no ASIO code.

- JUCE 8.0.17 **bundles** the Steinberg ASIO headers. We don't download or commit any SDK. The
  headers are dual-licensed: either the **proprietary Steinberg ASIO licence**, which requires a
  signed agreement with Steinberg before you publish software, or **GPLv3**. Distributing an
  ASIO-enabled exe means complying with one of these. We will only enable it if the project owner
  explicitly decides to.
- Practical limitation: an ASIO driver handles **both input and output on one device**. That makes
  it awkward to send audio to a virtual cable such as VB-Cable, which is a separate device. WASAPI
  is the recommended path for this app.

## MP3 support

The soundboard decodes MP3 with **JUCE's own MP3 decoder** (`JUCE_USE_MP3AUDIOFORMAT=1`),
which is covered by the JUCE licence. JUCE ships it with a disclaimer that it is not guaranteed to
be free of third-party IP claims, and that enabling it is at your own risk. The key MP3 patents are
widely reported to have expired by 2017. This is not legal advice: if you distribute the app
commercially, check for yourself.

## Licensing

- **This project's source code is MIT-licensed** (see [`LICENSE`](LICENSE)). The exe it builds
  also contains JUCE, so the points below apply to the exe as a whole.
- **JUCE is dual-licensed: AGPLv3 or commercial.** This project uses JUCE under the **AGPLv3**.
  A public repository that distributes a JUCE-based exe must comply with the AGPLv3, including
  making the complete corresponding source available to everyone who receives the exe, **unless you
  hold a commercial JUCE licence**.
- Third-party licences for everything compiled into the exe are in
  [`THIRD_PARTY_LICENSES.txt`](THIRD_PARTY_LICENSES.txt). Regenerate it with
  `scripts/gen_third_party_licenses.py`.
- Signalsmith Stretch (pitch engine, Phase 4) and Signalsmith Linear are MIT-licensed.
- RNNoise (voice isolation, `v0.3.0`) is BSD-3-Clause; PocketSphinx and its US-English model
  (Keyword trigger) are under BSD-style licences. Both are built from pinned source archives
  (`cmake/ThirdPartyVoice.cmake`). Speech recognition runs **on your PC**; no audio leaves it.

---

## Audio graph

The live path is a small node graph, compiled into a flat plan for the audio thread.

- **Nodes** (`src/graph/IAudioNode.h`) declare ports, parameters (descriptors that drive an
  auto-generated UI), latency and bypass. Parameters are atomics: any thread may set them.
- **`NodeGraph`** is the data model: topological sort (Kahn), cycle rejection, validation, JSON.
- **`CompiledPlan`** pre-allocates every buffer. Linear chains run **in place** in one buffer and
  the last buffer is the device output itself, so Tier A costs one copy, like a plain passthrough.
  Bypassed nodes, and an EQ with every band off, are **skipped entirely** (bit-exact, no latency).
  Plan latency is the **critical path** (longest path), not the sum of all nodes.
- **`GraphEngine`** swaps plans with one atomic exchange at the start of a block, faded (~3 ms out,
  ~3 ms in; nodes shared by both plans keep their state). The old plan is freed later on the
  message thread, never on the audio thread. Value-only edits don't swap at all. Blocks with
  NaN/Inf are muted ([D13](docs/DECISIONS.md)).
- **Latency alignment:** inputs of a node that derive from the same source (e.g. a dry path next
  to a pitch shifter) are delayed per connection so they arrive together, recomputed every block
  (bypass and mode changes crossfade). Microphone vs soundboard and creative delays are never
  aligned ([D12](docs/DECISIONS.md)).
- **Fail-safe:** a saved voice that can't run starts with the microphone disconnected and a
  banner, never the raw mic. CPU overload is reported, effects are never dropped
  ([D14](docs/DECISIONS.md)).

Built-in node types: `input` (a channel: microphone, Master, an app channel, the **Soundboard**),
`output`, `eq`, `mixer`, `add`, `blend` (A/B crossfade), `limiter`, the voice effects below, the
stereo / 3D / control / creative nodes (below), the trigger and action nodes, and subgraphs.
A disabled "Neural Voice (coming soon)" entry is in the add menu.

### Triggers and actions ("if this happens, then do that")

Trigger wires (dashed) carry events instead of audio ([D23](docs/DECISIONS.md)). **Detectors**
sit inline: audio passes through unchanged (zero latency) and a second output, *Trigger*, fires.

| Detectors | Logic | Actions |
|---|---|---|
| Level, Pitch (above / below / between), Voice Activity (neural), Clap / Hit, **Sound Match** (sounds like a recorded or chosen reference), **Keyword** (offline speech recognition, English) | Button, Timer, Trigger Delay, Hold, Toggle, Every Nth, Chance, Cooldown, Logic (and / or / xor / not) | **Play Sound** (a soundboard pad: play, stop, play while on, stop all), **App Action** (mute, bypass, next / previous voice), **Show Message**, **Trigger Gate** and **Switch** (act on the audio, sample-accurate) |

**Play Sound** works on its own: its sound goes through the main graph's **Soundboard** input
([D41](docs/DECISIONS.md)). Wire its **Sound** output somewhere and that pad plays only
through that wire instead (e.g. into one output channel). The **Keyword** trigger double-checks
every detection (long enough, voiced, louder than the room), so noise, breathing and clicks don't
fire it; its readout counts what it ignored ([D29](docs/DECISIONS.md)).

App actions run on the message thread (up to ~35 ms after the trigger); audio actions are
sample-accurate. Templates: "Clap to play a sound", "Say a word to play a sound", "Robot when you
squeak". The Keyword model (~5 MB) is embedded in the exe and unpacked once to
`%APPDATA%/VoiceChanger/speech/` ([D26](docs/DECISIONS.md)).

### The main graph

There is **one main graph** ([D38](docs/DECISIONS.md)). Channel nodes are on the left (your
microphone, Master, app channels, extra inputs), Output nodes on the right (the virtual mic,
headphones, ...), and everything in between is effects and **subgraphs**, which can nest. Wires
into one output are summed. By default: *Microphone -> Voice -> Virtual mic*, where **Voice** is a
subgraph; picking a voice from My Library (the picker in the bar, or a voice hotkey) replaces what's
inside it. To put a reverb on your music only, wire *Media -> Reverb -> Headphones*. Changes are
live and saved automatically.

The **Graph** menu holds Add node, New subgraph, Templates (they become the Voice), Import (a
graph file becomes a subgraph), Save to My Library, Arrange, Fit and the subgraph actions; Undo
and Redo stay as buttons. A channel node may be used more than once and inside subgraphs; Output
nodes live in the main graph only. Extra devices run on their own clock through a
drift-compensating buffer, so they add a few ms; the main output adds nothing
([D30](docs/DECISIONS.md)). Graphs and channels from v0.6 are migrated: each old output graph becomes a
subgraph in front of its output (a copy of the old file is kept as `graph.v0.6.json`).

### Stereo, 3D sound and control values (v0.8.0)

**Control wires** (square ports, pink) carry a *number that changes over time*: a direction in
degrees, a pitch in Hz, a level ([D40](docs/DECISIONS.md)). Any control input that isn't wired
uses the node's own knob instead.

| Group | Nodes |
|---|---|
| **Stereo** | **Pan** (a position, or balance a stereo sound), **Left / Right** (only in the left ear, only right, swap, mono, invert one side...), **Stereo Split / Join** (left/right or mid/side as separate wires), **Headphone Crossfeed** (speakers-on-headphones) |
| **3D / Spatial** | **3D Panner** (HRTF: puts a sound in any direction around and above you on headphones, with distance and glide; direction, height and distance can be control wires), **Direction Detector** (where is a sound coming from? binaural game audio via the ears' time and level differences, or a stereo mix by its balance; outputs the azimuth and a confidence), **Direction Enhancer** (exaggerates the level difference between the ears in four bands: footsteps easier to place; 100 % = untouched), **Doppler** (pitch bend as a sound moves towards / away from you) |
| **Control** | Value, LFO, Envelope Follower (level), **Pitch Follower** (Hz or note), **Map Range** (e.g. 80-400 Hz -> -90..90 degrees, linear / S-curve / exponential / logarithmic), Math, Smooth (angle-aware), Trigger to Value, Sample & Hold, Random Value, Value Trigger, **Controlled Volume** and **Sweep Filter** (audio shaped by a value), Tone generator |
| **Dynamics** | Ducker (music down while you talk), Auto Level, Transient Shaper, Expander, **Multiband Compressor** |
| **Creative** | Crossover (bass / mids / highs as three wires that add back up exactly), Exciter, Octaver, Reverse, Granular cloud, **Looper** (record / overdub / play by trigger), **Spectral Freeze** (hold a moment as a drone) |

The HRTF is the MIT KEMAR dummy-head set (Bill Gardner and Keith Martin, MIT Media Lab;
diffuse-field equalised, minimum phase, 128 taps, 710 directions, embedded; regenerate with
`scripts/make-hrtf-data.py`). Front and back sound alike to two ears, so the Direction Detector
answers -90 (left) .. 90 (right) by default.

Templates: *Only in the left ear*, *Pitch picks the direction* (low notes left, high notes right),
*Circling around your head*, *Siren fly-by*, *Loop yourself*, *Freeze a note*; subgraphs (Add node >
Subgraphs) for app channels: *Game footsteps enhancer*, *Left ear only*, *Speakers on headphones*,
*Where is it? (direction)*.

### Subgraphs

**Graph > Subgraph > New empty subgraph** (or Add node > Subgraphs) makes your own: it opens
straight away with an Input and an Output node; add nodes in between. Or select nodes and press **Ctrl+G**: they become one **Subgraph** node whose inputs and outputs are
the wires that crossed the selection. Double-click to open it (breadcrumbs / Esc to go back),
Ctrl+Shift+G to expand it. Every instance shares one definition, so editing it changes them all;
the add menu's **Subgraphs** has ready-made ones (Walkie-talkie, Giant, Alien, Clean-up, Scream
detector) and the ones in the current graph. Inside, **Subgraph Input / Output** nodes are the
ports (audio or trigger; ordered top to bottom). At run time subgraphs are flattened, so they
cost nothing extra ([D24](docs/DECISIONS.md)).

**One wire per input.** Connecting a second wire to an input replaces the old one (one undo
step); to mix signals, use `add`, `blend` or the mixer. Graphs saved by earlier versions with
several wires into one input still load and run (the wires are summed) with a warning
([D16](docs/DECISIONS.md)).

**Voices and effects.** A voice is `Mic → effect 1 → … → effect N → Mixer (+ soundboard) →
Limiter → Out` (`src/graph/VoiceChain.h`). Effects are ordinary graph nodes picked from the
catalogue (node types with `isUserEffect`), and the same effects work in custom graphs. The
**Equalizer** is one of them: add as many as you like, anywhere in the chain. Editing the chain
is state-preserving (unchanged effects keep their instance and filter state). The global
**Bypass** skips every effect without touching each effect's own on/off switch.

Graph JSON (`schemaVersion` 3):

```json
{"schemaVersion": 3,
 "nodes": [{"id": "eq_1", "type": "eq", "params": {"p1_on": 1, "p1_gain": 4.5}, "pos": [160, 0], "bypassed": false},
           {"id": "trig_keyword_1", "type": "trig_keyword", "props": {"keyword": "banana"}, "pos": [320, 0]}],
 "connections": [{"from": "mic:out0", "to": "eq_1:in0"}, {"from": "eq_1:out0", "to": "mixer:in0"}],
 "subgraphs": [{"id": "sg_1", "name": "Radio", "nodes": [], "connections": []}]}
```

Schema 3 (`v0.3.0`) added text properties (`props`) and subgraph definitions; v2 files load
unchanged except that a Delay with the old default of 35 % repeats is reset to one echo
([D22](docs/DECISIONS.md)).

Schema 1 had fixed `in_eq` / `out_eq` nodes. The v1 → v2 migration keeps each one that had a
band switched on as an Equalizer effect (`eq_1`, `eq_2`, in that order) and drops flat ones (they
were skipped anyway). The old Output EQ now sits before the mixer, which sounds the same with an
empty soundboard.

### Voice effects

| Effect | Latency | Notes |
|---|---|---|
| Equalizer | 0 | 6 bands (HPF, low shelf, 3 peaks, high shelf); flat = skipped |
| Gain | 0 | −60 to +36 dB (0 dB at the knob's centre) |
| Noise Gate | 0 | threshold, attack, hold, release, range; 6 dB hysteresis (no chatter at the threshold) |
| Noise Reduction | ~11 ms (Neural +20 ms) | **Method**: Spectral, Neural (RNNoise) or Both. Spectral: steady background noise (fans, hiss, hum): STFT with a Wiener gain from a continuously learned noise floor; Reduction 0–40 dB, Threshold, Release, "Voice band only" (also cuts rumble below 100 Hz and hiss above 9 kHz). 511 samples at 44.1/48 kHz, 1023 at 88.2/96 kHz, 2047 at 192 kHz, **measured in CI** at every rate ([D20](docs/DECISIONS.md)) |
| Compressor | 0 | feed-forward, soft knee, **no lookahead**; make-up up to +36 dB |
| Delay | 0 | **one echo** after Time, up to 10 s (500 ms at the knob's centre); **Repeats** 0–95 % (default 0, soft-clipped loop), tone; Mix 100 % gives only the delayed copy (slapback / doubling). Creative delay = time |
| Reverb | 0 | Freeverb-style (8 combs + 4 allpasses), pre-delay up to 500 ms, width |
| Chorus / Flanger | 0 | creative delay 12 ms / 1 ms (part of the sound); rate 0.05–10 Hz; mode and depth changes glide (no click) |
| Distortion | 0 (0.7 ms with Anti-alias) | soft / hard / fuzz; opt-in **Anti-alias** = 4x oversampling, 32 samples, aliasing −19 → −48 dB ([D27](docs/DECISIONS.md)) |
| Bitcrusher | 0 (0.7 ms with Anti-alias) | bits + sample-rate reduction (down to 1/64); same Anti-alias option |
| Robot | 0 | comb resonator (40–800 Hz, glides on change) + ring modulator |
| Pitch Shift | per mode | Lowest latency 20 ms, Balanced 50 ms, Best quality 120 ms (Signalsmith Stretch), Fast (granular) 12 ms with pitch-synchronous splices ([D28](docs/DECISIONS.md)). Values at 48 kHz, **measured in CI** by cross-correlation and equal to the reported value |
| Voice Isolation | 20 ms | RNNoise neural network: keeps speech, removes keyboard, clicks, fans, traffic, music. 959 samples at 48 kHz, measured in CI at every rate ([D25](docs/DECISIONS.md)) |
| De-esser | 0 | turns down harsh S / SH only when they are loud |
| Hum Remover | 0 | 50 / 60 Hz and harmonics (notches) + rumble filter |
| Filter | 0 | low / high / band-pass, notch; resonance |
| Tremolo / Auto-pan | 0 | volume wobble or left-right movement |
| Vibrato | 0 | pitch wobble (short modulated delay, reported as creative delay) |
| Phaser | 0 | allpass sweep |
| Auto-wah | 0 | envelope-following band-pass |
| Ring Modulator | 0 | Dalek / alien / bell |
| Frequency Shifter | 0 | single-sideband shift by Hz (inharmonic) |
| Vocoder | 0 | your words on a built-in synth carrier (8–32 IIR bands) |
| Whisper | 0 | breathy, unvoiced (the vocoder with a noise carrier) |
| Radio / Telephone | 0 | telephone, AM radio, walkie-talkie, megaphone, old record |
| Stutter | 0 | glitchy slice repeats; a trigger input can fire it |
| Stereo Width | 0 | width, pan, Haas widening |

- `getLatencySamples()` is real processing latency (counted in the chain/plan latency).
  `getCreativeDelaySamples()` is delay that *is* the effect (echo time); it is shown separately
  and never "compensated".
- Every effect switches on/off with a ~20 ms crossfade. An effect with latency runs its
  latency as pre-roll before fading in. Switched off and silent, it is skipped (costs nothing).
- Delay and Reverb keep ringing after being switched off (their input fades, the tail plays out),
  then they are skipped.
- Pitch Shift below 100 % mix delays the dry signal by the pitch latency so dry and wet line up.
- **Pitch Shift worst-case CPU.** Signalsmith Stretch would normally do a whole analysis and
  synthesis frame in the one callback where that frame is due. At small buffers that single
  block could take longer than the audio it produces: before this change, Best quality at
  96 kHz / 64 had a p99 of 168–185 % of the block period (measured in the sandbox release
  build). The Stretch modes now use `splitComputation`, which spreads each frame over the
  following callbacks. The STFT block and interval are 20 % shorter, so **latency is
  unchanged** (20 / 50 / 120 ms). The p99 dropped to 3–16 % across 48/96 kHz × 64/128/256
  (`vc_bench`: mean / p50 / p99 / p99.9 / max per mode, in the CI job summary and the
  `bench-*` JSON artifacts).
- **Minimum recommended buffer.** The Pitch Shift settings show the minimum buffer for every
  mode, **measured on your PC** at the current sample rate. The app times each mode at
  32–1024 samples on a background thread. The minimum is the smallest size whose p99 block
  time is at most 50 % of the period (headroom for the rest of the chain) and whose p99.9
  block time is under 100 %. Only sizes that were actually measured are recommended. A
  warning appears if your current buffer is below the active mode's minimum.
- Safety: any non-finite sample (NaN/inf) is replaced and the effect restarts clean; denormals
  are flushed in feedback loops; feedback is capped and soft-clipped.
- CI per effect: no allocation on the audio thread (allocation guard), NaN/inf + extreme
  parameter fuzz, crossfaded bypass without clicks, tails, no runaway feedback, CPU at
  64/128/256-sample blocks (`tests/test_effects.cpp`).
- Settings are generated from each effect's parameter descriptors (`EffectInspector`).

An input port takes one connection (see "One wire per input" above). Mixer levels go up to
+24 dB. (The old Time offset node was removed in 0.4.0: it did the same as a Delay at Repeats 0
and Mix 100 %, and saved graphs that use it load as exactly that.)

The limiter has **no lookahead** (zero latency): attack is instant and output never exceeds the
ceiling (default −1 dBFS); very fast peaks are reduced abruptly, which can distort slightly.
Below the ceiling it leaves samples untouched.

---

## User interface

A flat, dark-by-default design drawn entirely by the app: a custom LookAndFeel paints every
control, and dialogs and notifications are in-app (no native message boxes). All colours,
radii and spacing come from design tokens (`src/ui/theme/ThemeTokens.*`); nothing is hard-coded.

- **Look**: a "studio" theme inspired by hardware mixers: charcoal panels, segmented LED meters
  (green / amber / red), fader caps with a red line, mono caps labels and a studio-red accent
  (other accents in Settings > General).
- **Workspaces** (top bar): **Mixer** (Sources and Outputs, one row each: strip with fader, LED
  meter and mute | device and its status (e.g. the virtual-mic routing) or the apps, dragged
  between rows | **Heard on** (sources) or **Comes from** (outputs); the **VoiceChanger** power
  switch and **Add channel** in the top bar),
  **Soundboard** (a **Favorites** row at the top (star a pad); pads with an icon and waveform; drop
  files or **Add sounds**; per pad: name, trim, fades, volume, restart / overlap / toggle, loop, 18
  colours and an icon (60 built-in Lucide icons, or picked automatically from the name: "Air horn"
  gets a megaphone); keys 1-9 and 0 play the first ten, Esc stops
  all) and **Graph** (one bar: the **Graph** menu, the voice picker, Undo / Redo, Save to My Library;
  node editor for the one main graph: right-click, double-click or **Add node**
  opens a menu with icons, **Search...** (also Ctrl+F) and one submenu per category; node
  outlines are coloured by category; drag to connect, Undo / Redo buttons and the **Graph** menu (Add node, New graph, templates,
  saved graphs, Save / Save as, JSON import/export, arrange, subgraphs); edits apply live and are
  saved automatically; a switched-off node is a grey dashed box marked OFF (its input goes
  straight to its output); a Keyword trigger lists what it heard recently and why each one did or
  didn't fire; a graph with errors is not applied and the reason is shown on the canvas; Shift+drag
  marquee selection, Ctrl+C / X / V copy and paste between graphs, a minimap when the graph is
  bigger than the view, knob drags as undo steps, subgraphs; see [TESTING E3, E6](docs/TESTING.md)).
- **My Library** (the voice picker in the Graph view's bar): starter voices (Clean, Deep Voice,
  Chipmunk, Subtle Shift, Off-pitch, and the graph voice Harmony; read-only, values untuned
  estimates) and your own (Graph > Save to My Library saves a subgraph). Picking one fills the
  Voice subgraph. Saved in `library.json`. **F1** lists the in-app shortcuts
  (Ctrl+1..3 switch Mixer / Soundboard / Graph).
- **Master meter strip** on the right: input and output peak meters with a dB scale, peak hold
  and a clip indicator (click to reset).
- **Status bar**: device, sample rate, buffer, CPU, latency breakdown, tier and dropouts.
- **Settings** (gear icon), four tabs. **Audio**: device mode, microphone, output, sample rate,
  buffer, diagnostics. **Monitor**: hear yourself on a second device (see above). **Hotkeys**:
  global hotkeys (see above). **General**: Dark / Light / High-contrast themes, seven accent presets (studio red by default) plus a
  custom colour picker, and a customisable toolbar (show/hide/reorder). Changes apply live and
  are saved in `settings.json` (schema v7).
- **Equalizer settings**: drag the handles on the curve (frequency + gain), use the mouse wheel for Q
  and double-click a handle to turn the band on or off. Every EQ setting has zero latency.

The main graph (every node, value and position) is saved to `graph.json` and the channels and
app assignments to `channels.json`, next to `settings.json` (at most
once a second while you edit, and on exit). Every JSON file carries a `schemaVersion`, and
files from older versions are migrated on load (a one-time `.v<N>.bak` copy is kept).

## Roadmap

| Phase | Content |
|---|---|
| 1 (done, `v0.0.1-alpha.1`) | Repo, CI, release pipeline, device layer, Tier A passthrough, meters, latency readout, `--selftest` |
| 2 (done, `v0.1.0-alpha.1`) | Graph core: `IAudioNode`, `NodeGraph`, compiled plan, registry, JSON, branching test |
| 3 (done) | Parametric EQ UI (curve + bands), graph values persisted |
| 4 (done) | Pitch Shift (Signalsmith Stretch) with latency/quality modes |
| Stage 3 (`v0.3.0`) | Delay plays once, voice isolation (RNNoise), 15 new effects, triggers and actions (keyword, sound match, pitch, clap, ...), subgraphs, graph editor search / marquee / copy-paste / minimap / knob undo, anti-alias, pitch-synchronous granular, pad-editor hotkeys, "use a larger buffer" offer |
| `v0.5.0` | Standalone autosaved graphs, apps as input channels with sends (Sonar-style), virtual-mic name and routing, system tray, Subtract node, Graph menu, OFF state for nodes, keyword diagnostics |
| `v0.6.0` | Studio theme, apps on channels, take-over of all app audio, soundboard favorites and icons, Voice view removed |
| `v0.7.0` | One main graph (channels left, outputs right, nestable subgraphs), Mixer with Sources / Outputs and Heard-on buttons, every app in Master from the first start, app channels |
| `v0.7.1` | App sound actually reaches VoiceChanger (apps turned down, not muted), Send-to checkboxes, the programs' own names ("Helium", not "chrome"), sound lights on apps |
| `v0.8.0` | One VoiceChanger on/off switch instead of Send-to buttons, the Soundboard as a main-graph input, control wires, HRTF 3D panner, direction detector / enhancer, stereo tools, looper, freeze, multiband and 25 more nodes |
| Stage 2 (done, `v0.2.0`) | Effects (`v0.2.0-alpha.1`), devices (`alpha.2`), design system (`alpha.3`), pitch worst case (`alpha.4`), soundboard + My Library + catalogue (`alpha.5`), monitor output (`alpha.6`), graph engine + editor (`alpha.7`), global hotkeys (`alpha.8`), audit + Noise Reduction + graph editor polish (`v0.2.0`). Next ideas in [docs/TODO.md](docs/TODO.md) |

Ideas for later, such as per-channel faders and a signed virtual audio driver, are in
[docs/TODO.md](docs/TODO.md).
