"""Render 0.88.0 posters using the existing square template and real 2x D3D11 previews.

WinShun --preview-settings <work>/raw/arke --arke-typing --renderer d3d11 --scale 2
WinShun --preview-settings <work>/raw/ru --russian --page 2 --renderer d3d11 --scale 2
WinShun --preview-plugin-ui <work>/raw/plugin --collapsed --renderer d3d11 --scale 2
"""

import argparse
from pathlib import Path
import sys

from PIL import Image

sys.dont_write_bytecode = True
import poster_pipeline


SOURCES = {
    "arke-typing": ("L-arke-typing", "raw/arke/arke-typing.png", 0),
    "russian": ("L-russian", "raw/ru/search-Русский.png", 0),
    "plugin-collapse": ("L-plugin-collapse", "tool-states.png", 0),
    "plugin-form": ("L-plugin-form", "raw/plugin/settings-form.png", 0),
}

POSTERS = (
    ("arke-typing", "L-arke-typing", "在 Arke 里[直接搜]", "文件列表里输入字母或数字 · 搜索当前分栏"),
    ("russian", "L-russian", "新增[俄语界面]", "在外观里选择 Русский · 切换后立即生效"),
    ("plugin-collapse", "L-plugin-collapse", "插件窗口[一键收起]", "只留标题栏 · 常用操作仍在手边"),
    ("plugin-form", "L-plugin-form", "按 Tab [切换控件]", "用键盘逐项调整插件设置 · Shift + Tab 返回上一项"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    work = parser.parse_args().work
    with Image.open(work / "raw/plugin/tool-split.png") as tool, Image.open(work / "raw/plugin/collapsed.png") as bar:
        assert tool.width == bar.width
        states = Image.new("RGBA", (tool.width, tool.height + bar.height + 40))
        for screen, y in ((tool, 0), (bar, tool.height + 40)):
            states.alpha_composite(poster_pipeline.art.screen_piece(screen.convert("RGBA"), radius=16), (0, y))
        states.save(work / "tool-states.png")
    poster_pipeline.export_posters(work, SOURCES, POSTERS)
