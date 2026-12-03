"""Capture the 0.62.0 favorite groups preview, then export brand posters.

Use the deployed host and capture plugin. Use a fresh --work path with a
neutral name (e.g. F:\\Win顺演示\\release062-shots), since the favorites picker
shows its demo portable app's temporary path. Inspect the raw renders first,
then run again with the same --work and --export-only.
"""

import argparse
import hashlib
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

from PIL import Image

import art
import poster_pipeline
import shots


HOST_RUNS = (
    ("groups", "--preview-results", ["--favorite-groups"]),
)

CAPTURE_RUNS = ()

# (shot_name, relative_raw_path, optional_crop_box (left, top, right, bottom))
SOURCES = {
    "favorite-groups": ("L-favorite-groups", "host/groups/launcher-tiles-work.png", None),
}

POSTERS = (
    ("favorite-groups", "L-favorite-groups", "收藏夹，[可以分组了]", "工作、项目各归一组 · 图标直接拖进分组"),
)


def export_cropped_posters(work: Path) -> None:
    work = work.resolve()
    shots_dir = work / "shots"
    masters = work / "poster-masters"
    shots_dir.mkdir(exist_ok=True)
    masters.mkdir(exist_ok=True)

    selected = {}
    for file_stem, (shot_name, raw_rel, box) in SOURCES.items():
        source = work / raw_rel
        if not source.is_file():
            raise FileNotFoundError(source)
        with Image.open(source) as image:
            rgba = image.convert("RGBA")
            if box:
                left, top, right, bottom = box
                rgba = rgba.crop((left, top, min(right, rgba.width), min(bottom, rgba.height)))
            if rgba.getchannel("A").getextrema() == (255, 255):
                rgba = art.screen_piece(rgba, radius=16)
            padded = Image.new("RGBA", (rgba.width + 96, rgba.height + 96))
            padded.alpha_composite(rgba, (48, 48))
            padded.save(shots_dir / f"{shot_name}.png")
        selected[file_stem] = hashlib.sha256(source.read_bytes()).hexdigest()

    original_readme_only = shots.README_ONLY
    try:
        shots.README_ONLY = tuple(entry for entry in original_readme_only if entry[0] not in SOURCES) + tuple(POSTERS)
        for job in shots.jobs(("readme",), shots_dir, work / "out"):
            if job[2].stem in selected:
                shots.run(job)
                shots.make(job[0], job[1]).save(masters / f"{job[2].stem}.png")
                print("Exported", job[2].name, flush=True)
    finally:
        shots.README_ONLY = original_readme_only

    (work / "poster-sources.json").write_text(json.dumps(selected, indent=2), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", type=Path)
    parser.add_argument("--capture", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.host:
            parser.error("--capture-only needs --host")
        if args.work.exists():
            parser.error("--work must be a fresh directory")
        poster_pipeline.capture_previews(args.host, args.work / "host", HOST_RUNS, scale="2")
    else:
        export_cropped_posters(args.work)


if __name__ == "__main__":
    main()
