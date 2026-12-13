"""Build the four 0.87 posters from production previews under <work>/raw.

Use scale 2, --renderer d3d11 for WinShun and WinShunCapture.
WinShun --preview-settings <raw>/settings --file-actions
WinShun --preview-results <raw>/results --file-actions
WinShunCapture --preview-capture-tools <raw>/capture --rounded-corners
WinShunGestures --editor --preview <raw>/gestures-corners.png --page 2 --width 920 --height 810
"""

import argparse
from pathlib import Path
import sys

from PIL import Image

sys.dont_write_bytecode = True
import poster_pipeline


SOURCES = {
    "file-actions": ("L-file-actions", "raw/settings/file-actions.png", 0),
    "wsl-results": ("L-wsl-results", "raw/results/wsl-results.png", 0),
    "capture-round": ("L-capture-round", "capture-detail.png", 0),
    "gestures-corners": ("L-gestures-corners", "raw/gestures-corners.png", 1380),
}

POSTERS = (
    ("file-actions", "L-file-actions", "选中文件，[一键打开]", "指定编辑器或打开终端 · 快捷键自己定"),
    ("wsl-results", "L-wsl-results", "搜得到，[打开再启动]", "WSL 停着也能搜 · 打开文件时再启动对应的发行版"),
    ("capture-round", "L-capture-round", "截图也能[带圆角]", "点一下切换圆角大小 · 右键恢复直角"),
    ("gestures-corners", "L-gestures-corners", "鼠标到角落，[停多久]", "调好触发时间 · 路过屏幕角落时少误触"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    work = parser.parse_args().work
    with Image.open(work / "raw/capture/roundedcorners-20.png") as screen:
        screen.crop((440, 248, 1940, 1288)).save(work / "capture-detail.png")
    poster_pipeline.export_posters(work, SOURCES, POSTERS)
