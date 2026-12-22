#!/usr/bin/env python3
"""Probe test for the keep-images change.

Runs WinShun's --idle-open-check probe (17,449 System32 entries, 4 cycles,
with the clipboard) and checks that, after IdleTrim gives memory back, the
launcher and clipboard keep only a few MB of private memory and still open
and search as quickly as before. Optionally compares against a baseline
idle-open.json recorded before the change.

Usage (from the project root):
  python tests/live/idle-memory/keep-images-check.py
  python tests/live/idle-memory/keep-images-check.py --baseline build/perf/probe-idle-base/idle-open.json
  python tests/live/idle-memory/keep-images-check.py --exe build/perf/WinShun.exe --cycles 4

The probe needs Qt6*.dll next to WinShun.exe (in build/perf, or restored
from build/perf/dist-qt-runtime); it creates and removes its own temporary
profile and does not touch the user's WinShun data.
"""

from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def median(rows, key):
    values = [float(r[key]) for r in rows if key in r and isinstance(r[key], (int, float))]
    return statistics.median(values) if values else None


def fmt(value, unit=""):
    return "n/a" if value is None else f"{value:.1f}{unit}"


def pct(base, cur):
    if base is None or cur is None or base == 0:
        return "n/a"
    return f"{(cur - base) / base * 100.0:+.1f}%"


class Checker:
    def __init__(self):
        self.failures = 0

    def check(self, ok, what):
        print(f"{'ok  ' if ok else 'FAIL'} {what}")
        if not ok:
            self.failures += 1
        return ok


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default=str(ROOT / "build" / "perf" / "WinShun.exe"))
    parser.add_argument("--baseline", default=str(ROOT / "build" / "perf" / "probe-idle-base" / "idle-open.json"))
    parser.add_argument("--out", default="")
    parser.add_argument("--cycles", type=int, default=4)
    parser.add_argument("--index", default="C:/Windows/System32")
    parser.add_argument("--query", default="report")
    args = parser.parse_args()

    exe = Path(args.exe)
    if not exe.is_file():
        print(f"FAIL WinShun.exe not found: {exe}")
        return 1
    if not (exe.parent / "Qt6Core.dll").is_file():
        print(f"FAIL Qt6Core.dll is not next to {exe}; restore build/perf/dist-qt-runtime first")
        return 1

    out = Path(args.out) if args.out else ROOT / "build" / "perf" / f"probe-idle-test-{time.strftime('%Y%m%d-%H%M%S')}"
    out.mkdir(parents=True, exist_ok=True)
    report_path = out / "idle-open.json"
    if report_path.exists():
        report_path.unlink()

    command = [
        str(exe), "--probe-runtime", str(out), "--idle-open-check", "--renderer", "d3d11",
        "--idle-open-index", args.index, "--idle-open-cycles", str(args.cycles),
        "--with-clipboard", "--idle-open-query", args.query,
    ]
    print("running:", " ".join(command))
    started = time.time()
    with open(out / "probe-stderr.log", "wb") as err, open(out / "probe-stdout.log", "wb") as std:
        done = subprocess.run(command, cwd=str(ROOT), stdout=std, stderr=err, timeout=1800)
    print(f"probe exit {done.returncode} in {time.time() - started:.1f} s; output {out}")

    check = Checker()
    check.check(done.returncode == 0, "probe exits 0")
    if not report_path.is_file():
        check.check(False, f"idle-open.json written ({report_path})")
        return 1
    report = json.loads(report_path.read_text(encoding="utf-8"))
    rows = report.get("openings", [])
    check.check(report.get("passed") is True, "report.passed is true")
    check.check(bool(rows) and all(r.get("came") for r in rows), "every opening came up")
    check.check(report.get("entries", 0) > 0, f"index has entries ({report.get('entries')})")

    launcher = [r for r in rows if r.get("window") == "launcher" and r.get("kind") == "idle"]
    clipboard = [r for r in rows if r.get("window") == "clipboard" and r.get("kind") == "idle"]
    check.check(len(launcher) >= args.cycles, f"launcher idle rows ({len(launcher)})")
    check.check(len(clipboard) >= args.cycles, f"clipboard idle rows ({len(clipboard)})")

    short = bool(report.get("short_of_memory"))
    print(f"memory: load {report.get('memory_load')}%, available {report.get('memory_available_gb')} GB, short_of_memory={short}, "
          f"kept_most_mb={report.get('kept_most_mb')}, pinned_mb={report.get('pinned_mb')}")

    # Private working set after the memory went back. Baseline before the
    # change: launcher 30.1-33.3 MB, clipboard 31.5-32.1 MB.
    if short:
        print("SKIP memory thresholds: Windows is short of memory, where heap pages are kept on purpose")
    else:
        for name, group in (("launcher", launcher), ("clipboard", clipboard)):
            private = median(group, "private_mb_before")
            working = median(group, "working_mb_before")
            check.check(private is not None and private <= 12.0, f"{name} idle private <= 12 MB (median {fmt(private, ' MB')})")
            print(f"     {name}: idle private median {fmt(private, ' MB')}, working median {fmt(working, ' MB')}")

        # Opening and searching must not get slower (noise allowed).
        call = median(launcher, "call_ms")
        seen = median(launcher, "seen_ms")
        search = median([r for r in launcher if "search_ms" in r], "search_ms")
        check.check(call is not None and call <= 30.0, f"launcher idle call <= 30 ms (median {fmt(call, ' ms')})")
        check.check(seen is not None and seen <= 60.0, f"launcher idle seen <= 60 ms (median {fmt(seen, ' ms')})")
        check.check(search is not None and search <= 60.0, f"launcher idle search <= 60 ms (median {fmt(search, ' ms')})")
        check.check(all(r.get("search_answered", True) for r in launcher), "every idle search was answered")
        clip_call = median(clipboard, "call_ms")
        check.check(clip_call is not None and clip_call <= 30.0, f"clipboard idle call <= 30 ms (median {fmt(clip_call, ' ms')})")

    baseline_path = Path(args.baseline)
    if baseline_path.is_file():
        base = json.loads(baseline_path.read_text(encoding="utf-8"))
        base_rows = base.get("openings", [])
        base_launcher = [r for r in base_rows if r.get("window") == "launcher" and r.get("kind") == "idle"]
        base_clipboard = [r for r in base_rows if r.get("window") == "clipboard" and r.get("kind") == "idle"]
        print(f"\nbaseline: {baseline_path}")
        print(f"{'metric':38} {'baseline':>12} {'now':>12} {'change':>10}")
        pairs = [
            ("launcher idle private (MB)", median(base_launcher, "private_mb_before"), median(launcher, "private_mb_before")),
            ("launcher idle working (MB)", median(base_launcher, "working_mb_before"), median(launcher, "working_mb_before")),
            ("launcher idle call (ms)", median(base_launcher, "call_ms"), median(launcher, "call_ms")),
            ("launcher idle seen (ms)", median(base_launcher, "seen_ms"), median(launcher, "seen_ms")),
            ("launcher idle search (ms)", median([r for r in base_launcher if "search_ms" in r], "search_ms"),
             median([r for r in launcher if "search_ms" in r], "search_ms")),
            ("clipboard idle private (MB)", median(base_clipboard, "private_mb_before"), median(clipboard, "private_mb_before")),
            ("clipboard idle call (ms)", median(base_clipboard, "call_ms"), median(clipboard, "call_ms")),
        ]
        for label, before, now in pairs:
            print(f"{label:38} {fmt(before):>12} {fmt(now):>12} {pct(before, now):>10}")
        if not short:
            base_priv = median(base_launcher, "private_mb_before")
            now_priv = median(launcher, "private_mb_before")
            if base_priv is not None and now_priv is not None and base_priv >= 20.0:
                check.check(now_priv <= base_priv * 0.5,
                            f"launcher idle private at most half the baseline ({fmt(base_priv)} -> {fmt(now_priv)} MB)")
            base_cpriv = median(base_clipboard, "private_mb_before")
            now_cpriv = median(clipboard, "private_mb_before")
            if base_cpriv is not None and now_cpriv is not None and base_cpriv >= 20.0:
                check.check(now_cpriv <= base_cpriv * 0.5,
                            f"clipboard idle private at most half the baseline ({fmt(base_cpriv)} -> {fmt(now_cpriv)} MB)")
            for key, label, slack in (("call_ms", "call", 10.0), ("seen_ms", "seen", 15.0), ("search_ms", "search", 10.0)):
                before = median([r for r in base_launcher if key in r], key)
                now = median([r for r in launcher if key in r], key)
                if before is not None and now is not None:
                    check.check(now <= before + slack, f"launcher idle {label} not slower than baseline (+{slack:.0f} ms allowed): "
                                                      f"{fmt(before)} -> {fmt(now)} ms")
    else:
        print(f"note: baseline not found at {baseline_path}; skipped the baseline comparison")

    print("\n" + ("ALL PASSED" if check.failures == 0 else f"{check.failures} FAILED"))
    return 0 if check.failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
