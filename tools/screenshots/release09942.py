"""WinShun 0.99.42. Capture isolated Clock and calendar 1.6.0 settings preview and export square brand poster."""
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
            "top": "HH:mm:ss ddd {festival}",
            "bottom": "M月d日 {lunar}",
            "font": 0,
            "tone": 0,
            "align": 1,
        },
        "events": [],
    }
    (data_dir / "calendar.json").write_text(json.dumps(demo, ensure_ascii=False, indent=2), encoding="utf-8")


def capture(build: Path, app_dir: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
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
    print("Capturing calendar clock 1.6.0", flush=True)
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
            "--date", "2026-09-20",
        ],
        env=env,
        check=True,
        timeout=120,
    )


def export(work: Path) -> None:
    rows = (
        ("calendar-clock-settings", "calendar/clock/calendar.png", 0,
         "任务栏时间，[显示节日与节气]", "一键选用「节日节气」预设，平日自动隐藏不占地"),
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
