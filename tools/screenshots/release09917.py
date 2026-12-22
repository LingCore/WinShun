r"""Capture the 0.99.17 windows and export the posters this release adds.

New: PDFs drawn page by page (#813), the two-step codes plugin (#812),
watermarks (#805) and the real blur (#814). All off the screen at 2x, the editing window at 1.5x (--renderer d3d11,
QT_FONT_DPI=96, isolated TEMP) with the previews' own made-up files; the plugin's window is
the production host window with the made-up accounts below.

Usage (--pdf-preview wants a desktop of its own):
  build\release\testscope.exe run 400 <desktop name> <log> -- python tools/screenshots/release09917.py --exe build/release/WinShun.exe --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09917-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
import json
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "pdf-preview": ("L-pdf-preview", "app/pdf/pdf-contract.png", 1760),
    "two-step-codes": ("L-two-step-codes", "app/otp/window.png", 0),
    "watermark": ("L-watermark", "capture/watermark/edit-watermark.png", 0),
    "blur": ("L-blur", "capture/blur/edit-blur.png", 0),
}

POSTERS = (
    ("pdf-preview", "L-pdf-preview", "按空格，[PDF 原样显示]", "不用另装阅读器，滚轮翻页，Ctrl 加滚轮缩放"),
    ("two-step-codes", "L-two-step-codes", "登录要的[两步验证码]", "输入 otp 加网站名，回车就复制，密钥加密存在本机"),
    ("watermark", "L-watermark", "截图[铺满水印]", "写上字就斜着铺满，颜色、透明度、间距都能调"),
    ("blur", "L-blur", "打码，[真的糊开了]", "看得出颜色和形状，认不出字，强度可以拖动"),
)

ACCOUNTS = (
    ("Dropbox", "carol@example.com"), ("GitHub", "alice@example.com"), ("GitLab", "bob@example.com"),
    ("Google", "home@example.com"), ("Microsoft", "work@example.com"),
)


def otp_window() -> dict:
    """The window src/otp-plugin/main.cpp asks for, with made-up accounts."""
    def button(name, text, icon):
        return {"type": "button", "id": name, "text": text, "icon": icon, "variant": "secondary"}

    actions = [{"id": "rename", "icon": "ph:pencil-simple", "tooltip": "改名"}, {"id": "delete", "icon": "ph:trash", "tooltip": "删除"}]
    return {
        "id": "main", "title": "两步验证码", "icon": "ph:password", "width": 560, "height": 540, "minWidth": 460, "minHeight": 520,
        "scrollable": False,
        "toolbar": [button("add", "添加", "ph:plus"), button("import", "从文件导入…", "ph:download-simple"), button("export", "导出…", "ph:export")],
        "body": [
            {"type": "list", "id": "accounts", "fill": True, "searchable": True, "searchPlaceholder": "搜索账号",
             "items": [{"id": str(i), "title": site, "subtitle": who, "actions": actions} for i, (site, who) in enumerate(ACCOUNTS)]},
        ],
        "footer": {"text": f"{len(ACCOUNTS)} 个账号 · 换电脑或重装系统前先导出"},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, help="path to the build's WinShun.exe (with --capture-only)")
    parser.add_argument("--capture", type=Path, help="path to WinShunCapture.exe (with --capture-only)")
    parser.add_argument("--app-dir", type=Path, help="folder with Qt DLLs and qml/ for WinShunCapture (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.exe and args.capture and args.app_dir):
            parser.error("--capture-only needs --exe, --capture and --app-dir")
        with tempfile.TemporaryDirectory() as folder:
            spec = Path(folder) / "otp.json"
            spec.write_text(json.dumps(otp_window(), ensure_ascii=False), encoding="utf-8")
            poster_pipeline.capture_previews(args.exe, args.work / "app", (
                ("pdf", "--preview-results", ["--pdf-preview"]),
                ("otp", "--preview-plugin-ui", ["--spec", str(spec)]),
            ))
        app = ["--edit-window", "--app-dir", str(args.app_dir.resolve())]
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("watermark", "--preview-capture-tools", ["--watermark", "--tool", "text", *app]),
            ("blur", "--preview-capture-tools", ["--blur", "--tool", "redact", *app]),
        ), scale="1.5", accepted_codes=(1, 2),  # at 2x the made-up picture, shown pixel for pixel, is lost in the window
            known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING, "which has Qt::WindowDoesNotAcceptFocus set"))
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
