"""WinShun 0.99.31: One line plugin, plugin storage migration, folder preview thumbnails, Copilot key."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline


def fetch_yiyan_ui_spec(yiyan: Path, data_dir: Path) -> dict:
    """Ask the real WinShunYiyan.exe for its production settings UI spec."""
    data_dir.mkdir(parents=True, exist_ok=True)
    proc = subprocess.Popen(
        [str(yiyan)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
    )
    assert proc.stdin is not None and proc.stdout is not None

    def send(obj: dict) -> None:
        proc.stdin.write(json.dumps(obj, ensure_ascii=False) + "\n")
        proc.stdin.flush()

    settings = {
        "format": "{星期} · {一言}",
        "source": "mine",
        "frequency": "interval",
        "interval": 30,
        "unit": "minutes",
        "order": "shuffle",
        "lines": "一次做好一件事\n从一小步开始\n别忘了抬头看看远处",
    }
    send({
        "jsonrpc": "2.0",
        "id": 1,
        "method": "initialize",
        "params": {
            "dataDir": str(data_dir),
            "locale": "zh",
            "capabilities": {"hostUi": True},
            "settings": settings,
        },
    })
    send({"jsonrpc": "2.0", "id": 2, "method": "showSettings", "params": {}})

    spec = None
    while True:
        line = proc.stdout.readline()
        if not line:
            break
        msg = json.loads(line)
        if msg.get("method") == "winshun/tool":
            params = msg.get("params") or {}
            if params.get("name") == "ui_open":
                spec = params.get("arguments")
                send({"jsonrpc": "2.0", "id": msg["id"], "result": {"windowId": "main", "open": True}})
                break
            send({"jsonrpc": "2.0", "id": msg["id"], "result": {}})
    send({"jsonrpc": "2.0", "id": 3, "method": "shutdown", "params": {}})
    proc.stdin.close()
    proc.wait(timeout=10)
    if not isinstance(spec, dict):
        raise RuntimeError("WinShunYiyan.exe did not emit ui_open spec")
    return spec


def capture(build: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
    exe = build / "WinShun.exe"
    yiyan = build / "library-plugins/winshun.yiyan/WinShunYiyan.exe"
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        for binary in (exe, yiyan):
            print(binary, hashlib.sha256(binary.read_bytes()).hexdigest(), file=log)

    spec_path = work / "yiyan-spec.json"
    spec = fetch_yiyan_ui_spec(yiyan, work / "yiyan-data")
    spec_path.write_text(json.dumps(spec, ensure_ascii=False, indent=2), encoding="utf-8")

    poster_pipeline.capture_previews(
        exe,
        work / "app",
        (
            ("placeholder", "--preview-results", ["--placeholder"]),
            ("yiyan-ui", "--preview-plugin-ui", ["--spec", str(spec_path), "--plugin-name", "一言"]),
            ("storage", "--preview-settings", ["--page", "0", "--plugin-move"]),
            ("copilot", "--preview-settings", ["--page", "1", "--launcher-hotkey", "Win+Shift+F23"]),
            ("folder", "--preview-results", ["--preview-reveal"]),
        ),
        accepted_codes=(0, 2, 4),
        known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING, "propagateSizeHints", "preview reveal regression"),
    )


def export(work: Path) -> None:
    def pair(name: str, first: str, second: str, vertical: bool = True) -> None:
        a, b = [Image.open(work / path).convert("RGBA") for path in (first, second)]
        gap = 28
        if vertical:
            size = max(a.width, b.width), a.height + gap + b.height
            offset = (size[0] - b.width) // 2, a.height + gap
            first_xy = (size[0] - a.width) // 2, 0
        else:
            size = a.width + gap + b.width, max(a.height, b.height)
            offset = a.width + gap, (size[1] - b.height) // 2
            first_xy = 0, (size[1] - a.height) // 2
        canvas = Image.new("RGBA", size)
        for picture, xy in ((a, first_xy), (b, offset)):
            if picture.getchannel("A").getextrema() == (255, 255):
                picture = poster_pipeline.art.screen_piece(picture, radius=14)
            canvas.alpha_composite(picture, xy)
        canvas.save(work / name)

    pair("yiyan-pair.png", "app/placeholder/clock.png", "app/yiyan-ui/window.png", True)
    with Image.open(work / "app/storage/p00-t0.png") as storage:
        storage.crop((500, 2698, 1790, 3251)).save(work / "storage-crop.png")
    with Image.open(work / "app/copilot/p01-t0.png") as copilot:
        copilot.crop((496, 1270, 1796, 2110)).save(work / "copilot-crop.png")

    rows = (
        ("yiyan", "yiyan-pair.png", "搜索框[显示日期与一言]", "一言插件可插变量、导入 TXT 句库并定时轮换"),
        ("plugin-storage", "storage-crop.png", "插件和模型[移到其他盘]", "设置 › 常规里迁移插件、语音和本地大模型目录"),
        ("folder-preview", "app/folder/folder-pictures.png", "预览文件夹[先看里面图片]", "目录树上方直接展示最多六张本地图片缩略图"),
        ("copilot-key", "copilot-crop.png", "按 Copilot 键[开关搜索框]", "在快捷键框里直接按下录制，清除后恢复原功能"),
    )
    sources = {key: ("L-" + key, path, 0) for key, path, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, title, subtitle in rows)
    poster_pipeline.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        capture(args.build.resolve(), args.work.resolve())
    else:
        export(args.work.resolve())
