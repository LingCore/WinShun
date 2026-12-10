"""Export the 0.82.0 brand poster of 空格预览.

The raw picture is the real preview window, taken from a running program
(--probe-runtime <dir> --live) after Space on demo\\年度报告 封面.png in File
Explorer; save it as <work>/raw/space-preview.png, then run with --work.
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline


SOURCES = {
    "space-preview": ("L-space-preview", "raw/space-preview.png", 0),
}

POSTERS = (
    ("space-preview", "L-space-preview", "按下空格，[看一眼就知道]", "资源管理器和桌面里选中文件按空格 · 不用打开就能看"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    args = parser.parse_args()
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
