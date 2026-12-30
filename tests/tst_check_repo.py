"""Each rule of tools/check_repo.py broken once, and the nearest thing that is fine.

    python tests/tst_check_repo.py
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import check_repo # noqa: E402

BROKEN = {
    "no-plans-or-archives": [
        {"docs/validation/release099/README.md": ""}, {"docs/plans/next.md": ""}, {"docs/architecture/search.md": ""},
        {"docs/design-tabs.md": ""}, {"src/app/PLAN.md": ""},
    ],
    "instructions-stay-small": [{"AGENTS.md": "x" * 20_000}],
    "release-notes-are-recent": [{"README.md": "", "docs/release-notes/v0.1.0.md": ""}],
    "links-resolve": [{"AGENTS.md": "[a](docs/gone.md)"}, {"AGENTS.md": "[a](docs/b.md#nowhere)", "docs/b.md": "# Here"}],
    "documents-are-reachable": [{"AGENTS.md": "", "tools/x/README.md": ""}],
    "code-names-existing-documents": [{"src/a.cpp": "// see docs/design-capture.md, 3\n"}],
    "files-stay-short": [{"src/app/New.cpp": "\n" * 4_501}, {"tests/tst_core.cpp": "\n" * 24_001}, {"tools/wsbench.cpp": "\n"}],
    "preview-switches-are-told": [{"src/app/probes/APreview.cpp": 'if (args.contains(u"--new-look"_s)) {'}],
    "listed-calls-only": [
        {"src/app/New.cpp": "m_hook = ::SetWindowsHookExW(WH_KEYBOARD_LL, &proc, module, 0);"},
        {"src/app/New.cpp": "::AttachThreadInput(a, b, TRUE);"},
        {"src/app/New.cpp": "QSettings settings(Settings::filePath(), QSettings::IniFormat);"},
        {"src/app/platform/KeyRouter.cpp": "// no hook any more"},
    ],
    "links-made-by-the-guarded-helper": [
        {"tests/tst_new.cpp": 'QProcess::execute("cmd /c mklink /J a C:\\\\");'},
        {"tests/tst_new.cpp": 'args << u"/c"_s << u"mklink"_s << u"/J"_s;'},
        {"tests/live/x.ps1": "New-Item -ItemType Junction -Path a -Target C:\\"},
    ],
    "probes-stay-out-of-the-product": [{"src/app/App.cpp": '#include "App.h"\n#include "probes/Preview.h"\n'}],
    "sources-are-listed": [{"CMakeLists.txt": "add_executable(a a.cpp)", "tests/tst_new.cpp": ""}],
    "qml-names-are-free": [{"src/app/Pad.h": "class Pad : public QObject {\n    Q_OBJECT\n    QML_ELEMENT\n", "src/app/qml/Pad.qml": ""}],
    "glyphs-and-text-are-not-scaled": [{"src/app/qml/A.qml": "Item {\n  Glyph {\n    iconName: \"x\"\n    scale: 1.2\n  }\n}"}],
    "lines-are-whole-device-pixels": [{"src/app/qml/A.qml": "Item {\n  Rectangle {\n    height: 1\n    color: Theme.divider\n  }\n}"}],
    "white-stands-on-the-deep-accent": [
        {"src/app/qml/A.qml": "Rectangle {\n  color: Theme.accent\n  Text { color: Theme.accentText }\n}"},
    ],
    "qml-lines-do-not-run-together": [{"src/app/qml/A.qml": "Item {\n  function f() {\n    const a = b\n    (c || d).run()\n  }\n}"}],
    "translated-text-has-no-backslash": [{"src/app/qml/A.qml": 'Text { text: qsTr("如 D:\\\\Work") }'}],
    "translations-are-finished": [{"src/app/i18n/a.ts": '<translation type="unfinished"></translation>'}],
    "colours-come-from-the-theme": [{"src/app/qml/A.qml": 'Rectangle { color: "#FF0000" }'}],
    "theme-names-exist": [{"src/app/qml/Theme.qml": "QtObject {\n  readonly property color text: look.text\n}", "src/x-plugin/qml/A.qml": "Item { width: Theme.checkSize }"}],
    "key-event-names-exist": [{"src/app/qml/A.qml": "Item { Keys.onPressed: event => go(event.nativeVirtualKey) }"}],
    "views-outlive-no-text": [{"src/app/A.cpp": "const std::wstring_view host = unc::host(path.toStdWString());"}, {"src/app/A.cpp": "std::string_view name(text.toUtf8());"}],
    "qml-processes-collect-at-once": [{"src/x-plugin/XMain.cpp": "QGuiApplication app(argc, argv); QQmlApplicationEngine engine;"}],
    "small-canvases-hold-no-graphics-device": [
        {"src/app/A.cpp": "const auto p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, f);\nd2d->CreateDCRenderTarget(&p, &t);"},
        {"src/app/A.cpp": "const auto p = D2D1::RenderTargetProperties();\nd2d->CreateDCRenderTarget(&p, &t);"},
    ],
    "cross-screen-window-size": [
        {"src/app/A.cpp": "popup->setScreen(screen);\n    popup->resize(size);\n    popup->setPosition(at);"},
    ],
    "begin-move-is-checked": [
        {"src/app/A.cpp": "void f() {\n    beginMoveRows(QModelIndex(), 0, 0, QModelIndex(), 2);\n    endMoveRows();\n}"},
        {"src/app/A.cpp": "void f() { model->beginMoveColumns(QModelIndex(), 0, 0, QModelIndex(), 2); }"},
    ],
}

FINE = {
    "cross-screen-window-size": {"src/app/A.cpp": "popup->setScreen(screen); popup->setGeometry(rect);\nother->setPosition(at);"},
    "no-plans-or-archives": {"docs/pitfalls/a.md": "", "docs/releasing.md": "", "src/planner/Plan.cpp": ""},
    "links-resolve": {"AGENTS.md": "[a](docs/b.md#乱码与编码) `[x](y)` [w](https://a.b/c)", "docs/b.md": "## 乱码与编码"},
    "code-names-existing-documents": {"tests/a.cpp": 'const auto p = u"docs/a/b.md"_s; // Arke: docs/integration.md'},
    "files-stay-short": {"src/app/New.cpp": "\n" * 4_000, "third_party/a/a.cpp": "\n" * 9_000},
    "preview-switches-are-told": {"src/app/probes/APreview.cpp": 'if (args.contains(u"--new-look"_s)) {', "tests/CMakeLists.txt": "winshun_app_test(tst_a 90 --preview-settings --new-look)"},
    "listed-calls-only": {"src/app/New.cpp": "// AttachThreadInput( is not used\n"},
    "links-made-by-the-guarded-helper": {"tests/tst_new.cpp": 'QVERIFY2(makeJunction(a, b), "mklink /J");'},
    "probes-stay-out-of-the-product": {"src/app/main.cpp": '#include "probes/Preview.h"\n', "src/app/probes/A.cpp": '#include "Preview.h"\n'},
    "sources-are-listed": {"CMakeLists.txt": "foreach(name IN ITEMS PadRow)", "src/x-plugin/qml/PadRow.qml": ""},
    "qml-names-are-free": {"src/app/Pad.h": "class Pad : public QObject {\n Q_OBJECT\n QML_ELEMENT\n", "src/x-plugin/qml/Pad.qml": ""},
    "glyphs-and-text-are-not-scaled": {"src/app/qml/A.qml": "Rectangle {\n  scale: 2\n  Text { text: \"scale: 2\" }\n}"},
    "lines-are-whole-device-pixels": {"src/app/qml/A.qml": "Item {\n  Item { width: 1; height: 8 }\n  Rectangle { height: 16 }\n}"},
    "white-stands-on-the-deep-accent": {"src/app/qml/A.qml": "Rectangle {\n  color: on ? Theme.accentFill : Theme.control\n  Text { color: Theme.accentText }\n}"},
    "qml-lines-do-not-run-together": {"src/app/qml/A.qml": "Item {\n  property var a: [\n    [1, 2],\n    [3, 4]\n  ]\n}"},
    "colours-come-from-the-theme": {"src/app/qml/themes/new/Look.qml": 'Item { property color a: "#112233" }'},
    "small-canvases-hold-no-graphics-device": {"src/app/A.cpp": "const auto p = D2D1::RenderTargetProperties(\n    D2D1_RENDER_TARGET_TYPE_SOFTWARE, f);\nd2d->CreateDCRenderTarget(&p, &t);",
                                               "src/app/B.cpp": "d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), w, &t);"},
    "theme-names-exist": {"src/app/qml/Theme.qml": "QtObject {\n  property list<real> sizes: []\n  function tok(name: string, fallback: var): var {}\n}",
                          "src/app/qml/A.qml": "Item {\n  width: Theme.tok(\"checkSize\", 18) + Theme.sizes[0]\n  // Theme.gone\n}"},
    "begin-move-is-checked": {"src/app/A.cpp": "void f() {\n    if (beginMoveRows(QModelIndex(), 0, 0, QModelIndex(), 2)) endMoveRows();\n    const bool ok = model->beginMoveColumns(QModelIndex(), 0, 0, QModelIndex(), 2);\n}"},
}


def found(name, files):
    return list(check_repo.RULES[name](check_repo.Repo(dict(files))))


class Rules(unittest.TestCase):
    def test_every_rule_is_broken_here(self):
        self.assertEqual(set(BROKEN), set(check_repo.RULES))

    def test_broken(self):
        for name, cases in BROKEN.items():
            for files in cases:
                with self.subTest(name, files=list(files)):
                    self.assertTrue(found(name, files))

    def test_fine(self):
        for name, files in FINE.items():
            with self.subTest(name):
                self.assertEqual(found(name, files), [])


if __name__ == "__main__":
    unittest.main()
