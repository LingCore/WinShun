"""Repository rules that a script can hold, so that no document has to.

    python tools/check_repo.py            # the checkout this file is in
    python tools/check_repo.py --list     # the rules, a line each

Reads the tracked and the new, unignored files; needs no build and nothing
but Python. Also `ctest -R ^check_repo$`, scripts/release.ps1 and the
GitHub workflow. Every rule says in its message what to do instead. A rule
that has exceptions lists them here with the reason; an exception that no
longer applies is an error too, so the lists stay true. tests/tst_check_repo.py
breaks each rule once.
"""
from __future__ import annotations

import posixpath
import re
import subprocess
import sys
from pathlib import Path

# --- What may live in docs/ -------------------------------------------------

# Plans, design drafts, validation records and PR pictures go into the issue,
# the commit message or the release; git history is the archive.
DOCS_FOLDERS = {"images", "pitfalls", "release-notes"}
DOCS_FILES = {
    "dialog-compatibility.md", "features.en.md", "pitfalls.md", "plugins.en.md", "plugins.md",
    "releasing.md", "shunsync-protocol.md", "shunsync-test-vectors.json", "使用说明.md", "截图.md",
}
ARCHIVE_NAMES = re.compile(r"^(plans?|archives?|validation|rfcs?|worklogs?|scratch)$", re.I)
PLAN_FILES = re.compile(r"^(plan|todo|progress|handoff|notes|roadmap|design-.*)\.mdx?$", re.I)

# AGENTS.md is in every session's context: what it grows by, everyone pays.
MAX_BYTES = {"AGENTS.md": 6_500, "docs/pitfalls.md": 5_000, "skills/winshun-dev/SKILL.md": 6_000}

# --- Calls with a short list of places --------------------------------------

API_USERS = {
    "WH_KEYBOARD_LL": (
        r"SetWindowsHookExW?\(\s*WH_KEYBOARD_LL",
        "a low-level keyboard hook slows every key of the PC and goes silent beside Raw Input; "
        "double taps come from KeyListener (docs/pitfalls/input-dialogs-and-explorer.md)",
        {
            "src/app/platform/HoldWatch.cpp": "while a shortcut is held",
            "src/app/platform/KeyRouter.cpp": "while the clipboard window shows without the focus",
            "src/app/platform/CopilotKey.cpp": "only for the launcher when Windows holds the dedicated key",
            "src/app/platform/NumberKeys.cpp": "while the number keys are taken",
            "src/app/platform/ShortcutCapture.cpp": "while a shortcut is recorded",
            "src/app/platform/TypeToSearch.cpp": "while Explorer is in front",
            "src/break-plugin/Ui.cpp": "during a strict break",
            "src/capture/KeyStream.cpp": "while a recording shows keys",
            "src/expander-plugin/Engine.cpp": "the plugin's purpose",
            "src/gestures-plugin/Engine.cpp": "on demand while a trigger button is held with key-chord rules",
            "src/service/InputListener.cpp": "plain keys over an administrator's window",
            "src/window-find-plugin/FocusWatch.cpp": "while a list control has focus",
        },
    ),
    "AttachThreadInput": (
        r"::AttachThreadInput\(",
        "it joins two programs' input queues, and a hung one hangs both; use win::bringToFront",
        {
            "src/app/probes/PastePlainProbe.cpp": "a probe, on its own windows",
            "src/app/probes/SettingsMotionProbe.cpp": "a probe, on its own windows",
            "src/explorer-tabs-plugin/Engine.cpp": "asks IsHungAppWindow first",
        },
    ),
    "DWMWA_TRANSITIONS_FORCEDISABLED": (
        r"DwmSetWindowAttribute\([^;]*DWMWA_TRANSITIONS_FORCEDISABLED",
        "it also takes a standard window's maximize and minimize animation away; use win:: in WindowEffects",
        {
            "src/app/platform/SelectionMark.cpp": "a bare overlay",
            "src/app/platform/WindowEffects.cpp": "the one place that decides it",
            "src/topmost-plugin/Border.cpp": "a bare overlay",
            "src/window-find-plugin/HighlightMark.cpp": "a bare overlay",
        },
    ),
    "WDA_EXCLUDEFROMCAPTURE": (
        r"\?\s*WDA_EXCLUDEFROMCAPTURE|SetWindowDisplayAffinity\([^;]*WDA_EXCLUDEFROMCAPTURE",
        "Win顺's windows can be captured like any other; only a recording's own controls are left out (CaptureExclusion.h)",
        {"src/capture/CaptureExclusion.h": "the recording's own controls"},
    ),
    "QSettings on an ini": (
        r"QSettings\s+\w+\([^;]*QSettings::IniFormat|QSettings\s+\w+\(QSettings::IniFormat",
        "QSettings waits up to 30 s for the file's lock, on the GUI thread that is a hang; write through ini::Store (platform/IniStore.h)",
        {
            "src/app/BackupFiles.cpp": "a backup's files, before the settings are read or on a worker",
            "src/app/MovedPlugins.cpp": "once, at the start",
            "src/app/PluginUpdates.cpp": "the staging, on its worker",
            "src/app/probes/PreviewRuntime.cpp": "on a throwaway profile",
            "src/app/Settings.cpp": "reads, and the one migration at the start",
            "src/app/SettingsSyncFiles.cpp": "reads the file to sync",
            "src/app/platform/IniStore.cpp": "the writer itself",
        },
    ),
}
API_SCOPE = {"QSettings on an ini": "src/app/"}

# Links are followed by a recursive delete, which then empties what they
# point at. makeJunction() refuses a target that is not the test's own.
LINK_MAKERS = re.compile(r"cmd(\.exe)?\W{1,6}/c\s+mklink|\"mklink\"|FSCTL_SET_REPARSE_POINT|CreateSymbolicLink[AW]?\(|-ItemType\s+(Junction|SymbolicLink)", re.I)
LINK_FILES = {
    "tests/TestJunction.h": "the guarded helper",
    "tests/tst_core.cpp": "relative and share symbolic links, which a junction cannot be",
}

# Colours belong to Theme.qml and the styles' Look.qml. These draw a picture
# of their own or show content whose colours are data.
COLOUR_FILES = {
    "src/app/qml/Theme.qml": "the tokens",
    "src/app/qml/DonateButton.qml": "a pixel drawing",
    "src/app/qml/DonateCard.qml": "a pixel drawing",
    "src/app/qml/DonateDialog.qml": "a pixel drawing",
    "src/app/qml/HealthPage.qml": "the chart's series",
    "src/app/qml/PdfPreview.qml": "the paper a document is shown on",
    "src/app/qml/PreviewBody.qml": "the paper a document is shown on",
    "src/app/qml/ThemeCard.qml": "pictures of the other themes",
    "src/capture-plugin/qml/AnnotateObjects.qml": "marks over any picture",
    "src/capture-plugin/qml/AnnotateStylePanel.qml": "marks over any picture",
    "src/devtools-plugin/qml/JsonRow.qml": "syntax colours",
}


class Repo:
    """The files by path; a dict in the tests, the checkout otherwise."""

    def __init__(self, files: dict[str, str | None], root: Path | None = None):
        self._text, self.root = files, root
        self.files = sorted(files)
        self.folders = {posixpath.dirname(f) for f in files}

    @classmethod
    def checkout(cls, root: Path) -> "Repo":
        if (root / ".git").exists():
            names = subprocess.run(
                ["git", "-C", str(root), "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                capture_output=True, check=True).stdout.decode("utf-8").split("\0")
        else: # sources unpacked from an archive
            names = [p.relative_to(root).as_posix() for p in root.rglob("*") if not {"build", "dist"} & set(p.relative_to(root).parts[:1])]
        return cls({f: None for f in names if f and (root / f).is_file()}, root)

    def text(self, path: str) -> str:
        if self._text[path] is None:
            self._text[path] = (self.root / path).read_text(encoding="utf-8-sig", errors="replace")
        return self._text[path]

    def size(self, path: str) -> int:
        return (self.root / path).stat().st_size if self.root else len(self.text(path).encode())

    def under(self, prefix: str, *suffixes: str):
        return [f for f in self.files if f.startswith(prefix) and f.endswith(suffixes)]

    def has(self, path: str) -> bool:
        path = path.rstrip("/")
        return path in self._text or any(d == path or d.startswith(path + "/") for d in self.folders)


RULES = {}


def rule(function):
    RULES[function.__name__.replace("_", "-")] = function
    return function


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def without_comments(text: str) -> str:
    """C++ or QML with // and /* */ blanked, lines and strings as they were."""
    def blank(m):
        return m[0] if m[0][0] in "\"'" else re.sub(r"[^\n]", " ", m[0])
    return re.sub(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', blank, text, flags=re.S)


# --- Documents --------------------------------------------------------------

@rule
def no_plans_or_archives(repo):
    """docs/ holds the listed files only; no plan, archive or validation folder anywhere"""
    for f in repo.files:
        if f.startswith(("third_party/", "tools/screenshots/demo/", "tests/fixtures/")):
            continue
        parts = f.split("/")
        archive = next((p for p in parts[:-1] if ARCHIVE_NAMES.match(p)), None)
        if archive or PLAN_FILES.match(parts[-1]):
            yield f, 1, "plans, validation records and pictures of a change go into the issue or the commit message, not into the tree"
        elif parts[0] == "docs" and (parts[1] not in DOCS_FOLDERS if len(parts) > 2 else parts[1] not in DOCS_FILES):
            yield f, 1, "not a document this project keeps (DOCS_FILES in tools/check_repo.py): how a feature works is the code's and its tests' to say"


@rule
def instructions_stay_small(repo):
    """AGENTS.md and the routers stay under their size"""
    for f, most in MAX_BYTES.items():
        if f in repo.files and repo.size(f) > most:
            yield f, 1, f"{repo.size(f)} bytes, at most {most}: make the rule a check here, or put the trap into docs/pitfalls/<area>.md"


@rule
def release_notes_are_recent(repo):
    """docs/release-notes holds the versions README.md links; older ones are on GitHub Releases"""
    if "README.md" not in repo.files:
        return
    for f in repo.under("docs/release-notes/", ".md"):
        if f not in repo.text("README.md"):
            yield f, 1, "README.md does not link it: an older version's notes are on GitHub Releases, delete the file"


def anchors(text: str) -> set[str]:
    found = set()
    for heading in re.findall(r"^#{1,6}\s+(.+?)\s*$", re.sub(r"^```.*?^```", "", text, flags=re.S | re.M), re.M):
        heading = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", heading).lower()
        slug = re.sub(r"[^\w\- ]", "", heading).replace(" ", "-")
        base, n = slug, 0
        while slug in found:
            n += 1
            slug = f"{base}-{n}"
        found.add(slug)
    return found | set(re.findall(r'<a (?:id|name)="([^"]+)"', text))


def links(text: str):
    blanked = re.sub(r"^```.*?^```", lambda m: re.sub(r"[^\n]", " ", m[0]), text, flags=re.S | re.M)
    blanked = re.sub(r"`[^`\n]*`", lambda m: " " * len(m[0]), blanked)
    for m in re.finditer(r"\]\(<?([^)>\s]+)>?(?:\s+\"[^\"]*\")?\)|(?:src|href)=\"([^\"]+)\"", blanked):
        target = m[1] or m[2]
        if not re.match(r"[a-z][a-z0-9+.-]*:|//", target, re.I):
            yield line_of(text, m.start()), target


def own_documents(repo):
    return [f for f in repo.under("", ".md") if not f.startswith(("third_party/", "tools/screenshots/demo/", "docs/release-notes/"))]


@rule
def links_resolve(repo):
    """relative links and their #anchors in markdown lead somewhere"""
    for f in own_documents(repo):
        for line, target in links(repo.text(f)):
            path, _, anchor = target.partition("#")
            full = posixpath.normpath(posixpath.join(posixpath.dirname(f), path)) if path else f
            if full.startswith("..") or f.startswith("src/") and "/package/" in f:
                continue # a plugin's README is read in its package, not here
            if not repo.has(full):
                yield f, line, f"{target}: no such file"
            elif anchor and full.endswith(".md") and anchor.lower() not in anchors(repo.text(full)):
                yield f, line, f"{target}: no such heading"


@rule
def documents_are_reachable(repo):
    """every document is linked, directly or through another, from AGENTS.md or README.md"""
    seen, todo = set(), [f for f in ("AGENTS.md", "README.md") if f in repo.files]
    while todo:
        f = todo.pop()
        if f in seen:
            continue
        seen.add(f)
        for _, target in links(repo.text(f)):
            full = posixpath.normpath(posixpath.join(posixpath.dirname(f), target.partition("#")[0]))
            if full.endswith(".md") and full in repo.files:
                todo.append(full)
    for f in own_documents(repo):
        if f not in seen and "/package/" not in f and not f.startswith(("plugins/", "skills/")) and not f.startswith("docs/release-notes/"):
            yield f, 1, "nothing leads here from AGENTS.md or README.md: link it with the words someone would look for, or delete it"


DOC_PATH = re.compile(r"(?<![\w/\\.])docs[/\\](?:[\w\-]+[/\\])*[\w\-]+\.(?:md|json|jpg|png)|docs[/\\](?:validation|architecture|plans?|design-[\w\-]*)", re.A)
# Documents of other projects that the code follows.
FOREIGN_DOCUMENTS = {"docs/integration.md": "Arke's", "docs/gguf.md": "ggml's"}


@rule
def code_names_existing_documents(repo):
    """a docs/… path in a comment, a script or a skill exists"""
    for f in repo.files:
        if f.startswith(("third_party/", "docs/")) or not f.endswith((".cpp", ".h", ".qml", ".ps1", ".py", ".iss", ".cmake", "CMakeLists.txt", "SKILL.md", ".rc")):
            continue
        if f in ("tools/check_repo.py", "tests/tst_check_repo.py"):
            continue
        text = repo.text(f)
        for m in DOC_PATH.finditer(text):
            start = text.rfind("\n", 0, m.start()) + 1
            if re.search(r"(//|^\s*(#|\*|;|/\*)|docs/images)", text[start:m.end()]) is None and not f.endswith((".md", ".ps1")):
                continue # a path in a string: test data
            path = m[0].replace("\\", "/")
            if path not in FOREIGN_DOCUMENTS and not repo.has(path):
                yield f, line_of(text, m.start()), f"{m[0]} is gone: say it in the comment itself"


# --- Code -------------------------------------------------------------------

# A file longer than this is past what one sitting, a person's or an AI's, can hold. What an older file is made of can
# be split by responsibility as App*.cpp, Launcher*.cpp and probes/Preview*.cpp are: definitions moved, nothing rewritten.
MOST_LINES = 4_500
LONG_FILES = {
    "src/app/SettingsEditor.cpp": 5_900,
    "src/app/qml/SettingsWindow.qml": 10_500, # its pages use each other's ids
    "tests/tst_core.cpp": 24_000, # one QtTest class
    "tests/tst_plugin.cpp": 8_500, # one QtTest class
    "tools/wsbench.cpp": 6_400,
}


@rule
def files_stay_short(repo):
    """no source file of ours grows past 4,500 lines (the few that are longer do not grow)"""
    for f in repo.files:
        if f.startswith(("third_party/", "tools/data/")) or not f.endswith((".cpp", ".h", ".qml", ".py", ".ps1", "CMakeLists.txt")) or f.endswith(".generated.h"):
            continue
        most = LONG_FILES.get(f, MOST_LINES)
        lines = repo.text(f).count("\n")
        if lines > most:
            yield f, 1, f"{lines} lines, at most {most}: move a part with a responsibility of its own into a file of its own"
        elif f in LONG_FILES and lines <= MOST_LINES:
            yield "tools/check_repo.py", 1, f"{f} has {lines} lines now, take it off LONG_FILES"


SWITCH = re.compile(r'(?:contains|indexOf|option|number|valueAfter|valuesAfter|argAfter)\((?:[^()"]*,\s*)?u?"(--[a-z][a-z0-9-]*[a-z0-9])"')


@rule
def preview_switches_are_told(repo):
    """a switch of a preview or probe is explained in a comment, or named by the test, script or document using it"""
    asked = {}
    for f in repo.under("src/", ".cpp"):
        if "/probes/" in f or re.search(r"-plugin/.*(Preview|Main)\.cpp$", f):
            for m in SWITCH.finditer(repo.text(f)):
                asked.setdefault(m[1], (f, line_of(repo.text(f), m.start())))
    if not asked:
        return
    told = set()
    for f in repo.files:
        if f.startswith("third_party/") or not f.endswith((".cpp", ".h", ".md", ".py", ".ps1", "CMakeLists.txt")):
            continue
        told |= set(re.findall(r'(?<!")--[a-z][a-z0-9-]*[a-z0-9]', repo.text(f)))
    for switch, (f, line) in asked.items():
        if switch not in told:
            yield f, line, f"{switch}: say in Preview.h (or beside it) what it shows; one that nobody runs is deleted once its change is in"


@rule
def listed_calls_only(repo):
    """keyboard hooks, AttachThreadInput, capture exclusion … only where they are listed, with a reason"""
    for name, (pattern, instead, allowed) in API_USERS.items():
        used = set()
        for f in repo.under(API_SCOPE.get(name, "src/"), ".cpp", ".h"):
            code = without_comments(repo.text(f))
            for m in re.finditer(pattern, code):
                used.add(f)
                if f not in allowed:
                    yield f, line_of(code, m.start()), f"{name}: {instead}"
        for f in allowed:
            if f in repo.files and f not in used:
                yield "tools/check_repo.py", 1, f"{name}: {f} no longer uses it, take it off the list"


@rule
def links_made_by_the_guarded_helper(repo):
    """tests make directory links with makeJunction() (tests/TestJunction.h) only"""
    for f in repo.under("tests/", ".cpp", ".h", ".ps1", ".py") + repo.under("tools/", ".ps1", ".py", ".cpp"):
        if f in LINK_FILES or f in ("tools/check_repo.py", "tests/tst_check_repo.py"):
            continue
        text = without_comments(repo.text(f)) if f.endswith((".cpp", ".h")) else repo.text(f)
        for m in LINK_MAKERS.finditer(text):
            yield f, line_of(text, m.start()), "a link to anything but the test's own data gets that emptied by the clean-up: use makeJunction() of tests/TestJunction.h"


@rule
def probes_stay_out_of_the_product(repo):
    """src/app/probes is included by itself, main.cpp and NoProbes.cpp: the program users get is linked without it"""
    for f in repo.under("src/", ".cpp", ".h"):
        if f.startswith("src/app/probes/") or f in ("src/app/main.cpp", "src/app/NoProbes.cpp"):
            continue
        for m in re.finditer(r'^\s*#include "(?:\.\./)*probes/', repo.text(f), re.M):
            yield f, line_of(repo.text(f), m.end()), "product code uses a probe: the program users get does not link with it"


@rule
def sources_are_listed(repo):
    """every .cpp, .qml and test is named in a CMakeLists.txt (nothing but the themes is globbed)"""
    cmake = "\n".join(repo.text(f) for f in repo.files if f.endswith(("CMakeLists.txt", ".cmake")))
    if not cmake:
        return
    for f in repo.under("src/", ".cpp", ".qml") + repo.under("tests/", ".cpp"):
        if f.startswith(("src/app/qml/themes/", "tests/live/", "src/plugins-sdk/")):
            continue
        if not re.search(rf"\b{re.escape(posixpath.basename(f)[:-4])}\b", cmake): # a foreach() lists them without .qml
            yield f, 1, "in no CMakeLists.txt: it is not built, and nothing says so"


@rule
def qml_names_are_free(repo):
    """a .qml file is not named as a C++ QML_ELEMENT class of its module: the class would be taken for it"""
    module = lambda f: "/".join(f.split("/")[:2])
    classes = {}
    for f in repo.under("src/", ".h"):
        text = repo.text(f)
        for m in re.finditer(r"class\s+(?:\w+_EXPORT\s+)?(\w+)[^;{]*\{\s*Q_OBJECT\s+QML_(?:ELEMENT|NAMED_ELEMENT\((\w+)\))", text):
            classes[module(f), m[2] or m[1]] = f
    for f in repo.under("src/", ".qml"):
        name = module(f), posixpath.basename(f)[:-4]
        if name in classes:
            yield f, 1, f"{classes[name]} has a QML type of this name already"


def qml_blocks(code: str):
    """(type, own text) of every object; what is in its children is blanked."""
    stack = []
    for m in re.finditer(r'"(?:\\.|[^"\\\n])*"|([A-Za-z_][\w.]*)?\s*(\{)|(\})', code):
        if m[2]:
            stack.append([m[1] or "", m.end(), []])
        elif m[3] and stack:
            kind, start, children = stack.pop()
            if stack:
                stack[-1][2].append((start, m.start()))
            if kind[:1].isupper():
                own, at = "", start
                for a, b in children:
                    own += code[at:a] + re.sub(r"[^\n]", " ", code[a:b])
                    at = b
                yield kind, start, own + code[at:m.start()]


@rule
def glyphs_and_text_are_not_scaled(repo):
    """no `scale` on Glyph or Text: it resamples the drawn letters (Glyph has inkScale)"""
    for f in repo.under("src/", ".qml"):
        code = without_comments(repo.text(f))
        if "scale" not in code:
            continue
        for kind, start, own in qml_blocks(code):
            m = kind in ("Glyph", "Text", "Label") and re.search(r"^\s*scale\s*:(?!.*\binkScale\b)", own, re.M)
            if m:
                yield f, line_of(code, start + m.end()), f"scale on a {kind} blurs it: Glyph.inkScale, or animate opacity or position"


@rule
def lines_are_whole_device_pixels(repo):
    """a line drawn as a Rectangle is Theme.edge(dpr) thick, not 1"""
    for f in repo.under("src/", ".qml"):
        code = without_comments(repo.text(f))
        for kind, start, own in qml_blocks(code):
            m = kind == "Rectangle" and re.search(r"(?:^|;)[ \t]*(?:height|width)[ \t]*:[ \t]*1[ \t]*(?=$|[;\n])", own, re.M)
            if m:
                yield f, line_of(code, start + m.start() + 1), "1 is one or two device pixels at 150 %, by where the line lies: use Theme.edge(dpr)"


@rule
def white_stands_on_the_deep_accent(repo):
    """Theme.accentText lies on accentFill or dangerFill, never on accent or danger (light in the dark themes)"""
    for f in repo.under("src/", ".qml"):
        code = without_comments(repo.text(f))
        if "Theme.accentText" not in code:
            continue
        for kind, start, own in qml_blocks(code):
            m = kind == "Rectangle" and re.search(r"^[ \t]*color[ \t]*:.*\bTheme\.(accent|danger)\b", own, re.M)
            if m and "Theme.accentText" in code[start:start + len(own)]:
                yield f, line_of(code, start + m.end()), f"white on Theme.{m[1]} is 2.9:1 in the dark themes: fill with Theme.{m[1]}Fill"


@rule
def qml_lines_do_not_run_together(repo):
    """a QML/JS statement does not begin with ( [ or ` after a line JavaScript would continue"""
    for f in repo.under("src/", ".qml", ".js"):
        before, depth = "", 0
        for n, line in enumerate(without_comments(repo.text(f)).split("\n"), 1):
            s = line.strip()
            if depth == 0 and s[:1] in ("(", "[", "`") and re.search(r"[\w)\]\"']$", before):
                yield f, n, "JavaScript reads this as a call or an index of the line above: put the value in a const first"
            if s:
                bare = re.sub(r'"(?:\\.|[^"\\])*"', "", s)
                depth = max(0, depth + sum(map(bare.count, "([")) - sum(map(bare.count, ")]")))
                before = s


@rule
def translated_text_has_no_backslash(repo):
    """no backslash inside qsTr(): lupdate drops it, and the translation is never found"""
    for f in repo.under("src/", ".qml"):
        text = repo.text(f)
        for m in re.finditer(r'qsTr\(\s*"((?:\\.|[^"\\])*)"', text):
            if "\\\\" in m[1]:
                yield f, line_of(text, m.start()), 'pass the text with the backslash as an argument: qsTr("例如 %1").arg("D:\\\\Work")'


@rule
def translations_are_finished(repo):
    """no unfinished entry in a .ts: lrelease leaves it out and the screen shows Chinese"""
    for f in repo.under("src/", ".ts"):
        text = repo.text(f)
        for m in re.finditer(r'type="unfinished"', text):
            yield f, line_of(text, m.start()), "fill the translation in and take type=\"unfinished\" away"


@rule
def colours_come_from_the_theme(repo):
    """no colour written out in QML outside Theme.qml and the styles"""
    for f in repo.under("src/", ".qml"):
        if f.startswith("src/app/qml/themes/") or f in COLOUR_FILES:
            continue
        code = without_comments(repo.text(f))
        for m in re.finditer(r'"#(?:[0-9A-Fa-f]{3,4}|[0-9A-Fa-f]{6}|[0-9A-Fa-f]{8})"', code):
            yield f, line_of(code, m.start()), f"{m[0]}: take a token of Theme.qml, it has to work in four styles, light and dark"


@rule
def theme_names_exist(repo):
    """every Theme.<name> in QML is one of Theme.qml's: QML takes another as undefined, a size of 0, and says so only at run time"""
    if not repo.has("src/app/qml/Theme.qml"):
        return
    known = set(re.findall(r"\b(?:property\s+[\w<>.]+|function)\s+(\w+)", without_comments(repo.text("src/app/qml/Theme.qml"))))
    for f in repo.under("src/", ".qml"):
        code = without_comments(repo.text(f))
        for m in re.finditer(r"\bTheme\.([a-z]\w*)", code):
            if m[1] not in known:
                yield f, line_of(code, m.start()), f"Theme.qml has no {m[1]}; one that only the styles have is Theme.tok(\"{m[1]}\", <what the others get>)"


# What Qt 6.12's events have for QML (plugins.qmltypes) under the name this code gives them all.
EVENT_MEMBERS = set("accepted angleDelta button buttons count device inverted isAutoRepeat key matches modifiers nativeScanCode phase pixelDelta"
                    " point points position source text wasHeld x y".split())


@rule
def key_event_names_exist(repo):
    """every event.<name> in QML is one Qt's events have there: another (C++'s nativeVirtualKey) is undefined, and says nothing"""
    for f in repo.under("src/", ".qml"):
        code = without_comments(repo.text(f))
        for m in re.finditer(r"\bevent\.([A-Za-z]\w*)", code):
            if m[1] not in EVENT_MEMBERS:
                yield f, line_of(code, m.start()), f"a QML event has no {m[1]}"


@rule
def views_outlive_no_text(repo):
    """no view kept of a text that is gone at the line's end: std::wstring_view host = unc::host(path.toStdWString())"""
    made = r"\.(?:toStdWString|toStdString|toStdU16String|toUtf8|toLatin1|toLocal8Bit|LanguageTag)\(\)"
    for ending in (".cpp", ".h"):
        for f in repo.under("src/", ending):
            code = without_comments(repo.text(f))
            for m in re.finditer(r"\b(?:\w*string_view|QStringView|QByteArrayView)\s+(\w+)\s*[=({][^;{}]*?" + made, code):
                yield f, line_of(code, m.start(1)), f"{m[1]} looks at a text that no longer exists: keep the text in a variable first"


@rule
def qml_processes_collect_at_once(repo):
    """a program with a QML engine calls qmlruntime::prepare() before it (Qt's incremental collector crashes when idle, #490)"""
    for f in repo.under("src/", ".cpp"):
        if not re.search(r"(^|/)\w*[Mm]ain\.cpp$", f):
            continue
        code = without_comments(repo.text(f))
        if re.search(r"\bQ(Gui)?Application\s+\w+\(", code) and re.search(r"QQml\w*Engine|QQuick(View|Window)", code) and "qmlruntime::prepare" not in code:
            yield f, 1, "call ws::qmlruntime::prepare() (QmlRuntime.h) before the engine is made"


@rule
def small_canvases_hold_no_graphics_device(repo):
    """a Direct2D canvas in ordinary memory (a DC or WIC render target) is drawn by the processor, not on a Direct3D device of its own"""
    for f in repo.under("src/", ".cpp", ".h"):
        code = without_comments(repo.text(f))
        if not re.search(r"\bCreate(?:DC|WicBitmap)RenderTarget\s*\(", code):
            continue
        for m in re.finditer(r"\bRenderTargetProperties\s*\((?!\s*D2D1_RENDER_TARGET_TYPE_SOFTWARE\b)", code):
            yield f, line_of(code, m.start()), "D2D1_RENDER_TARGET_TYPE_SOFTWARE: faster for a picture fetched back each frame, and a device costs memory, threads and 65 wake-ups a second while idle"


@rule
def cross_screen_window_size(repo):
    """setScreen followed by setPosition can keep the old monitor's pixel size on Windows"""
    for f in repo.under("src/", ".cpp"):
        if "setScreen(" not in repo.text(f) or "Preview" in f or "/probes/" in f:
            continue
        code = without_comments(repo.text(f))
        for m in re.finditer(r"\b(\w+)->setScreen\(", code):
            # Only the next placement of this window in the same block.
            block = code[m.end():].split("}", 1)[0]
            move = re.search(rf"\b{m[1]}->(setGeometry|setPosition)\(", block)
            if move and move[1] == "setPosition":
                yield f, line_of(code, m.start()), "moveToMonitorOf before measuring, or setGeometry with the logical size"


@rule
def begin_move_is_checked(repo):
    """every beginMoveRows / beginMoveColumns checks its bool result: Qt pushes nothing on false, so an unchecked endMove* pops garbage and crashes"""
    for f in repo.under("src/", ".cpp", ".h"):
        code = without_comments(repo.text(f))
        for m in re.finditer(r"(?:^|[;{}])\s*(?:\w+(?:::\w+)*\s*(?:\.|->)\s*)?(beginMove(?:Rows|Columns))\s*\(", code, re.MULTILINE):
            yield f, line_of(code, m.start(1)), f"check the bool returned by {m[1]}() before modifying data and calling endMove*()"


def check(repo) -> list[str]:
    found = []
    for name, function in RULES.items():
        for f, line, message in function(repo):
            found.append(f"{f}:{line}: [{name}] {message}")
    return found


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    if "--list" in sys.argv:
        for name, function in RULES.items():
            print(f"{name}: {function.__doc__}")
        return 0
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent
    found = check(Repo.checkout(root))
    print("\n".join(found) or f"check_repo: {len(RULES)} rules hold")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
