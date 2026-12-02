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
| D1.1 | Mixer view at the default window size | Three rows (Microphone, Soundboard, Output) fill the height; status bar text is never cut mid-word (the left part may end in "...") | Screenshot |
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

## v0.2.0-alpha.5: soundboard, My Library, catalogue, shortcuts

| Step | Do | Expected | Report if different |
|---|---|---|---|
| E1.1 | Soundboard view: **Add sounds**, pick an MP3, a WAV and a FLAC (any rate, e.g. 44.1 kHz) | One pad per file with a waveform; "Converting to the device rate..." may flash briefly | Files that fail + the message |
| E1.2 | Click a pad; press keys **1**, **2**, **3** | The sound plays at normal pitch and speed (not too fast/slow, no crackles) and mixes with your voice in Discord/OBS | Pitch/speed wrong, crackles, file type + sample rate |
| E1.3 | Talk while sounds play | Your voice latency doesn't change (status bar latency stays the same) | Latency before / during |
| E1.4 | Pad menu > **Edit**: drag the trim handles, add a fade out, set "Pressing again" to Adds a copy, turn Loop on, **Save** | Plays only the trimmed part with the fade; pressing again layers; loop repeats until Stop / **Esc** | |
| E1.5 | Drag audio files from Explorer onto the soundboard | Pads are added | |
| E1.6 | Rename/move a used file in Explorer, restart | The pad shows "File not found"; pad menu > **Relink file...** fixes it | |
| E1.7 | Change the sample rate in Settings > Audio while sounds are on the board | Sounds still play at the right pitch after the change | |
| E1.8 | Voice view: **My Library** > Deep Voice, Chipmunk, Subtle Shift, Off-pitch | The chain changes; each sounds like its name (the values are untuned estimates) | Which ones sound bad and how |
| E1.9 | Change a knob on a starter voice | "Modified" appears; **Save as new** asks for a name; the new voice appears under "My voices" and survives a restart | |
| E1.10 | **Add effect**: type "rev", use the category chips | The list filters; Enter adds the highlighted effect | |
| E1.11 | Press **F1**; try Ctrl+1..4, Ctrl+B, Ctrl+M, Esc | The shortcut list opens; each shortcut works | Shortcuts that don't |

## v0.2.0-alpha.6: monitor (hear yourself)

| Step | Do | Expected | Report if different |
|---|---|---|---|
| E2.1 | Main output = VB-Cable. Settings > **Monitor**: choose your headphones, **Monitor on** | You hear your voice (with effects) and soundboard sounds in the headphones; Discord/OBS still get the voice as before | No sound; the status line text |
| E2.2 | Read the status line and the line under it | About N ms mic-to-ears; orange above 30 ms. Clock difference usually within ±100 ppm | The ms value, ppm, whether it *feels* like that delay |
| E2.3 | Talk for 5 minutes | No clicks; "Monitor dropouts" stays at 0 (or 1–2 right after starting) | Dropout count, clicks |
| E2.4 | Unplug the headphones (USB) while talking, plug them back in | The voice in Discord never stops; the monitor says "isn't connected", then comes back within ~10 s | Whether the main voice glitched |
| E2.5 | Choose the same device as the main output | It refuses with "already the main output" | |
| E2.6 | Change the main sample rate or buffer in Settings > Audio | The monitor restarts by itself | |
| E2.7 | Ctrl+H, or the **Monitor** toolbar button | Toggles monitoring; the button is orange when there's a problem or >30 ms | |
| E2.8 | Set the monitor level to the far left | "Silent" | |

## v0.2.0-alpha.7: graph engine and editor

| Step | Do | Expected | Report if different |
|---|---|---|---|
| E3.1 | **Graph** workspace (Ctrl+4): **Templates** > Harmony | Your voice plus a copy a fifth higher, in time with each other (no echo or flam). The wire from Microphone to Blend shows "+20 ms aligned" | Echo between the two voices |
| E3.2 | Select Pitch Shift, change Mode to Balanced while talking | The badge follows the new latency; no click, no echo | Clicks, flam |
| E3.3 | Right-click empty canvas > **Space** > **Reverb**. Drag from Pitch Shift's right dot to the Reverb's left dot, then from the Reverb's right dot to Blend's **B** input (this replaces the Pitch Shift wire) | Heard immediately; at most a very short dip (~6 ms) | A longer gap or a click |
| E3.4 | Select the **Output** node, press Delete | Red "Not applied" message; your voice keeps playing unchanged. **Ctrl+Z** brings it back | Voice stopped or changed |
| E3.5 | Undo / Redo several edits (Ctrl+Z / Ctrl+Y), move nodes, **Arrange**, **Fit** | Each step undoes cleanly; moving nodes never changes the sound | |
| E3.6 | **Save voice** and name it; pick another voice in the Voice view, then yours again | The graph comes back exactly; My Library shows "graph, N nodes" | |
| E3.7 | Restart the app | The custom graph is still running (not turned into a chain) | |
| E3.8 | **Export**, then **Templates** > Simple chain, then **Import** the file | The exported graph is back | Error text |
| E3.9 | Voice view while a custom graph runs | "Custom graph" lists the adjustable nodes in signal order; **Edit in Graph** opens the editor | |
| E3.10 | Press **Bypass** with a graph voice | Your plain voice, zero app latency | |
| E3.11 | Quit, put `{` into `graph.json` (next to `settings.json`), start | Red banner "Your saved voice couldn't be loaded..."; you are **not** heard (soundboard still works); choosing a voice fixes it | Your voice is heard |

## v0.2.0-alpha.8: global hotkeys

| Step | Do | Expected | Report if different |
|---|---|---|---|
| E4.1 | Settings > **Hotkeys** > **Add suggested keys**. Switch to another app (browser, game), press **Ctrl+Shift+F9** | Mute toggles (the Mute button in VoiceChanger follows); Ctrl+Shift+F10 toggles Bypass, F11 stops sounds, F8 loads the next voice | A key that does nothing; the row's status text |
| E4.2 | Add **Push to talk**, click the keys field, press **Mouse 4** (side button) | The field shows "Mouse 4"; status green. Your voice in Discord is silent until you hold Mouse 4; soundboard sounds still play | Voice heard without holding; word starts / ends cut |
| E4.3 | Push to talk on a key your game also uses for voice (e.g. V), with "Games still see the key" on | Both the game and VoiceChanger react to V | The game stops seeing V |
| E4.4 | Turn "Games still see the key" off for a combination another app already uses (e.g. one from Discord or Steam overlay) | Red "already used by another app or by Windows" | It reports active but doesn't work |
| E4.5 | Set a plain letter (e.g. M) with "Games still see the key" off | Refused: "would stop that key from typing" | |
| E4.6 | Change the current voice (move a knob), then press Next voice | Next voice loads; toast says your changes were kept; My Library has "<name> (unsaved)" | Changes lost |
| E4.7 | Start a game with anti-cheat (e.g. Valorant, CS2, Fortnite) with hotkeys on | No anti-cheat warning; hotkeys work in the game | Any warning; which game |
| E4.8 | Restart the app | Hotkeys still set and active | |
| E4.9 | While the keys field says "Press the keys...", press an existing hotkey | It is recorded as the new keys, not triggered; with push-to-talk configured your voice stays silent meanwhile | It triggered |

## v0.2.0: audit, Noise Reduction, graph editor polish

| Step | Do | Expected | Report if different |
|---|---|---|---|
| E5.1 | Hover the **Monitor** chip and the status bar at the bottom | Each tooltip shows its whole text, wrapped, nothing cut off | Cut-off text (which control) |
| E5.2 | **Graph** > **New** > **Clear** | Microphone → Output only; your plain voice, "0 ms" in the badge (top left). **Ctrl+Z** brings the previous graph back | |
| E5.3 | Right-click empty canvas | A menu with icons and categories; the node appears where you clicked. **Add node** (toolbar) does the same in the middle of the view | |
| E5.4 | Connect a second wire into an input that already has one | The old wire is replaced (one Ctrl+Z restores it) | Both wires stay |
| E5.5 | Look at the node outlines in Dark, Light and High contrast | Each category has its own colour, readable in every theme; a selected node has an extra ring | Hard-to-see colour (which theme) |
| E5.6 | Add **Noise Reduction** (Cleanup) with a fan or hiss in the room; stay quiet for a second, then talk | After about a second the noise is much quieter, your voice clear; the badge shows ~11 ms | Voice sounds watery / underwater, noise not reduced |
| E5.7 | Noise Reduction: turn on **Voice band only** near a rumble (desk knock, traffic) | Low rumble and high hiss quieter; voice unchanged | |
| E5.8 | **Delay** node: drag Time to the right end | Up to 10 s; echoes keep their timing, no glitch while dragging | |
| E5.9 | **Gain**: drag to +36 dB / −60 dB; double-click resets to 0 dB | Range reached; 0 dB is in the middle of the knob | |
| E5.10 | **Noise Gate**: threshold just at your speaking level, talk softly | No rapid fluttering on/off while you hold a soft vowel | Fluttering |
| E5.11 | **Chorus / Flanger** while talking: switch Chorus ↔ Flanger; **Robot**: move Pitch quickly | Smooth sweep, no click | Click |
| E5.12 | Windows Narrator (Ctrl+Win+Enter) on Settings and the Pitch Shift settings | Narrator reads the Mode choice and its value; Up / Down changes it | Silent or wrong |


## v0.3.0: delay fix, voice isolation, triggers, subgraphs, Stage 3

| Step | Do | Expected | Report if different |
|---|---|---|---|
| E6.1 | Voice with a **Delay**, Time 5 s; say one word | You hear it once, 5 s later, then nothing. A Delay saved by v0.2.0 also plays once now | It repeats |
| E6.2 | Delay: turn **Repeats** up to 40 % | Several echoes, each quieter | |
| E6.3 | Add **Voice Isolation** (Cleanup); type, click the mouse, play music in the room while talking | Keyboard, clicks and music mostly gone after a second or two, voice clear; the badge shows +20 ms | Voice cut out mid-word, robotic, or noise not reduced |
| E6.4 | **Noise Reduction** > Method **Neural** and **Both** | Neural behaves like E6.3; Both removes a steady fan too; the badge shows ~20 / ~31 ms | |
| E6.5 | **Templates** > "Clap to play a sound"; in **Play Sound** pick a pad; clap | The pad plays within a moment; "Triggered N times" counts up. Talking doesn't set it off | Missed claps; false triggers when talking |
| E6.6 | Templates > "Say a word to play a sound"; say "banana", then other sentences | The inspector says "Listening for "banana""; the sound plays about half a second after the word, not on other words. Try Sensitivity if it misses | Never fires; fires on other words (which) |
| E6.7 | Add a **Sound Match** trigger, **Record reference** (2 s: a whistle or a short word), connect to Play Sound; repeat it, then say other things | Fires on the reference only | |
| E6.8 | Add a **Pitch Trigger** ("Above 300 Hz") → **App Action** (Mute) | Squeaking above the pitch mutes the mic (status bar) | |
| E6.9 | Select three nodes (Shift+drag on empty canvas), **Ctrl+G** | They become one Subgraph node with the same sound; double-click opens it, the path at the top goes back; Ctrl+Shift+G expands it again | Sound changes; wires lost |
| E6.10 | Make a second instance of the subgraph (Add node > Subgraphs), change a knob inside | Both instances change | |
| E6.11 | Copy nodes (Ctrl+C), load another template or **New**, paste (Ctrl+V) | The nodes and the wires between them arrive with their settings | |
| E6.12 | Drag a knob, then **Ctrl+Z** | One undo step restores the old value (the Undo tooltip names it) | Several steps; nothing undone |
| E6.13 | Right-click the canvas | No "recent" nodes at the top; Search... is first. **Ctrl+F** opens search too; typing filters | |
| E6.14 | Zoom in until nodes are off-screen | A minimap appears top-right; click or drag in it to move the view | |
| E6.15 | **Distortion**: turn on **Anti-alias**, high Drive, sing a high note | Less harsh "fizz"; the badge shows +0.7 ms | |
| E6.16 | **Pitch Shift** > Fast (granular) at -5 / +5 st on a held vowel | Steadier than v0.2.0 (less fast warble) | Warble, clicks |
| E6.17 | Soundboard: edit a pad > **Hotkey** field, press a key | The key plays that pad (also in Settings > Hotkeys) | |
| E6.18 | Small buffer (32) with heavy effects until the status bar says Overloaded | "use a larger buffer..." appears; clicking asks, then the buffer doubles and dropouts stop | |
| E6.19 | Change the output device, then **Settings > Audio > Copy diagnostics** | "Recent device opens" shows close / driver open / check times; "UI thread" shows the slowest engine tick and its phase. Please send it | |

## v0.4.0: channels, Play Sound output, keyword check, text fields

| # | Steps | Expected | Fail if |
|---|---|---|---|
| E7.1 | Graph > **New** > Clear (no Soundboard node). Add Button -> **Play Sound** (pick a pad), press **Fire** | The pad is heard on the main output | Silence |
| E7.2 | Soundboard: open a pad's editor with no Soundboard node in the graph, press preview | Heard | Silence |
| E7.3 | Wire Play Sound's **Sound** output into an Add node in front of the Output, Fire | Heard once (only through that wire) | Heard twice / not at all |
| E7.4 | Keyword trigger "hello": breathe, tap the desk, hum, type; then say "hello" | Only the word fires; the readout counts "ignored ... noise" | Fires on noise |
| E7.5 | Type a keyword, then click empty canvas (no Enter) | The keyword is kept (select the node again) | Text lost |
| E7.6 | Add a **Delay** | No ping-pong option; "Time offset" is gone from the add menu; old graphs with Time offset load as a Delay | |
| E7.7 | **Subgraph > New empty subgraph** | Asks for a name and opens an empty subgraph with In / Out | |
| E7.8 | **Add channel > Output channel**, name it, **Channel > Device** = your headphones; give it a Reverb | Your voice with reverb in the headphones (a few ms later); the main output unchanged | Main output changes; crackles |
| E7.9 | **Add channel > Input channel** on a second mic; in an output graph set the Microphone node's **Input channel** to it | That output hears the second mic | |
| E7.10 | Restart the app | Channels, their devices and graphs come back | |

---

**Still unverified until you run it:** real device latency on your hardware, how each effect
sounds, and how the UI looks on your monitor. All of these are checked only by the steps above.

## v0.5.0: standalone graphs, apps as inputs, virtual-mic name, tray

| # | Do | Expect | Bad |
|---|---|---|---|
| E8.1 | Graph view: pick the starter **Deep Voice** in the Graph row, move a knob | Within a second the row says **Saved**, a toast says it was saved as "My Deep Voice", the row now shows "My Deep Voice" | Change lost after a restart |
| E8.2 | **Graph** menu > **New graph** > Empty, name it | Row says "Not running on any channel"; **Use on...** > Output: Main output makes it heard | Heard before Use on |
| E8.3 | Mixer: set Headphones' graph to the same graph as Main output; edit it in the Graph view | Both outputs change within a second | Only one changes |
| E8.4 | Add a **Subtract** node: A = Pitch Shift output, B = the Microphone | Only what the pitch shift changed is heard (B gain 100 %) | |
| E8.5 | Select a node, **Switch off** | Grey dashed box with an **OFF** badge; the sound passes through unchanged; the node menu has no Delete button (right-click > Delete still works) | Only a blue outline |
| E8.6 | Keyword "hello": say it five times, also cough and say "yellow" | Each try appears under **Heard recently** with Fired / Not sure enough / Too short / Not voice-like / Cooldown | Nothing listed |
| E8.7 | (Replaced in v0.6 by E9.2) | | |
| E8.8 | (Replaced in v0.6 by E9.4) | | |
| E8.9 | Main output = CABLE Input: Mixer > Main output > **Name the mic...** "VoiceChanger Mic", accept the UAC prompt | Discord's input list shows "VoiceChanger Mic (VB-Audio Virtual Cable)"; the Mixer row says so | |
| E8.10 | Close the window | The app stays in the tray (notice the first time), the voice keeps working; tray > Quit exits; Settings > General can turn it off | App quits |

## v0.6.0: Mixer rows, apps on channels, take over, studio look, soundboard favorites (channels and take over replaced in v0.7.0, see E10)

| # | Do | Expect | Bad |
|---|---|---|---|
| E9.1 | Open the app (existing settings) | Studio look: charcoal, LED meters, red accent; Mixer rows Master / IN 01 Microphone / OUT 01 Main output; no Voice tab; Ctrl+1..3 switch views | Old blue look; Voice tab |
| E9.2 | Play music in Spotify: it appears in **Master**. Drag it onto *Main output* | Spotify is muted in the Windows volume mixer and heard in the virtual mic once, through Main output's graph (a Reverb there is heard on it) | Heard twice; silence; no reverb |
| E9.3 | Drag Spotify onto a *Headphones* output channel, then back to Master | Heard only on the headphones, then normally through Windows again | Stays muted |
| E9.4 | Master row: **Take over all audio**, play YouTube in a browser | The browser appears in Master with a green LED, is muted in Windows and plays on Master's device; Master's fader changes its volume. Turn it off: plays normally | Silence; stays muted |
| E9.5 | With take over on, kill VoiceChanger in Task Manager, start it again | The apps it muted play normally again | Stay muted |
| E9.6 | Move the Microphone row's fader and **M** | Volume after the graph changes; M mutes the mic (also the top-bar Mute) | |
| E9.7 | Click a row, then the Graph tab | The Graph view edits that row's graph (row outlined in red) | Other channel |
| E9.8 | Restart | Apps stay on their channels, take over and volumes come back | |
| E9.9 | Soundboard: star two pads; edit one: pick an icon and a studio colour | The pads appear in **Favorites** at the top; the icon and colour show on the pad and survive a restart; new pads get an icon from their name ("Air horn" = megaphone) | |
| E9.10 | Graph view | One bar: Graph menu, graph picker, Undo, Redo, Use on, Save as, status | Two bars |

Automated: engine self-test **8e** (`--engine-selftest`) runs the app routing with the built-in
test app `vc-test-tone.exe` (signal through a channel's graph, moving it, take over, relaunch, the
muted list cleared on quit); vc_tests cover the studio palette, the accent migration, pad
favorites / icons persistence and the automatic icon choice.

## v0.7.0: one main graph, Sources and Outputs (D38)

| # | Do | Expect | Bad |
|---|---|---|---|
| E10.1 | Fresh install (no settings folder), VB-Cable present | Mixer: Sources *Microphone* and *Master*; Outputs *Virtual mic* (CABLE Input) and *Headphones* (your default speakers); every app that plays sound shows in Master and is still heard normally (through VoiceChanger, on Headphones) | Apps silent; apps in the virtual mic |
| E10.2 | Update from v0.6 with channels and an output graph | Your voice still sounds the same; the old output graph is a subgraph before that output in the Graph view; `graph.v0.6.json` exists next to `graph.json` | Voice lost; error banner |
| E10.3 | **Add channel > App channel**, name it Media, drag Chrome onto it, play YouTube | Chrome's level moves on Media's meter; Media's fader changes its volume; Master no longer lists it | Heard twice; silence |
| E10.4 | On Media, click **Headphones** off | Chrome plays normally through Windows (not captured) | Stays muted; silence |
| E10.5 | Graph view: wire *Media -> Reverb -> Headphones* | Reverb only on Chrome; Media's *Headphones* checkbox says *(via effects)* and opens the Graph view | Reverb on the voice |
| E10.6 | Pick *Deep Voice* in the voice picker, then use a next-voice hotkey | The Voice subgraph's contents change; the rest of the graph stays | Channels wiring lost |
| E10.7 | Graph > Clear, then Graph > Templates > Harmony | The mic goes Microphone -> Harmony (Voice) -> Virtual mic again | Template floating unwired |
| E10.8 | Remove the Media channel | Chrome goes back to Master | Chrome stays muted |
| E10.9 | **Add channel > More inputs**, pick a second mic, click *Headphones* on it | You hear the second mic on the headphones | |
| E10.10 | Kill VoiceChanger in Task Manager while apps play, start it again | The apps it muted play normally until it takes them again | Stay muted |

Automated: vc_tests `main_graph_*`; engine self-test 8c / 8d / 8e (`--engine-selftest`); the
screenshots `dark_mixer`, `dark_mixer_channels`, `dark_mixer_effects_route`, `dark_graph_channels`.

## v0.7.1: app sound through VoiceChanger, Send-to checkboxes (D39)

| # | Do | Expect | Bad |
|---|---|---|---|
| E11.1 | Play a YouTube video in your browser, Master ticked to *Headphones* | You hear it on the headphones; Master's meter moves; the browser's light in Master is green; in the Windows volume mixer the browser shows 0 | Silence; flat meter; heard twice |
| E11.2 | Untick *Headphones* on Master | The line says VoiceChanger leaves its apps alone; the browser plays normally through Windows at its old volume | Stays at 0 |
| E11.3 | Open a new tab with sound while captured | At most a short normal-level blip, never a loud burst | A loud burst |
| E11.4 | Quit VoiceChanger | Every app's Windows volume is back to what it was | Stays at 0 |
| E11.5 | Look at the app names | The program's own names (e.g. *Helium* for the Helium browser) | "chrome" |


## v0.8.0: the VoiceChanger switch, the Soundboard input, 3D and new nodes (D40, D41)

| # | Do | Expect | Bad |
|---|---|---|---|
| E12.1 | Play YouTube; the top bar chip says *VoiceChanger ON* | You hear it on the headphones through VoiceChanger (Master's meter moves, the browser shows 0 in the Windows volume mixer) | Silence; heard twice |
| E12.2 | Click the chip (or the Mixer's power button, or the tray item) to turn it **off** | The browser plays normally through Windows at its old volume; VoiceChanger adds nothing to the headphones; your voice still reaches Discord (virtual mic) | Browser stays at 0; voice gone |
| E12.3 | On again; in the Graph view delete the *Master -> Headphones* wire | Every app goes silent (nothing is wired), the Master row's *Heard on* says nowhere | Apps play through Windows |
| E12.4 | The Mixer has no Send-to buttons; click a row's *Heard on* line | The Graph view opens | |
| E12.5 | Graph view: the **Soundboard** input is on the left, wired to the virtual mic. Play a pad | Discord hears it; select the Soundboard input and press Delete: it stays | Pad silent; input deleted |
| E12.6 | Wire *Soundboard -> Reverb -> Headphones* as well | The pad has reverb on the headphones only | |
| E12.7 | Update from v0.7.1 with a voice that had a Soundboard node | The soundboard still plays on the virtual mic; no Soundboard node is left inside the Voice subgraph | Silence; plays twice |
| E12.8 | Templates > *Circling around your head*, headphones on | Your voice moves around your head every 5 s, also behind you, without clicks | Clicks; only left / right |
| E12.9 | Templates > *Pitch picks the direction*; hum low, then high | Low notes on the left, high notes on the right | |
| E12.10 | Add node > Subgraphs > *Where is it?* between Master and Headphones; play a binaural "virtual barber shop" video | The Direction Detector readout follows the sound (left / right) | Stuck at 0 |
| E12.11 | *Game footsteps enhancer* on a game's channel | Steps easier to place left / right, nothing louder than before overall | Pumping; distorted |
| E12.12 | Templates > *Loop yourself*: select *Button: Record*, press Fire, speak, press Fire again | The phrase repeats under your voice until you press Stop | |

Automated: vc_tests in `test_spatial.cpp` (Map Range / Math / Pan law, left-ear-only, HRTF symmetry,
3D panner left / right energy, detecting a direction panned with the HRTF (within 15 degrees),
Direction Enhancer at 100 % = input, crossover bands add up to the input, looper, reverse, 35 new
nodes fuzzed with NaN / inf / random parameters at 44.1 and 96 kHz, the Soundboard input's
migration and its once-per-block mix); engine self-test 8d / 8e (no Soundboard node in the flat
graph, the Soundboard input reaches an output, VoiceChanger off = apps not touched).
