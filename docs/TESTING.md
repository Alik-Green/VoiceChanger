# Hardware testing checklist

CI cannot hear audio, see your monitor or open your devices. This checklist covers what only a
real Windows PC can check.

**Run everything on the latest pre-release.** The sections are cumulative and in release order, so
one pass through the latest build checks every release since v0.1.0. Skip any step you can't do,
and say so.

**How to report:**

1. Note each step that **differs** from "Expected". Use the step number (e.g. `A3.2`) and say what
   you saw.
2. Then open Settings > General > **Copy feedback report** and paste the whole block. It contains
   the version, Windows version, diagnostics, a settings summary and recent warnings. Personal
   paths and names are removed.
3. If the problem is about latency or devices, also run `VoiceChanger.exe --diagnostics` in a
   terminal and paste its output.

**Setup assumed:** a headset or USB mic, headphones, and optionally VB-Cable for the
Discord/OBS steps. Wear **headphones**: with speakers, your voice comes back into the mic.

Labels used below:

- **(driver)**: a number reported by the Windows driver, may be inexact.
- **(measured in CI)**: measured on CI runners, not on your PC.
- **(estimate)**: an estimate.

---

## A0. Every release: start-up

| Step | Do | Expected | Report if different |
|---|---|---|---|
| A0.1 | Download the exe from the release page, check its SHA-256 against `SHA256SUMS.txt` (`certutil -hashfile VoiceChanger.exe SHA256`) | Hashes match | Both hashes |
| A0.2 | Run it | Window opens within ~2 s, no console window, dark title bar in dark mode | Screenshot, and whether SmartScreen blocked it |
| A0.3 | Look at the status bar (bottom) | Green dot, mode, mic, rate, buffer on the left; "Latency X ms" in the middle; a tier pill; "Dropouts: 0" | Screenshot |

## v0.1.0: zero-latency passthrough and graph (alpha.1)

| Step | Do | Expected | Report if different |
|---|---|---|---|
| B1.1 | With no effects (Voice > remove all), speak | You hear yourself in the headphones with no audible delay | Whether you hear anything, and whether it sounds delayed or echoey |
| B1.2 | Click **Mute mic** in the top bar | Silence; chip turns red. Click again: voice returns | |
| B1.3 | Status bar tier pill | "Zero app latency" when no effect has latency | The text shown |

## v0.1.0-alpha.2 to alpha.5: UI, mic picker, device handling

| Step | Do | Expected | Report if different |
|---|---|---|---|
| B2.1 | Mixer > Microphone row > Input device: pick your headset mic | "Receiving signal (1 channel)" (or 2) in green within ~1 s; the meters move when you speak | The exact message |
| B2.2 | Pick a non-microphone input (e.g. Stereo Mix) if listed, then pick the mic again | The first choice is labelled "not a microphone"; switching back works without restarting | Whether the mic stays silent afterwards (this was the alpha.3/alpha.4 bug) |
| B2.3 | Settings > Audio: change Output to your headphones, then back | Device reopens in ≤ 1 s each time; the UI doesn't freeze for long | Freeze length (estimate) |
| B2.4 | Unplug the headset while running, plug it back in | A clear message appears (no crash); after re-plugging, choosing the mic again works | Message text |
| B2.5 | Settings > General: switch Dark / Light / High contrast | Whole window restyles instantly, including the title bar | Any part that keeps the old colours |

## v0.2.0-alpha.1: effects and pitch shift

| Step | Do | Expected | Report if different |
|---|---|---|---|
| C1.1 | Voice > Add effect: add each effect once (Gain, Gate, Compressor, Delay, Reverb, Chorus, Distortion, Bitcrusher, Robot, Pitch Shift, Equalizer) | Each one is audible and its knobs change the sound smoothly, without clicks | Effect name + what's wrong (silent, clicks, distortion when it shouldn't) |
| C1.2 | Pitch Shift: +5 semitones, try each mode | All four modes shift the pitch. Latency shown: Lowest 20 ms, Balanced 50 ms, Best 120 ms, Fast (granular) 12 ms (measured in CI) | Mode that crackles or drops out, plus your buffer size from the status bar |
| C1.3 | Switch an effect off and on with its power button | ~20 ms fade, no click; Delay/Reverb tails ring out | |
| C1.4 | Top bar **Bypass** | Clean voice, zero app latency; effects keep their own on/off state when un-bypassed | |

## v0.2.0-alpha.2: Auto rate, probe, fallback, diagnostics

| Step | Do | Expected | Report if different |
|---|---|---|---|
| C2.1 | Run `VoiceChanger.exe --diagnostics` in a terminal (app closed) | Text sections (PREFERENCE ... NOTES) then a JSON block. Nothing is changed or saved | Paste the whole output |
| C2.2 | Settings > Audio > **Why this latency?** | Shows preference vs. actual mode, rate and buffer, and why. If it fell back, the reason plus a Windows fix | Paste it (also in the feedback report) |
| C2.3 | Windows Sound settings: set mic and headphones to the **same** rate (e.g. both 48 kHz), click **Retry preferred** | Device mode "Windows Audio (Low Latency Mode)"; buffer ≤ 10 ms (driver) | Status bar text |
| C2.4 | Set them to **different** rates (e.g. mic 48, Sonar 96), click Retry | Falls back to shared mode at the output's rate; status bar shows "FALLBACK"; the tooltip names the odd device and the fix | Status bar text + tooltip |
| C2.5 | Restart the app after C2.4, set the rates equal again | Low Latency Mode comes back by itself: the fallback was not saved as your choice | Mode shown after restart |

## v0.2.0-alpha.3: design system, UI size, feedback report

| Step | Do | Expected | Report if different |
|---|---|---|---|
| D1.1 | Mixer view at the default window size | Three rows (Microphone, Soundboard, Output) fill the height; the soundboard says "Phase 2"; status bar text is never cut mid-word (the left part may end in "...") | Screenshot |
| D1.2 | Hover over the status bar | Tooltip shows the full device line, the latency breakdown, preferred vs. actual and any fallback reason | |
| D1.3 | Settings > General > UI size: 90 / 125 / 150 % | The whole window rescales; text stays sharp; nothing overlaps at 150 % | Screenshot at the size that looks wrong + your Windows display scale |
| D1.4 | Restart | UI size, theme and accent are remembered | |
| D1.5 | Settings > General > **Copy feedback report**, paste into Notepad | One block: app version, Windows version, settings summary, recent warnings and errors, diagnostics. Your Windows user name, your full name, your PC name and `C:\Users\<you>` do **not** appear (they show as `<user>`, `<name>`, `<computer>`, `%USERPROFILE%`) | Any personal detail you can still see (don't paste it; describe where it appears) |
| D1.6 | Keyboard: press Tab repeatedly in the main window and in Settings | A visible focus ring moves through every control | Controls that are skipped or have no ring |
| D1.7 | Your monitor | Colours, contrast and spacing look right | Screenshot + what looks off |

## v0.2.0-alpha.4: pitch worst case, minimum buffer

| Step | Do | Expected | Report if different |
|---|---|---|---|
| D2.1 | Voice > Pitch Shift, wait ~2 s | Under the latency line: "Minimum buffer at 48 kHz, measured on this PC ...", with a size for each of the four modes, plus "Your buffer: N" | Paste the line |
| D2.2 | Settings > Audio: turn off Auto buffer and set the buffer **below** the active mode's minimum (if your device allows it) | The line turns orange and says dropouts are likely | Whether you actually hear crackles at that size |
| D2.3 | Set the buffer to the minimum or above, try every mode with +5 semitones for ~1 minute each | No crackles; "Dropouts" in the status bar stays at 0 (or the same) | Mode, buffer, sample rate and dropout count |
| D2.4 | Compare the sound of each mode with alpha.3 if you remember it | Same latency (20 / 50 / 120 / 12 ms); Lowest/Balanced/Best may sound very slightly different (shorter analysis blocks) | Any mode that sounds clearly worse |

---

**Still unverified until you run it:** real device latency on your hardware, how each effect
sounds, and how the UI looks on your monitor. All of these are checked only by the steps above.
