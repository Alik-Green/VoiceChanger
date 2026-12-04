#!/usr/bin/env python3
"""Generates src/dsp/HrtfData.cpp: the HRTF table the 3D Panner and the
Direction Detector use (D40).

Source: the MIT KEMAR "normal pinna" HRIR set (Gardner & Martin, MIT Media
Lab, 1994: "provided free with no restrictions on use, provided the authors
are cited"), as the SOFA file shipped by libmysofa (BSD-3) at a pinned commit.

Processing (offline, so the app needs no SOFA/HDF5 reader):
  1. Left-ear HRIRs of all 710 directions (the set is exactly left/right
     symmetric: right ear at azimuth a = left ear at -a; checked below).
  2. Diffuse-field equalisation: the solid-angle weighted average spectrum of
     all directions is divided out (1/3-octave smoothed, limited to +-15 dB,
     held below 200 Hz and above 16 kHz, minimum phase). This removes the
     measurement speaker and ear-canal colouring, so a sound from all around
     keeps its tone and only the direction cues remain.
  3. Onset alignment: each HRIR starts 4 samples before its onset; the onset
     (in samples at 44.1 kHz) is stored separately so the runtime can apply
     it as a smooth fractional delay (interaural time difference) and
     interpolate aligned responses without comb filtering.
  4. 128 taps (99 % of the energy on average), raised-cosine end, int16.

Usage: python3 scripts/make-hrtf-data.py   (needs numpy, h5py; downloads ~200 MB)
"""
import hashlib
import io
import math
import os
import sys
import tarfile
import urllib.request

import h5py
import numpy as np

COMMIT = "648eed03472e6720a1ea45d1a1f86c4efb569ff9"
URL = f"https://codeload.github.com/hoene/libmysofa/tar.gz/{COMMIT}"
MEMBER = f"libmysofa-{COMMIT}/share/MIT_KEMAR_normal_pinna.sofa"
SHA256 = "2768ac841213a7ae11d1ea7fd0f25a69b39216102dc5dd913ea6ba0f0dc57e28"
TAPS = 128
PRE = 4
OUT = os.path.join(os.path.dirname(__file__), "..", "src", "dsp", "HrtfData.cpp")


def fetch():
    cache = "/tmp/MIT_KEMAR_normal_pinna.sofa"
    if not os.path.exists(cache):
        print("downloading", URL)
        data = urllib.request.urlopen(URL).read()
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as t:
            with open(cache, "wb") as f:
                f.write(t.extractfile(MEMBER).read())
    digest = hashlib.sha256(open(cache, "rb").read()).hexdigest()
    if digest != SHA256:
        sys.exit(f"sha256 mismatch: {digest}")
    return cache


def third_octave_smooth(freqs, power):
    out = np.empty_like(power)
    for k, f in enumerate(freqs):
        if f <= 0:
            out[k] = power[k]
            continue
        lo, hi = f / 2 ** (1 / 6), f * 2 ** (1 / 6)
        sel = (freqs >= lo) & (freqs <= hi)
        out[k] = power[sel].mean()
    return out


def minimum_phase(mag, n):
    """Minimum-phase impulse response for a magnitude on rfft bins of size n."""
    logm = np.log(np.maximum(mag, 1e-6))
    c = np.fft.irfft(logm, n)
    fold = np.zeros(n)
    fold[0] = c[0]
    fold[1:n // 2] = 2 * c[1:n // 2]
    fold[n // 2] = c[n // 2]
    return np.fft.irfft(np.exp(np.fft.rfft(fold)), n)


def main():
    f = h5py.File(fetch(), "r")
    ir = f["Data.IR"][:].astype(np.float64)        # (710, 2, 512)
    pos = f["SourcePosition"][:]                    # az (deg, CCW, 0 = front), el, r
    fs = float(f["Data.SamplingRate"][0])
    assert fs == 44100.0 and ir.shape == (710, 2, 512)

    # Symmetry check: right ear at az == left ear at 360 - az.
    index = {(round(a, 3), e): i for i, (a, e, _) in enumerate(pos)}
    for i, (a, e, _) in enumerate(pos):
        j = index[(round((360 - a) % 360, 3), e)]
        assert np.array_equal(ir[i, 0], ir[j, 1])

    left = ir[:, 0, :]
    els = np.unique(pos[:, 1])

    # Solid-angle weights (ring area / count).
    w = np.zeros(len(pos))
    for el in els:
        sel = pos[:, 1] == el
        lo, hi = math.radians(max(-90, el - 5)), math.radians(min(90, el + 5))
        w[sel] = (math.sin(hi) - math.sin(lo)) / sel.sum()

    nfft = 4096
    freqs = np.fft.rfftfreq(nfft, 1 / fs)
    spec = np.abs(np.fft.rfft(left, nfft, axis=1)) ** 2
    avg = (spec * w[:, None]).sum(0) / w.sum()
    avg = third_octave_smooth(freqs, avg)
    inv = 1 / np.sqrt(avg)
    ref = np.median(inv[(freqs > 500) & (freqs < 4000)])
    inv = np.clip(inv, ref * 10 ** (-15 / 20), ref * 10 ** (15 / 20))
    inv[freqs < 200] = inv[np.argmax(freqs >= 200)]
    inv[freqs > 16000] = inv[np.argmax(freqs > 16000)]
    eq = minimum_phase(inv, nfft)[:256]
    eq[-64:] *= np.cos(np.linspace(0, math.pi / 2, 64)) ** 2

    # Order: by elevation ring, then azimuth ascending.
    order = sorted(range(len(pos)), key=lambda i: (pos[i, 1], pos[i, 0]))
    taps = np.zeros((len(pos), TAPS))
    starts = np.zeros(len(pos), int)
    fade = np.ones(TAPS)
    fade[-24:] = np.cos(np.linspace(0, math.pi / 2, 24)) ** 2
    for row, i in enumerate(order):
        h = np.convolve(left[i], eq)
        thr = 0.25 * np.abs(h).max()
        onset = int(np.argmax(np.abs(h) > thr))
        start = max(0, onset - PRE)
        seg = h[start:start + TAPS]
        taps[row, :len(seg)] = seg
        taps[row] *= fade
        starts[row] = start
    starts -= starts.min()
    assert starts.max() < 256

    ww = w[order]
    energy = (taps ** 2).sum(1)
    taps /= math.sqrt((energy * ww).sum() / ww.sum())
    scale = np.abs(taps).max() / 32767.0
    q = np.round(taps / scale).astype(np.int16)

    front = next(r for r, i in enumerate(order) if pos[i, 0] == 0 and pos[i, 1] == 0)
    print("front energy (dB):", 10 * math.log10((taps[front] ** 2).sum()), "max delay", starts.max())

    rings = []
    for el in els:
        sel = [r for r, i in enumerate(order) if pos[i, 1] == el]
        rings.append((float(el), sel[0], len(sel)))

    with open(OUT, "w") as out:
        out.write("// Generated by scripts/make-hrtf-data.py. Do not edit.\n")
        out.write("// MIT KEMAR HRTF measurements (normal pinna): Bill Gardner and Keith Martin,\n")
        out.write("// MIT Media Lab, 1994. \"Provided free with no restrictions on use, provided\n")
        out.write("// the authors are cited.\" Diffuse-field equalised, onset aligned, left ear.\n")
        out.write(f"// Source: libmysofa {COMMIT} share/MIT_KEMAR_normal_pinna.sofa (sha256 {SHA256[:16]}...).\n\n")
        out.write('#include "HrtfData.h"\n\nnamespace vc::dsp::hrtfdata {\n\n')
        out.write(f"const float kScale = {scale:.10e}f;\n\n")
        out.write("const Ring kRings[kNumRings] = {\n")
        for el, s, n in rings:
            out.write(f"    {{ {el:.1f}f, {s}, {n} }},\n")
        out.write("};\n\n")
        out.write("const unsigned char kOnset[kNumDirections] = {\n")
        for k in range(0, len(starts), 32):
            out.write("    " + ", ".join(str(int(v)) for v in starts[k:k + 32]) + ",\n")
        out.write("};\n\n")
        out.write("const short kTaps[kNumDirections * kNumTaps] = {\n")
        flat = q.reshape(-1)
        for k in range(0, len(flat), 24):
            out.write("    " + ",".join(str(int(v)) for v in flat[k:k + 24]) + ",\n")
        out.write("};\n\n} // namespace vc::dsp::hrtfdata\n")
    print("wrote", os.path.normpath(OUT), len(rings), "rings")


if __name__ == "__main__":
    main()
