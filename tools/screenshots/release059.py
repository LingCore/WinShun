"""Capture the 0.59.0 host and annotation previews, then export brand posters.

Use the deployed host and capture plugin. Use a fresh --work path with a
neutral name, since the panel shows its demo files' temporary paths. Inspect
the raw renders first, then run again with the same --work and --export-only.
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline


HOST_RUNS = (
    ("preview", "--preview-results", ["--content-pane", "--panel-file-preview"]),
    ("folder", "--preview-results", ["--search-folder-menu"]),
    ("favorites", "--preview-results", ["--search-favorites-menu"]),
    ("content", "--preview-settings", ["--content-folders"]),
    ("apps", "--preview-settings", ["--app-visibility"]),
)

CAPTURE_RUNS = (
    ("editor", "--preview-capture-tools", ["--edit-window", "--hollow-arrow"]),
)

SOURCES = {
    "panel-file-preview": ("L-panel-file-preview", "host/preview/panel-file-preview.png", 840),
    "search-folder-menu": ("L-search-folder-menu", "host/folder/search-folder-menu.png", 0),
    "search-favorites-menu": ("L-search-favorites-menu", "host/favorites/search-favorites-menu.png", 0),
    "content-folders": ("L-content-folders", "host/content/content-folders.png", 0),
    "portable-apps": ("L-portable-apps", "host/apps/hidden.png", 0),
    "hollow-arrow": ("L-hollow-arrow", "capture/editor/edit-window.png", 0),
}

POSTERS = (
    ("panel-file-preview", "L-panel-file-preview", "展开面板，[并排预览]", "Alt+P 在结果旁查看文件 · 方向键切换"),
    ("search-folder-menu", "L-search-folder-menu", "从搜索框，[限定文件夹]", "右键输入框选目录 · 保留当前搜索词"),
    ("search-favorites-menu", "L-search-favorites-menu", "搜索框里，[打开收藏]", "点一下直达常用项目 · 不用清空搜索词"),
    ("content-folders", "L-content-folders", "内容搜索，[单独选目录]", "把全文检索限定在工作文件和笔记"),
    ("portable-apps", "L-portable-apps", "应用列表，[筛选和排序]", "就地修改别名 · 已隐藏的应用单独管理"),
    ("hollow-arrow", "L-hollow-arrow", "空心箭头，[看清底图]", "直箭头和曲线箭头可切换为轮廓"),
)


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
        poster_pipeline.capture_previews(args.host, args.work / "host", HOST_RUNS)
        app_dir = str(args.host.resolve().parent)
        capture_runs = [(folder, flag, [*extra, "--app-dir", app_dir]) for folder, flag, extra in CAPTURE_RUNS]
        poster_pipeline.capture_previews(args.capture, args.work / "capture", capture_runs)
    else:
        poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
