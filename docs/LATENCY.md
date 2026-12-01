# Latency report (v0.3.0)

Latency comes first in this project. This page lists where the delay from your microphone to the
listener comes from, what the app adds, and how CI checks each number. Read it with the
"Latency" section of the [README](../README.md).

## The path

```
mic ─▶ input buffer ─▶ [ graph: effects, mixer, limiter ] ─▶ output buffer ─▶ virtual cable ─▶ Discord / OBS
 (driver)                (app: the critical path)            (driver)          (not visible to the app)
                                    └─▶ monitor drift buffer ─▶ headphones (optional, Settings > Monitor)
```

| Part | Size | Where the number comes from |
|---|---|---|
| Input | the device buffer plus the driver's own stream latency | **reported by the driver** (may be inexact) |
| App | 0 in Tier A (Bypass, EQ only, or no latency-adding effect). Otherwise the longest path through the graph | the nodes' `getLatencySamples()`, **measured equal in CI** |
| Output | the device buffer plus the stream latency | **reported by the driver** |
| Monitor (optional) | main input + app + drift buffer (about 7 ms) + the monitor device's output latency | **estimate**, shown in Settings > Monitor, warning above 30 ms |
| Not visible | virtual cable buffering, the receiving app, network jitter buffers, drift correction between two different devices | — |

The bottom bar shows `in + app + out` in ms and samples; the tier chip says **"Zero app latency"**
or **"+X ms from effect"**.

## What each effect adds

Generated with `vc_bench --latency` (a debug or release build of the tests; the numbers don't
depend on the machine). "Creative" delay is part of the sound (echo time, chorus centre) and is
never counted as latency or compensated.

| Effect | 44.1 kHz | 48 kHz | 88.2 kHz | 96 kHz | 192 kHz |
|---|---:|---:|---:|---:|---:|
| Auto-wah | 0 | 0 | 0 | 0 | 0 |
| Bitcrusher | 0 | 0 | 0 | 0 | 0 |
| Chorus / Flanger | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) |
| Compressor | 0 | 0 | 0 | 0 | 0 |
| De-esser | 0 | 0 | 0 | 0 | 0 |
| Delay | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) |
| Distortion | 0 | 0 | 0 | 0 | 0 |
| Equalizer | 0 | 0 | 0 | 0 | 0 |
| Filter | 0 | 0 | 0 | 0 | 0 |
| Frequency Shifter | 0 | 0 | 0 | 0 | 0 |
| Gain | 0 | 0 | 0 | 0 | 0 |
| Noise Gate | 0 | 0 | 0 | 0 | 0 |
| Hum Remover | 0 | 0 | 0 | 0 | 0 |
| Noise Reduction | 11.6 ms (511) | 10.6 ms (511) | 11.6 ms (1023) | 10.7 ms (1023) | 10.7 ms (2047) |
| Phaser | 0 | 0 | 0 | 0 | 0 |
| Pitch Shift: Lowest latency | 20.0 ms (881) | 20.0 ms (960) | 20.0 ms (1763) | 20.0 ms (1920) | 20.0 ms (3840) |
| Pitch Shift: Balanced | 50.0 ms (2205) | 50.0 ms (2400) | 50.0 ms (4410) | 50.0 ms (4800) | 50.0 ms (9600) |
| Pitch Shift: Best quality | 120.0 ms (5291) | 120.0 ms (5760) | 120.0 ms (10583) | 120.0 ms (11520) | 120.0 ms (23040) |
| Pitch Shift: Fast (granular) | 12.0 ms (529) | 12.0 ms (576) | 12.0 ms (1058) | 12.0 ms (1152) | 12.0 ms (2304) |
| Radio / Telephone | 0 | 0 | 0 | 0 | 0 |
| Reverb | 0 | 0 | 0 | 0 | 0 |
| Ring Modulator | 0 | 0 | 0 | 0 | 0 |
| Robot | 0 | 0 | 0 | 0 | 0 |
| Stereo Width | 0 | 0 | 0 | 0 | 0 |
| Stutter | 0 | 0 | 0 | 0 | 0 |
| Tremolo / Auto-pan | 0 | 0 | 0 | 0 | 0 |
| Vibrato | 0 (creative 0.6 ms) | 0 (creative 0.6 ms) | 0 (creative 0.6 ms) | 0 (creative 0.6 ms) | 0 (creative 0.6 ms) |
| Vocoder | 0 | 0 | 0 | 0 | 0 |
| Voice Isolation | 21.5 ms (950) | 20.0 ms (959) | 21.2 ms (1874) | 21.2 ms (2038) | 21.1 ms (4052) |
| Whisper | 0 | 0 | 0 | 0 | 0 |

Options that add latency (not in the table, which shows defaults):

- **Distortion / Bitcrusher "Anti-alias"**: +32 samples at every rate (0.73 ms at 44.1 kHz,
  0.67 ms at 48 kHz, 0.17 ms at 192 kHz): 4x oversampling filters ([D27](DECISIONS.md)).
- **Noise Reduction "Method"**: Spectral = the row above; Neural = the Voice Isolation row;
  Both = the two added (31 ms at 48 kHz).
- Trigger and action nodes add nothing to the audio (detectors pass audio through in place).
  Their *reaction time* is separate: Keyword fires ~0.2–0.5 s after the word, App actions run
  up to ~35 ms after the trigger. Subgraphs are flattened and cost only what is inside them.

The Delay row shows the default time (250 ms), one echo; its range is up to 10 s. The mixer, limiter, Add,
Blend and Gain nodes add nothing. A Delay at Mix 100 % (slapback / doubling; it replaced the old Time offset node) is a deliberate
delay, never counted as latency.

**In a graph**, the app latency is the **critical path** (the slowest route from the microphone to
the output), not the sum of all nodes: Pitch Shift (20 ms) next to Noise Reduction (11 ms) on a
parallel path costs 20 ms, and the faster path is delayed to meet the slower one (alignment, see
[D12](DECISIONS.md)). Two effects in series add up: Noise Reduction → Pitch Shift (Lowest latency)
is 31 ms at 48 kHz.

## How CI checks these numbers

| Check | Test |
|---|---|
| Every effect at every rate (44.1–192 kHz): zero-latency effects report 0, Pitch Shift: measured lag = reported and the same in ms as at 48 kHz | `every_effect_runs_at_every_rate_with_consistent_latency_in_ms` |
| Pitch Shift, each mode: measured by cross-correlation = reported | `pitch_shift_latency_measured_equals_reported_in_every_mode` |
| Noise Reduction at every rate (Reduction 0 dB: cross-correlation lag on noise = reported, exact reconstruction) | `noise_reduction_latency_measured_equals_reported_at_every_rate` |
| Voice Isolation at every rate: measured lag = reported; Noise Reduction methods add up | `voice_isolation_latency_measured_equals_reported_at_every_rate`, `noise_reduction_method_changes_latency_and_stays_finite` |
| Anti-alias: measured lag = 32 samples, aliasing reduced | `anti_alias_oversampling_reports_its_latency_and_reduces_aliasing` |
| Granular pitch keeps window / 2 after the splice rewrite | `pitch_shift_latency_measured_equals_reported_in_every_mode`, `granular_pitch_has_little_grain_wobble` |
| Tier A: every zero-latency effect together adds 0 samples; default chain is bit-exact | `tier_a_voice_with_every_zero_latency_effect_has_zero_latency`, `graph_default_chain_has_no_alignment_and_stays_bit_exact` |
| Parallel paths aligned; alignment follows bypass, mode and **sample-rate** changes | `graph_parallel_paths_are_latency_aligned`, `graph_alignment_follows_latency_changes_and_bypass`, `graph_alignment_follows_sample_rate_changes` |
| Time-based parameters mean the same in ms at every rate | `time_based_parameters_mean_the_same_thing_at_every_rate` |
| Monitor bridge: drift buffer size and correction | `tests/test_monitor.cpp` |

## Recommendations

- **Lowest total latency:** WASAPI Low Latency Mode (the default "fast shared mode"), the smallest
  buffer that runs without dropouts (Auto finds it), and only zero-latency effects. That's the
  device's own buffering and nothing else.
- **Pitch:** "Lowest latency" (20 ms) or "Fast (granular)" (12 ms; since `v0.3.0` much less
  wobble on steady tones, D28).
  Balanced and Best quality are for recordings, not live chat.
- **Noise Reduction** adds about 11 ms at every rate (Neural / Voice Isolation 20 ms). If the
  room is quiet, leave it out; the Noise Gate (0 ms) is often enough. For keyboards, clicks and
  other non-steady noise, Voice Isolation is the one that helps.
- **Sample rate:** latency in ms of the effects doesn't change with the rate; device buffers often
  do (a 128-sample buffer is 2.7 ms at 48 kHz but 1.3 ms at 96 kHz). "Auto (device rate)" avoids
  Windows resampling.

## What is still unverified

CI runs no audio hardware. The driver-reported input / output latency, the virtual cable, and
what the listener hears are only checked by the hardware steps in [TESTING.md](TESTING.md)
(A-, E2- and E5-steps). Report the numbers from `VoiceChanger.exe --diagnostics` with any
latency problem.
