"""WinShun 0.99.41. Render isolated production previews, then export the approved crops."""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline as pp


def capture(exe: Path, work: Path) -> None:
    pp.capture_previews(exe, work / "app", [
        ("buttons", "--preview-settings", ["--row-action-drag"]),
        ("latin", "--preview-results", ["--latin-names"]),
        ("numbers", "--preview-results", ["--numbered-names"]),
        ("kana", "--preview-results", ["--kana-names"]),
        ("chinese", "--preview-results", ["--chinese-names"]),
        ("clipboard", "--preview-results", ["--clipboard-hold-pick"]),
        ("free.png", "--preview-plugins", ["--free"]),
        ("paid.png", "--preview-plugins", ["--paid-dialog"]),
        ("keys", "--preview-results", ["--search-navigation", "--menu-keys-only"]),
    ])
    pp.capture_previews(exe, work / "results", [
        ("settings", "--preview-settings", ["--page", "4", "--width", "980"]),
    ])
    pp.capture_previews(exe, work / "detail", [
        ("location", "--preview-settings", ["--reveal-recorder"]),
        ("variants", "--preview-settings", ["--chinese-names"]),
    ], scale="3")


def export(work: Path) -> None:
    # Crop between complete rows. Exclude the developer paths below the gallery.
    rows = (
        ("name-latin", "app/latin/always.png", (0, 0, 1280, 720),
         "搜外文，[重音可以省]", "输入 cafe 找到 Café，输入 strasse 找到 Straße"),
        ("name-numbers", "app/numbers/always.png", (0, 0, 1280, 720),
         "搜圈号，[直接打数字]", "圈号按整个序号匹配，搜 1 不会带出圈号 10"),
        ("name-kana", "app/kana/always.png", (0, 0, 1280, 840),
         "日语假名，[三种写法互搜]", "平假名、片假名和半角片假名都能找到，浊音仍有区别"),
        ("name-chinese", "detail/variants/on.png", (771, 533, 2193, 947),
         "搜名字，[简繁体互认]", "在结果列表里开启，输入「图书馆」也能找到「圖書館」"),
        ("row-buttons", "results/settings/search-结果行按钮.png", None,
         "结果行按钮，[自己选自己排]", "点一下加上重命名和属性，拖动按钮调整顺序"),
        ("location-key", "detail/location/reveal.png", (771, 621, 2193, 1197),
         "打开所在位置，[多一个按键]", "录入 Ctrl+G，单手就能定位文件，Ctrl+Enter 仍可用"),
        ("clipboard-quick-paste", "app/clipboard/clipboard-quick-paste.png", None,
         "剪贴板，[按数字快贴]", "隐藏搜索框后，单按 1–9 粘贴对应条目，小键盘也能用"),
        ("plugin-free-filter", "app/free.png", (32, 1996, 1768, 2806),
         "插件库，[只看免费]", "有插件提供付费功能时，点一下筛出免费插件"),
        ("plugin-pricing", "app/paid.png", (342, 2264, 1458, 3046),
         "安装之前，[看清收费方式]", "社区插件示例：参考价、试用期和源码审核状态"),
    )
    sources = {}
    posters = []
    for key, path, box, title, subtitle in rows:
        if box:
            with Image.open(work / path) as im:
                path = key + ".png"
                im.crop(box).save(work / path)
        sources[key] = ("L-" + key, path, 0)
        posters.append((key, "L-" + key, title, subtitle))
    pp.export_posters(work, sources, tuple(posters))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--exe", type=Path, default=Path("build/release/WinShun.exe"))
    parser.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.export_only:
        export(args.work.resolve())
    else:
        capture(args.exe, args.work.resolve())
