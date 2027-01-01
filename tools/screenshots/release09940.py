"""WinShun 0.99.40. Capture isolated calendar reminder alert card preview and export square brand poster."""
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
        },
        "events": [
            {
                "title": "妈妈生日",
                "date": "1968-10-01",
                "kind": 1,
                "moon": False,
                "lead": 3,
                "time": "09:00",
                "onDay": True,
            },
            {
                "title": "季度复盘与版本发布",
                "date": "2026-10-01",
                "kind": 0,
                "moon": False,
                "lead": 1,
                "time": "10:00",
                "onDay": True,
            },
            {
                "title": "结婚纪念日",
                "date": "2021-10-04",
                "kind": 2,
                "moon": False,
                "lead": 3,
                "time": "09:00",
                "onDay": True,
            },
        ],
    }
    (data_dir / "calendar.json").write_text(json.dumps(demo, ensure_ascii=False, indent=2), encoding="utf-8")


def capture(build: Path, app_dir: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=False)
    cal_exe = (build / "library-plugins/winshun.calendar/WinShunCalendar.exe").resolve(strict=True)
    cal_data = (work / "calendar-data").resolve()
    write_demo_calendar(cal_data)
    out = (work / "calendar" / "alert").resolve()
    out.mkdir(parents=True, exist_ok=True)
    env = {
        **os.environ,
        "QT_SCREEN_SCALE_FACTORS": "2",
        "QT_FONT_DPI": "96",
        "PYTHONDONTWRITEBYTECODE": "1",
        "__COMPAT_LAYER": "RunAsInvoker",
    }
    print("Capturing calendar alert", flush=True)
    subprocess.run(
        [
            str(cal_exe),
            "--preview-calendar",
            "--alert",
            "--date", "2026-10-01",
            "--app-dir", str(app_dir),
            "--data-dir", str(cal_data),
            "--output", str(out),
            "--theme", "light",
            "--style", "fluent",
            "--corners", "round",
        ],
        env=env,
        check=True,
        timeout=120,
    )


def export(work: Path) -> None:
    rows = (
        ("calendar-reminder", "calendar/alert/calendar.png", 0,
         "到点置顶提醒，[不抢输入焦点]", "点「知道了」或稍后提醒，全屏勿扰自动暂缓并跨重启保留"),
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
