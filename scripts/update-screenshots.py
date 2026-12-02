#!/usr/bin/env python3
"""Refresh docs/screenshots from a `VoiceChanger --screenshot <dir>` run and rewrite its index.

    ./build/linux-ui/VoiceChanger_artefacts/Debug/VoiceChanger --screenshot /tmp/shots
    python3 scripts/update-screenshots.py /tmp/shots
"""
import pathlib, shutil, sys

GROUPS = [  # (heading, filename prefix), first match wins
    ("Mixer", "dark_mixer"), ("Soundboard", "dark_soundboard"), ("Graph", "dark_graph"),
    ("Settings", "dark_settings"), ("Light and high contrast", "light_"),
    ("Light and high contrast", "high_contrast_"), ("Dialogs and overlays", "dark_"),
]

def main() -> None:
    src = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else sys.exit(__doc__)
    dst = pathlib.Path(__file__).resolve().parent.parent / "docs" / "screenshots"
    shots = sorted(src.glob("*.png"))
    if not shots:
        sys.exit(f"no PNGs in {src}")
    dst.mkdir(parents=True, exist_ok=True)
    for old in dst.glob("*.png"):
        old.unlink()
    for s in shots:
        shutil.copy2(s, dst / s.name)

    sections: dict[str, list[str]] = {}
    for s in shots:
        heading = next(h for h, p in GROUPS if s.name.startswith(p)) if any(s.name.startswith(p) for _, p in GROUPS) else "Other"
        sections.setdefault(heading, []).append(s.name)

    lines = ["# UI screenshots", "",
             "Rendered offscreen by `VoiceChanger --screenshot <dir>` with demo data (no audio device, no",
             "settings written). These come from the Linux build, so the font is DejaVu Sans rather than",
             "Segoe UI; CI's `ui-screenshots` artifact has the same set rendered on Windows.", "",
             "To comment on one, open an issue or PR comment and mention its file name, e.g.",
             "`dark_mixer.png`. Refresh them with `python3 scripts/update-screenshots.py <dir>`.", ""]
    order = ["Mixer", "Soundboard", "Graph", "Settings", "Dialogs and overlays", "Light and high contrast", "Other"]
    for h in [h for h in order if h in sections]:
        lines += [f"## {h}", ""]
        for name in sections[h]:
            lines += [f"### `{name}`", "", f"![{name}]({name})", ""]
    (dst / "README.md").write_text("\n".join(lines))
    print(f"copied {len(shots)} screenshots to {dst}")

if __name__ == "__main__":
    main()
