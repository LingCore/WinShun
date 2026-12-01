"""Capture the 0.60.0 host, plugin UI and capture OCR previews, then export brand posters.

Use the deployed host and capture plugin. Use a fresh --work path with a
neutral name (e.g. F:\\Win顺演示\\release060-shots), since the favorites picker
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
    ("favorites", "--preview-settings", ["--favorite-apps-picker"]),
    ("clipkeys", "--preview-settings", ["--page", "7"]),
    ("pluginui", "--preview-plugin-ui", []),
    ("service", "--preview-settings", ["--service-blocked"]),
)

CAPTURE_RUNS = (
    ("ocr", "--preview-ocr", ["--bubble"]),
)

# (shot_name, relative_raw_path, optional_crop_box (left, top, right, bottom))
SOURCES = {
    "favorite-apps-picker": ("L-favorite-apps-picker", "host/favorites/favorite-apps-picker.png", None),
    "clipboard-panel-keys": ("L-clipboard-panel-keys", "host/clipkeys/p07-t1.png", (485, 2245, 1805, 3655)),
    "plugin-host-ui": ("L-plugin-host-ui", "host/pluginui/tool-split.png", None),
    "index-service-status": ("L-index-service-status", "host/service/service-portable-stopped.png", None),
    "ocr-card-pin": ("L-ocr-card-pin", "capture/ocr/ocr-bubble-pinned.png", None),
}

POSTERS = (
    ("favorite-apps-picker", "L-favorite-apps-picker", "收藏夹，[按搜索挑应用]", "拼音缩写批量勾选 · 便携软件直接加入"),
    ("clipboard-panel-keys", "L-clipboard-panel-keys", "剪贴板按键，[全部可自定义]", "钉住、预览、贴图、编辑等快捷键自由改"),
    ("plugin-host-ui", "L-plugin-host-ui", "插件原生界面，[零 SDK 直出]", "由主程序直接渲染 · 自动匹配主题与浅深色"),
    ("index-service-status", "L-index-service-status", "索引服务状态，[随时一目了然]", "实时显示运行状况 · 异常时一键安装或恢复"),
    ("ocr-card-pin", "L-ocr-card-pin", "识别文字卡片，[可钉住可拖动]", "点外部即收起 · 自动消失时长随心设"),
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
        if not args.host or not args.capture:
            parser.error("--capture-only needs --host and --capture")
        if args.work.exists():
            parser.error("--work must be a fresh directory")
        poster_pipeline.capture_previews(args.host, args.work / "host", HOST_RUNS, scale="2")
        app_dir = str(args.host.resolve().parent)
        capture_runs = [(folder, flag, [*extra, "--app-dir", app_dir]) for folder, flag, extra in CAPTURE_RUNS]
        poster_pipeline.capture_previews(args.capture, args.work / "capture", capture_runs, scale="3")
    else:
        export_cropped_posters(args.work)


if __name__ == "__main__":
    main()
