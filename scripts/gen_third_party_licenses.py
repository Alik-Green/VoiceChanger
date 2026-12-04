#!/usr/bin/env python3
"""Regenerates THIRD_PARTY_LICENSES.txt from the pinned dependency sources.

Usage (after any configure, so build/_deps/<preset>/ is populated):
    python3 scripts/gen_third_party_licenses.py build/_deps/linux-release [agpl-3.0.txt]

The AGPLv3 text can be fetched with:  gh api licenses/agpl-3.0 -q .body > agpl-3.0.txt
"""
import pathlib
import sys

deps = pathlib.Path(sys.argv[1])
agpl = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else None
juce = deps / "juce-src"
mods = juce / "modules"

SECTIONS = [
    ("JUCE 8.0.17-security (juce-framework/JUCE @ dabd5ad13cd869cba41046947fffc8e5ce5cd662)",
     "Used under the GNU AGPLv3 (full text at the end of this file). JUCE is also\n"
     "available under a commercial licence from Raw Material Software Ltd.",
     juce / "LICENSE.md"),
    ("FLAC (bundled in JUCE juce_audio_formats)", None,
     mods / "juce_audio_formats/codecs/flac/Flac Licence.txt"),
    ("Ogg Vorbis (bundled in JUCE juce_audio_formats)", None,
     mods / "juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt"),
    ("zlib (bundled in JUCE juce_core)", None, mods / "juce_core/zip/zlib/README"),
    ("libpng (bundled in JUCE juce_graphics)", None, mods / "juce_graphics/image_formats/pnglib/LICENSE"),
    ("Independent JPEG Group jpeglib (bundled in JUCE juce_graphics)", None,
     mods / "juce_graphics/image_formats/jpglib/README"),
    ("HarfBuzz (bundled in JUCE juce_graphics)", None, mods / "juce_graphics/fonts/harfbuzz/COPYING"),
    ("SheenBidi (bundled in JUCE juce_graphics)", None, mods / "juce_graphics/unicode/sheenbidi/LICENSE"),
    ("Signalsmith Stretch 1.4.0 (@ a670068d9aeb64913331d5cc29337b19a457a7df)", None,
     deps / "signalsmith_stretch-src/LICENSE.txt"),
    ("Signalsmith Linear 0.6.4 (@ de55e6a50ffcf6f8f43f649692d94691c7025151)", None,
     deps / "signalsmith_linear-src/LICENSE.txt"),
    ("RNNoise 0.1.1 (xiph/rnnoise @ 6cbfd53eb348a8d394e0757b4025c6ded34eb2b6)",
     "Voice Isolation / Noise Reduction (Neural) / Voice Activity. Includes KISS FFT.",
     deps / "rnnoise-src/COPYING"),
    ("PocketSphinx 5.0.4 (cmusphinx/pocketsphinx @ a9ec4b881de75771d8e6b8ded2823266589cbd5d)",
     "Keyword trigger (offline speech recognition). Includes the WebRTC VAD code listed below.",
     deps / "pocketsphinx-src/LICENSE"),
    ("PocketSphinx US English acoustic model (model/en-us, embedded as a zip)",
     "The pronouncing dictionary (cmudict-en-us.dict) is from the CMU Pronouncing Dictionary,\n"
     "distributed with PocketSphinx under the licence above.",
     deps / "pocketsphinx-src/model/en-us/en-us/README"),
]

out = []
out.append("VoiceChanger - third-party software licences\n")
out.append("=" * 78 + "\n\n")
out.append(
    "VoiceChanger.exe contains code from the projects below. MP3 decoding uses JUCE's\n"
    "own MP3 decoder (juce_MP3AudioFormat.cpp, JUCE licence). ASIO support is NOT\n"
    "compiled into released builds (VC_ENABLE_ASIO=OFF).\n\n")

for title, note, path in SECTIONS:
    out.append("-" * 78 + "\n" + title + "\n" + "-" * 78 + "\n")
    if note:
        out.append(note + "\n\n")
    text = path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip()
    out.append(text + "\n\n")

# Appended by hand when the file is regenerated (not from build/_deps): the
# Lucide icon licence and the MIT KEMAR HRTF credit (see the current file).

if agpl:
    out.append("-" * 78 + "\nGNU AFFERO GENERAL PUBLIC LICENSE, Version 3\n" + "-" * 78 + "\n")
    out.append(agpl.read_text(encoding="utf-8").replace("\r\n", "\n").strip() + "\n")

pathlib.Path("THIRD_PARTY_LICENSES.txt").write_text("".join(out), encoding="utf-8")
print("Wrote THIRD_PARTY_LICENSES.txt")
