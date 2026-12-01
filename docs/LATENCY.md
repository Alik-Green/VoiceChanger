# Latency report (v0.2.0)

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
| Bitcrusher | 0 | 0 | 0 | 0 | 0 |
| Chorus / Flanger | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) | 0 (creative 12.0 ms) |
| Compressor | 0 | 0 | 0 | 0 | 0 |
| Delay | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) | 0 (creative 250.0 ms) |
| Distortion | 0 | 0 | 0 | 0 | 0 |
| Equalizer | 0 | 0 | 0 | 0 | 0 |
| Gain | 0 | 0 | 0 | 0 | 0 |
| Noise Gate | 0 | 0 | 0 | 0 | 0 |
| Noise Reduction | 11.6 ms (511) | 10.6 ms (511) | 11.6 ms (1023) | 10.7 ms (1023) | 10.7 ms (2047) |
| Pitch Shift: Lowest latency | 20.0 ms (881) | 20.0 ms (960) | 20.0 ms (1763) | 20.0 ms (1920) | 20.0 ms (3840) |
| Pitch Shift: Balanced | 50.0 ms (2205) | 50.0 ms (2400) | 50.0 ms (4410) | 50.0 ms (4800) | 50.0 ms (9600) |
| Pitch Shift: Best quality | 120.0 ms (5291) | 120.0 ms (5760) | 120.0 ms (10583) | 120.0 ms (11520) | 120.0 ms (23040) |
| Pitch Shift: Fast (granular) | 12.0 ms (529) | 12.0 ms (576) | 12.0 ms (1058) | 12.0 ms (1152) | 12.0 ms (2304) |
| Reverb | 0 | 0 | 0 | 0 | 0 |
| Robot | 0 | 0 | 0 | 0 | 0 |

The Delay row shows the default time (250 ms); its range is up to 10 s. The mixer, limiter, Add,
Blend and Gain nodes add nothing. The Time offset node is a deliberate delay (creative, up to 2 s).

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
| Tier A: every zero-latency effect together adds 0 samples; default chain is bit-exact | `tier_a_voice_with_every_zero_latency_effect_has_zero_latency`, `graph_default_chain_has_no_alignment_and_stays_bit_exact` |
| Parallel paths aligned; alignment follows bypass, mode and **sample-rate** changes | `graph_parallel_paths_are_latency_aligned`, `graph_alignment_follows_latency_changes_and_bypass`, `graph_alignment_follows_sample_rate_changes` |
| Time-based parameters mean the same in ms at every rate | `time_based_parameters_mean_the_same_thing_at_every_rate` |
| Monitor bridge: drift buffer size and correction | `tests/test_monitor.cpp` |

## Recommendations

- **Lowest total latency:** WASAPI Low Latency Mode (the default "fast shared mode"), the smallest
  buffer that runs without dropouts (Auto finds it), and only zero-latency effects. That's the
  device's own buffering and nothing else.
- **Pitch:** "Lowest latency" (20 ms) or "Fast (granular)" (12 ms, some wobble on steady tones).
  Balanced and Best quality are for recordings, not live chat.
- **Noise Reduction** adds about 11 ms at every rate. If the room is quiet, leave it out; the Noise
  Gate (0 ms) is often enough.
- **Sample rate:** latency in ms of the effects doesn't change with the rate; device buffers often
  do (a 128-sample buffer is 2.7 ms at 48 kHz but 1.3 ms at 96 kHz). "Auto (device rate)" avoids
  Windows resampling.

## What is still unverified

CI runs no audio hardware. The driver-reported input / output latency, the virtual cable, and
what the listener hears are only checked by the hardware steps in [TESTING.md](TESTING.md)
(A-, E2- and E5-steps). Report the numbers from `VoiceChanger.exe --diagnostics` with any
latency problem.
