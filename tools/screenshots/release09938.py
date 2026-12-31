"""WinShun 0.99.38. Capture isolated previews and export square brand posters."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

import poster_pipeline as pp


def write_demo_calendar(data_dir: Path) -> None:
    data_dir.mkdir(parents=True, exist_ok=True)
    demo = {
        "version": 1,
        "clock": {
            "enabled": True,
            "top": "HH:mm:ss",
            "bottom": "M/d {lunar_short}",
            "font": 0,
            "tone": 0,
            "align": 1,
        },
        "events": [],
    }
    (data_dir / "calendar.json").write_text(json.dumps(demo, ensure_ascii=False, indent=2), encoding="utf-8")


def capture(build: Path, app_dir: Path, work: Path) -> None:
    pp.capture_previews(
        build / "WinShun.exe",
        work / "app",
        [
            ("plugin-suggest", "--preview-results", ["--plugin-suggest"]),
            ("style-windows", "--preview-results", ["--style-windows"]),
        ],
        accepted_codes=(2,),
    )
    cal_exe = (build / "library-plugins/winshun.calendar/WinShunCalendar.exe").resolve(strict=True)
    cal_data = (work / "calendar-data").resolve()
    write_demo_calendar(cal_data)
    env = {
        **os.environ,
        "QT_SCREEN_SCALE_FACTORS": "2",
        "QT_FONT_DPI": "96",
        "PYTHONDONTWRITEBYTECODE": "1",
        "__COMPAT_LAYER": "RunAsInvoker",
    }
    out = (work / "calendar" / "clock").resolve()
    out.mkdir(parents=True, exist_ok=True)
    print("Capturing calendar clock", flush=True)
    subprocess.run(
        [
            str(cal_exe),
            "--preview-calendar",
            "--app-dir", str(app_dir),
            "--data-dir", str(cal_data),
            "--output", str(out),
            "--page", "2",
            "--theme", "light",
            "--style", "fluent",
            "--corners", "round",
            "--date", "2026-10-01",
        ],
        env=env,
        check=True,
        timeout=120,
    )


def export(work: Path) -> None:
    rows = (
        ("search-smart-suggest", "app/plugin-suggest/plugin-suggest.png", 0,
         "粘贴即识别，[自动推荐工具]", "外语、单词、Base64 与验证码链接回车直达"),
        ("drop-pie-recent", "app/style-windows/style-droppie-recent.png", 0,
         "收藏圆盘，[新增最近文件夹]", "悬停「最近」展开近期目录与子文件夹，拖放更顺手"),
        ("calendar-clock-settings", "calendar/clock/calendar.png", 0,
         "任务栏时间，[按习惯排版]", "自由组合秒数、农历、换行和居中对齐，随时恢复系统时钟"),
    )
    sources = {key: ("L-" + key, path, height) for key, path, height, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, _, title, subtitle in rows)
    pp.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--app-dir", type=Path, help="Capture previews with this Qt deployment directory")
    mode.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.export_only:
        export(args.work.resolve())
    else:
        capture(args.build.resolve(), args.app_dir.resolve(), args.work.resolve())
