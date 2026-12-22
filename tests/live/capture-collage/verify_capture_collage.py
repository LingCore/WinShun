"""拼图 (GitHub #802) through the real App, plugin host and capture process,
on a private runtime profile beside the user's own Win顺.

The probe puts a plain window of its own on top, the pointer on it, presses
the capture key and Alt+D, and saves the 拼图 window's whole with Ctrl+S into
<out>/saved (a save folder chosen: no picker). Once more while it is open,
then after closing it. Nothing is written to the clipboard (checked). It sends
real keys and moves the pointer: run it while the computer is not in use.

The plugin runs only beside Qt's DLLs, so not from build/release: deploy with
`scripts/build.ps1 -DeployDir dist/<task>/WinShun -Probes` and pass
--exe dist/<task>/WinShun/WinShun.exe
--capture-dir dist/<task>/WinShun/library-plugins/winshun.capture
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True, help='WinShun.exe of a -Probes deployment')
    parser.add_argument('--capture-dir', type=Path, required=True, help='the folder with WinShunCapture.exe and its DLL')
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--english', action='store_true')
    parser.add_argument('--save-format', choices=('png', 'webp'), default='png', help='[Capture] SaveFormat, exact pixels only')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env['QT_FORCE_STDERR_LOGGING'] = '1'
    source = Path(__file__).resolve().parents[3] / 'src/capture-plugin/package'
    with tempfile.TemporaryDirectory(prefix='WinShun-collage-package-') as temporary:
        fixture = Path(temporary) / 'winshun.capture'
        shutil.copytree(source, fixture)
        for name in ('WinShunCapture.exe', 'WinShunCaptureApp.dll'):
            shutil.copy2(args.capture_dir / name, fixture / name)
        command = [str(args.exe.resolve()), '--probe-runtime', str(args.out.resolve()),
                   '--runtime-plugins', temporary, '--capture-collage-probe', '--save-format', args.save_format,
                   '--renderer', 'd3d11']
        if args.english:
            command.append('--english')
        with (args.out / 'process.log').open('w', encoding='utf-8') as log:
            result = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=180)
    report_path = args.out / 'capture-collage.json'
    if not report_path.exists():
        raise SystemExit(f'Probe failed (exit {result.returncode}); see {args.out}')
    report = json.loads(report_path.read_text(encoding='utf-8'))
    failed = [name for name, ok in report.get('capture_collage_checks', {}).items() if not ok]
    assert result.returncode == 0 and not failed, f'exit {result.returncode}, failed: {failed}; see {args.out}'
    assert report['warnings'] == 0, report['warnings']
    print(f"Passed {len(report['capture_collage_checks'])} checks; saved "
          f"{report['first_size']}, {report['second_size']}, {report['after_close_size']}.")


if __name__ == '__main__':
    main()
