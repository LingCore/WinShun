"""Capture archive and design previews from the screenshot project's demo files."""
import argparse
from pathlib import Path
import sys
from zipfile import ZIP_DEFLATED, ZipFile

sys.dont_write_bytecode = True
import poster_pipeline as pp

DEMO = Path(__file__).resolve().parent / "demo"


def capture(build: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=False)
    archive = work / "年度报告资料.zip"
    with ZipFile(archive, "x", ZIP_DEFLATED) as package:
        for name in ("会议纪要/销售周报 第 38 周.txt", "合同/服务合同 范本.txt", "发给客户/报价单 v2.md",
                     "2025 年度报告.pdf", "年度报告 封面.png", "年度报告 提纲.md", "年度报告 数据附录.xlsx",
                     "年度报告 致辞.docx", "董事会汇报 讲稿.txt", "年度报告 定稿 v3.pptx"):
            package.write(DEMO / name, name)
    # A preview-only fixture like ArchivePreviewProbe's, with the demo cover as its embedded canvas.
    drawing = work / "年度报告封面.cdr"
    with ZipFile(drawing, "x", ZIP_DEFLATED) as package:
        package.write(DEMO / "年度报告 封面.png", "previews/thumbnail.png")
    manifest = build / "generated/winshun.design.json"
    pp.capture_previews(build / "WinShun.exe", work / "app", [
        ("archive", "--preview-results", ["--archive-preview", "--file", str(archive), "--width", "628"]),
        ("design", "--preview-results", ["--design-preview", str(manifest), "--file", str(drawing), "--width", "736"]),
    ])


def export(work: Path) -> None:
    rows = (
        ("archive-preview", "archive/archive-sample.png", "压缩包里，[点开就能看]", "空格打开清单，点选图片、PDF、文本或代码"),
        ("archive-pdf", "archive/archive-sample-pdf.png", "不用解压，[直接翻阅 PDF]", "按页查看，点「返回清单」继续找文件"),
        ("design-preview", "design/design-real.png", "按空格，[预览 CDR 画布]", "设计文件预览增强插件 · 放大查看文件自带的画布图"),
    )
    pp.export_posters(work, {key: ("L-" + key, "app/" + path, 0) for key, path, _, _ in rows},
                      tuple((key, "L-" + key, title, subtitle) for key, _, title, subtitle in rows))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.export_only:
        export(args.work.resolve())
    else:
        capture(args.build.resolve(), args.work.resolve())
