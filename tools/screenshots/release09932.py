"""WinShun 0.99.32: read-only hexadecimal preview for binary files (.bin, .rom, .fw, etc.)."""
import argparse
import hashlib
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline


def capture(build: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
    exe = build / "WinShun.exe"
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        print(exe, hashlib.sha256(exe.read_bytes()).hexdigest(), file=log)

    poster_pipeline.capture_previews(
        exe,
        work / "app",
        (
            ("hex", "--preview-results", ["--hex-preview"]),
        ),
        accepted_codes=(0, 2),
        known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING, "propagateSizeHints"),
    )


def export(work: Path) -> None:
    rows = (
        ("hex-preview", "app/hex/hex-firmware.png", "二进制文件[十六进制预览]", "按空格或 Alt+P 只读查看 .bin 等文件前 256 KB，不锁文件句柄"),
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
