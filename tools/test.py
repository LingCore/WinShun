"""Run the tests a change can have broken, and no others.

A test that passed is not run again until something it used is different: the machine code of a function it ran, the data
those functions lead to, a QML file it loaded, a file it read, its command line. How that is known: tools/testscope/README.md.

    ./scripts/test.ps1                    what is not known to pass, of everything
    ./scripts/test.ps1 tst_settings       only of the tests with this in their name (a regular expression)
    ./scripts/test.ps1 -List              what would run, and what changed for it
    ./scripts/test.ps1 tst_capture -Again although it passed
"""
from __future__ import annotations

import argparse
import array
import collections
import concurrent.futures
import ctypes
import hashlib
import json
import os
import pickle
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEPT = 6  # passes remembered for a test: one a branch, so that going from one to another runs nothing
MASK = (1 << 64) - 1


# ---- the build ---------------------------------------------------------------------------------------------

@dataclass
class Target:
    name: str
    kind: str
    file: Path
    objects: list[str] = field(default_factory=list)  # relative to the build folder
    needs: list[str] = field(default_factory=list)  # DEPENDS: programs it starts
    paths: list[Path] = field(default_factory=list)  # in its compiler definitions


class Build:
    def __init__(self, folder: Path):
        self.folder = folder
        self.targets: dict[str, Target] = {}
        self.by_file: dict[str, Target] = {}
        self.libraries: dict[str, Target] = {}
        target = None
        for line in (folder / "test-programs.txt").read_text(encoding="utf-8").splitlines():
            what, _, rest = line.partition(" ")
            if what == "T":
                name, kind, file = rest.split(" ", 2)
                target = self.targets[name] = Target(name, kind, Path(file))
                self.by_file[os.path.normcase(os.path.normpath(file))] = target
                if kind == "STATIC_LIBRARY":
                    self.libraries[Path(file).stem] = target
            elif what == "O" and rest:
                target.objects.append(os.path.relpath(rest, folder).replace("\\", "/"))
            elif what == "D" and rest:
                target.needs += [n for n in rest.split(";") if n]
            elif what == "C" and rest:
                for name, value in re.findall(r'(\w+)="?([A-Za-z]:[^";]+)', rest):
                    if not name.startswith("QT_TESTCASE_"):  # Qt's own, for every test: all of tests/
                        target.paths.append(Path(value))
        self.resources: dict[str, Path] | None = None
        self.by_name: dict[str, dict[str, list[str]]] = {}

    def objects_named(self, owner: str, name: str) -> list[str]:
        """The object files a name of the linker's map ("Query.cpp.obj", "wscore:Query.cpp.obj") can mean."""
        library, _, file = name.rpartition(":")
        if library:
            owners = [self.libraries[library].name] if library in self.libraries else []
        else:
            owners = [owner, "WinShun", "WinShunCaptureApp"]  # tests link objects of theirs (winshun_share_objects)
        for each in owners:
            names = self.by_name.get(each)
            if names is None:
                names = self.by_name[each] = collections.defaultdict(list)
                for path in self.targets[each].objects:
                    names[path.rsplit("/", 1)[-1]].append(path)
            if file in names:
                return names[file]
        return []

    def resource(self, name: str) -> Path | None:
        """The source file behind ":/winshun/places.txt", from the resource lists CMake wrote."""
        if self.resources is None:
            self.resources = {}
            for listing in self.folder.rglob("*.qrc"):
                text = listing.read_text(encoding="utf-8", errors="replace")
                for prefix, body in re.findall(r'<qresource[^>]*prefix="([^"]*)"[^>]*>(.*?)</qresource>', text, re.S):
                    for alias, file in re.findall(r'<file(?: alias="([^"]*)")?[^>]*>([^<]+)</file>', body):
                        self.resources[f":/{prefix.strip('/')}/{alias or file}".replace("//", "/")] = Path(file)
        return self.resources.get(name.replace("//", "/"))


# ---- what things consist of ---------------------------------------------------------------------------------

class Contents:
    """Hashes of functions and files as they are now, remembered by their file's time and size."""

    def __init__(self, build: Build):
        self.build = build
        self.path = build.folder / "test-contents.bin"
        try:
            self.objects, self.files = pickle.loads(self.path.read_bytes())
        except (OSError, ValueError, EOFError, pickle.UnpicklingError):
            self.objects, self.files = {}, {}  # object: (stamp, {symbol: (hash, data elsewhere)}), path: (stamp, hash)
        self.lock = threading.Lock()
        self.checked: set[str] = set()

    def save(self) -> None:
        self.path.write_bytes(pickle.dumps((self.objects, self.files), protocol=5))

    @staticmethod
    def stamp(path: Path) -> tuple[int, int] | None:
        try:
            s = path.stat()
            return s.st_mtime_ns, s.st_size
        except OSError:
            return None

    def symbols(self, wanted: dict[str, set[str]]) -> dict[str, dict[str, tuple[int, list[str]] | None]]:
        """{object: {symbol: (hash, names of data in other objects) or None if it is not there}}"""
        with self.lock:
            questions = {}
            for name, symbols in wanted.items():
                if name not in self.checked:
                    now = self.stamp(self.build.folder / name)
                    if name not in self.objects or self.objects[name][0] != now:
                        self.objects[name] = (now, {})
                    self.checked.add(name)
                unknown = symbols - self.objects[name][1].keys()
                if unknown:
                    questions[name] = sorted(unknown)
            if questions:
                with tempfile.TemporaryDirectory(prefix="winshun-test-") as folder:
                    ask, answer = Path(folder, "ask"), Path(folder, "answer")
                    ask.write_bytes("".join(f"O {self.build.folder / o}\n" + "".join(f"S {s}\n" for s in symbols)
                                            for o, symbols in questions.items()).encode())
                    subprocess.run([self.build.targets["testscope"].file, "hash", ask, answer, ROOT], check=True)
                    lines = iter(answer.read_text(encoding="utf-8").splitlines())
                for name, symbols in questions.items():
                    known = self.objects[name][1]
                    for symbol in symbols:
                        first, *others = next(lines).split(" ")
                        known[symbol] = None if first == "-" else (int(first, 16), others)
            return {name: self.objects[name][1] for name in wanted}

    def file(self, path: str) -> int:
        """Of a file of the repository: its content; of a folder: the names in it; 0 when there is none."""
        whole = ROOT / path
        now = self.stamp(whole)
        if now is None:
            return 0
        if whole.is_dir():
            return number("\n".join(sorted(p.name for p in whole.iterdir() if p.name != "__pycache__")).encode())
        with self.lock:
            known = self.files.get(path)
        if known is None or known[0] != now:
            known = (now, number(whole.read_bytes().replace(b"\r\n", b"\n")))
            with self.lock:
                self.files[path] = known
        return known[1]


def number(data: bytes) -> int:
    return int.from_bytes(hashlib.blake2b(data, digest_size=8).digest(), "little") or 1


def mixed(value: int, name: int) -> int:
    """A thing's hash made its own, so that two that change places are noticed."""
    value = (value ^ (name * 0x9E3779B97F4A7C15)) & MASK
    return (value * 0xD6E8FEB86659FD93 ^ value >> 32) & MASK


# ---- what is known ------------------------------------------------------------------------------------------

class Store:
    """Passes, kept in the repository's .git and so shared by its worktrees."""

    def __init__(self):
        common = subprocess.run(["git", "-C", ROOT, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                                capture_output=True, encoding="utf-8", check=True).stdout.strip()
        self.lock = threading.RLock()  # one connection for every thread
        self.db = sqlite3.connect(Path(common, "winshun-tests.db"), timeout=60, check_same_thread=False)
        self.db.executescript("""
            PRAGMA journal_mode = WAL;
            CREATE TABLE IF NOT EXISTS things (id INTEGER PRIMARY KEY, name TEXT UNIQUE);
            CREATE TABLE IF NOT EXISTS passes (test TEXT, sum INTEGER, command TEXT, things BLOB, seconds REAL, skipped TEXT, at REAL,
                                               PRIMARY KEY (test, sum, command));
            CREATE TABLE IF NOT EXISTS functions (program TEXT PRIMARY KEY, main INTEGER, names TEXT);
        """)
        self.ids: dict[str, int] = {name: i for i, name in self.db.execute("SELECT id, name FROM things")}
        self.names: dict[int, str] = {i: name for name, i in self.ids.items()}
        self.passes: dict[str, list[tuple]] = collections.defaultdict(list)
        for test, total, command, things, seconds, skipped, _ in self.db.execute("SELECT * FROM passes ORDER BY at DESC"):
            self.passes[test].append((total, command, array.array("i", zlib.decompress(things)), seconds, skipped))

    def id(self, name: str) -> int:
        found = self.ids.get(name)
        if found is None:
            with self.lock:
                self.db.execute("INSERT OR IGNORE INTO things (name) VALUES (?)", (name,))
                found = self.db.execute("SELECT id FROM things WHERE name = ?", (name,)).fetchone()[0]
                self.names[found] = name
                self.ids[name] = found
        return found

    def commit(self) -> None:
        with self.lock:
            self.db.commit()

    def keep(self, test: str, total: int, command: str, things: array.array, seconds: float, skipped: str) -> None:
        signed = total - (1 << 64) if total >= 1 << 63 else total
        with self.lock:
            self.db.execute("INSERT OR REPLACE INTO passes VALUES (?, ?, ?, ?, ?, ?, ?)",
                            (test, signed, command, zlib.compress(things.tobytes(), 1), seconds, skipped, time.time()))
            self.db.execute("DELETE FROM passes WHERE test = ? AND at < (SELECT at FROM passes WHERE test = ? ORDER BY at DESC LIMIT 1 OFFSET ?)",
                            (test, test, KEPT - 1))
        self.passes[test].insert(0, (signed, command, things, seconds, skipped))


class Now:
    """The present hash of everything the store has names for."""

    def __init__(self, store: Store, contents: Contents):
        self.store, self.contents = store, contents
        self.values: dict[int, int] = {}

    def learn(self, ids) -> None:
        wanted: dict[str, set[str]] = collections.defaultdict(set)
        unknown = [i for i in ids if i not in self.values]
        for i in unknown:
            name = self.store.names[i]
            if name[0] == "/":
                self.values[i] = mixed(self.contents.file(name[1:]), i)
            else:
                path, _, symbol = name.partition(" ")
                wanted[path].add(symbol)
        answers = self.contents.symbols(wanted)
        for i in unknown:
            name = self.store.names[i]
            if name[0] != "/":
                path, _, symbol = name.partition(" ")
                answer = answers[path][symbol]
                self.values[i] = mixed(answer[0] if answer else 0, i)

    def total(self, things: array.array) -> int:
        total = sum(map(self.values.__getitem__, things)) & MASK
        return total - (1 << 64) if total >= 1 << 63 else total


# ---- the tests ----------------------------------------------------------------------------------------------

@dataclass
class Test:
    name: str  # "tst_settings::roundTrip", "tst_searchlogo"
    group: str  # ctest's name
    program: Target | None
    command: list[str]
    environment: dict[str, str]
    seconds: int
    alone: bool
    locks: list[str]
    real_desktop: bool
    expect: str
    skip_code: int | None

    def key(self) -> str:
        """The command as it would be in any worktree and build folder."""
        text = json.dumps([self.command, sorted(self.environment.items()), self.expect], ensure_ascii=False)
        for path, name in ((BUILD, "<build>"), (ROOT, "<root>")):
            for form in {str(path), path.as_posix(), str(path).replace("\\", "\\\\")}:
                text = text.replace(form, name)
        return text


def environment_of(properties: dict) -> dict[str, str]:
    result = {}
    for entry in properties.get("ENVIRONMENT", []):
        name, _, value = entry.partition("=")
        result[name] = value
    for entry in properties.get("ENVIRONMENT_MODIFICATION", []):
        name, _, change = entry.partition("=")
        how, _, value = change.partition(":")
        if how == "set":
            result[name] = value
        elif how == "path_list_prepend":
            before = result.get(name, os.environ.get(name, "") if name == "PATH" else "")
            result[name] = os.path.normpath(value) + (";" + before if before else "")
    return result


def read_tests(build: Build) -> list[dict]:
    """ctest's list, kept until CMake writes its files again."""
    listing, cached = build.folder / "tests" / "CTestTestfile.cmake", build.folder / "test-list.json"
    if not cached.exists() or cached.stat().st_mtime < listing.stat().st_mtime:
        cached.write_bytes(subprocess.run(["ctest", "--test-dir", build.folder, "--show-only=json-v1"], capture_output=True, check=True).stdout)
    return json.loads(cached.read_bytes().decode("utf-8"))["tests"]


class Suite:
    def __init__(self, build: Build, store: Store, contents: Contents, pattern: str):
        self.build, self.store, self.contents = build, store, contents
        self.entries = []
        for entry in read_tests(build):
            # A test program not linked yet has no command in ctest's list: its target's file, or it is never built.
            if not entry.get("command") and entry["name"] in build.targets:
                entry["command"] = [build.targets[entry["name"]].file.as_posix()]
            if not entry.get("command") or (pattern and not re.search(pattern, entry["name"])):
                continue
            properties = {p["name"]: p["value"] for p in entry.get("properties", [])}
            program = build.by_file.get(os.path.normcase(os.path.normpath(entry["command"][0])))
            copied = [t for t in build.targets.values() if t.name.startswith("tst_") and entry["command"][0].startswith(str(BUILD.as_posix()))
                      and program is None and any(p in entry["name"] for p in (t.name,))]
            self.entries.append((entry["name"], entry["command"], properties, program or (max(copied, key=lambda t: len(t.name)) if copied else None)))

    def is_qt_test(self, program: Target | None) -> bool:
        return program is not None and program.name.startswith("tst_")

    def main_hash(self, program: Target) -> int:
        """Of the objects the test is written in: the same, and its functions are the same."""
        return number("".join(str(self.contents.stamp(self.build.folder / o)) for o in program.objects if "tst_" in o.rsplit("/", 1)[-1]).encode())

    def functions_of(self, program: Target, command: list[str], environment: dict[str, str], ready: bool) -> list[str] | None:
        """The test's functions; None while they are only known once it is linked."""
        key = f"{self.build.folder} {program.name}"
        main = self.main_hash(program) >> 1
        row = self.store.db.execute("SELECT main, names FROM functions WHERE program = ?", (key,)).fetchone()
        if row and row[0] == main and row[1]:
            return row[1].split(" ")
        if not ready:
            return None
        out = subprocess.run([command[0], "-functions"], capture_output=True, env={**os.environ, **environment}, cwd=self.build.folder / "tests",
                             creationflags=subprocess.CREATE_NO_WINDOW)
        names = re.findall(r"^(\w+)\(\)\s*$", (out.stdout + out.stderr).decode("utf-8", "replace"), re.M)
        if not names:
            raise SystemExit(f"{program.name} -functions lists nothing (exit code {out.returncode:#x})")
        self.store.db.execute("INSERT OR REPLACE INTO functions VALUES (?, ?, ?)", (key, main, " ".join(names)))
        return names

    def tests(self, ready: set[str]) -> tuple[list[Test], list[Target]]:
        """Every test, and the programs whose functions are not known before they are linked."""
        found: dict[tuple, Test] = {}
        unknown: dict[str, Target] = {}
        for name, command, properties, program in self.entries:
            environment = environment_of(properties)
            labels = properties.get("LABELS", [])
            seconds = int(float(properties.get("TIMEOUT", 60)))  # one that hangs is ended and tried once more
            locks = properties.get("RESOURCE_LOCK", [])
            common = dict(group=name, program=program, environment=environment, seconds=seconds,
                          expect="".join(properties.get("PASS_REGULAR_EXPRESSION", [])), skip_code=properties.get("SKIP_RETURN_CODE"))
            serial = bool(properties.get("RUN_SERIAL"))
            if not self.is_qt_test(program) or "whole" in labels:
                desktop = "desktop" in labels
                found[(name,)] = Test(name=name, command=command, alone=serial, real_desktop=desktop, locks=locks, **common)
                continue
            functions = [a for a in command[1:] if re.fullmatch(r"\w+", a)]
            if not functions:
                functions = self.functions_of(program, command, environment, program.name in ready)
                if functions is None:
                    unknown[program.name] = program
                    continue
            for function in functions:
                # One function listed by two tests runs once for both.
                key = (command[0], json.dumps(sorted(environment.items())), function)
                desktop = not {"desktop", f"desktop:{function}"}.isdisjoint(labels)
                found.setdefault(key, Test(name=f"{name}::{function}", command=[command[0], function], alone=serial or f"alone:{function}" in labels,
                                           real_desktop=desktop, locks=locks, **common))
        return list(found.values()), list(unknown.values())


# ---- running one --------------------------------------------------------------------------------------------

@dataclass
class Result:
    test: Test
    outcome: str  # passed, failed, skipped
    seconds: float
    output: str
    things: array.array | None = None


class Runner:
    def __init__(self, suite: Suite, now: Now, folder: Path):
        self.suite, self.now, self.folder = suite, now, folder
        self.tables = folder / "tables"
        self.tables.mkdir()
        self.symbols: dict[str, dict[int, list[tuple[str, str]]]] = {}
        self.places: dict[str, dict[str, str]] = {}
        self.stamps: dict[str, str] = {}
        self.lock = threading.Lock()
        self.number = 0
        self.ts_files = {p.stem: p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*_*.ts") if "i18n" in p.parts}

    def table(self, program: Target) -> str:
        """The linker's map of a program made into scope.cpp's table; once a run."""
        with self.lock:
            if program.name in self.stamps:
                return self.stamps[program.name]
        out = subprocess.run([self.suite.build.targets["testscope"].file, "table", program.file, program.file.with_suffix(".map"), self.tables],
                             capture_output=True, encoding="ascii")
        stamp = out.stdout.strip()
        if not stamp:
            raise SystemExit(f"no map of {program.name} beside {program.file}")
        with self.lock:
            self.stamps[program.name] = stamp
        return stamp

    def symbols_of(self, program: Target) -> tuple[dict[int, list[tuple[str, str]]], dict[str, str]]:
        """{offset: [(object file, symbol)]} and {symbol: object file}, of the project's own objects."""
        stamp = self.table(program)
        with self.lock:
            if program.name in self.symbols:
                return self.symbols[program.name], self.places[program.name]
            at: dict[int, list[tuple[str, str]]] = collections.defaultdict(list)
            places: dict[str, str] = {}
            owners: dict[str, list[str]] = {}
            several = []
            for line in (self.tables / f"{stamp}.symbols").read_text(encoding="utf-8").splitlines():
                offset, _, owner, symbol = line.split(" ", 3)
                paths = owners.get(owner)
                if paths is None:
                    paths = owners[owner] = self.suite.build.objects_named(program.name, owner)
                if len(paths) == 1:
                    at[int(offset, 16)].append((paths[0], symbol))
                    places[symbol] = paths[0]
                elif paths:
                    several.append((int(offset, 16), paths, symbol))
        if several:  # two files of one name: the one that has the symbol
            wanted = collections.defaultdict(set)
            for _, paths, symbol in several:
                for path in paths:
                    wanted[path].add(symbol)
            answers = self.suite.contents.symbols(wanted)
            for offset, paths, symbol in several:
                for path in paths:
                    if answers[path][symbol]:
                        at[offset].append((path, symbol))
                        places[symbol] = path
                        break
        with self.lock:
            self.symbols[program.name], self.places[program.name] = at, places
        return at, places

    def whole(self, program: Target) -> set[tuple[str, str]]:
        """Everything in a program that does not say what it ran."""
        if not program.file.with_suffix(".map").exists():
            return set()
        at, _ = self.symbols_of(program)
        return {thing for things in at.values() for thing in things}

    def used(self, test: Test, folder: Path) -> array.array:
        """Ids of everything the run in `folder` used."""
        build = self.suite.build
        things: set[tuple[str, str]] = set()
        files: set[str] = set()
        places: dict[str, str] = {}
        stamps = {self.stamps[name]: build.targets[name] for name in list(self.stamps)}
        for hits in folder.glob("*.hits"):
            program = stamps.get(hits.stem)
            if program is None:
                continue
            at, places = self.symbols_of(program)
            table = array.array("I", (self.tables / f"{hits.stem}.functions").read_bytes())
            marks = hits.read_bytes()
            index = marks.find(1)
            while index >= 0:
                things.update(at.get(table[index + 1], ()))
                index = marks.find(1, index + 1)
        started = [build.targets[n] for n in (test.program.needs if test.program and test.program.name != "WinShun" else ()) if n in build.targets]
        commands = [" ".join(f'"{c}"' for c in test.command)] if not test.program else []
        used = folder / "used.txt"
        for line in set(used.read_text(encoding="utf-8", errors="replace").splitlines()) if used.exists() else ():
            kind, _, text = line.partition(" ")
            if kind == "F":
                self.file(text, files)
            elif kind == "R":
                source = build.resource(text)
                if source is None:
                    continue
                if source.suffix == ".qm":
                    if source.stem in self.ts_files:
                        files.add(self.ts_files[source.stem])
                else:
                    self.file(str(source), files)
            elif kind == "U" and test.program:
                things.update(self.symbols_of(test.program)[0].get(int(text, 16), ()))
            elif kind == "P":
                commands.append(text)
        for command in commands:
            for path in re.findall(r'[A-Za-z]:[\\/][^"<>|?*]*', command):
                # Cut back to what exists: an unquoted path ends at a blank, or does not.
                while path and not os.path.exists(path):
                    path = path.rpartition(" ")[0]
                program = build.by_file.get(os.path.normcase(os.path.normpath(path))) if path else None
                if program:
                    started.append(program)
                elif path:
                    self.below(Path(path), files)
        for program in {p.name: p for p in started}.values():
            if test.program is None or program.name != test.program.name:
                things |= self.whole(program)
        if commands and test.program:
            for path in test.program.paths:  # for what it started, which tells nothing
                if path != ROOT and path.name != "qml":
                    self.below(path, files)

        # Data of other objects, which the hash of a function only names.
        done: set[tuple[str, str]] = set()
        waiting = things
        while waiting:
            wanted = collections.defaultdict(set)
            for path, symbol in waiting:
                wanted[path].add(symbol)
            answers = self.suite.contents.symbols(wanted)
            done |= waiting
            more = set()
            for path, symbol in waiting:
                for other in (answers[path][symbol] or (0, ()))[1]:
                    if other in places and (places[other], other) not in done:
                        more.add((places[other], other))
            waiting = more
        ids = sorted({self.suite.store.id(f"{path} {symbol}") for path, symbol in done} | {self.suite.store.id("/" + f) for f in files})
        return array.array("i", ids)

    @staticmethod
    def file(path: str, files: set[str]) -> None:
        """A file, or with a pattern at its end the names in a folder. A folder only asked after is nothing that changes."""
        head, tail = os.path.split(path)
        if "*" in tail or "?" in tail:
            path = head
        elif os.path.isdir(path):
            return
        inside = os.path.relpath(path, ROOT).replace("\\", "/") if os.path.normcase(path).startswith(os.path.normcase(str(ROOT))) else ".."
        if not inside.startswith("..") and inside != "." and not os.path.normcase(path).startswith(os.path.normcase(str(BUILD))) \
                and inside.split("/")[0] not in (".git", "build", "dist", ".worktrees"):
            files.add(inside)

    def below(self, path: Path, files: set[str]) -> None:
        if path.is_dir() and path != ROOT:
            for each in path.rglob("*"):
                if "__pycache__" not in each.parts:
                    self.file(str(each / "*" if each.is_dir() else each), files)
            path = path / "*"
        self.file(str(path), files)

    def run(self, test: Test) -> Result:
        with self.lock:
            self.number += 1
            mine = self.number
        folder = self.folder / str(mine)
        folder.mkdir()
        environment = {**os.environ, **test.environment, "WINSHUN_SCOPE": str(folder), "WINSHUN_SCOPE_TABLES": str(self.tables), "WINSHUN_SCOPE_ROOT": str(ROOT),
                       "TEMP": str(folder), "TMP": str(folder)}
        if test.program:
            self.table(test.program)
        output = folder / "output.txt"
        desktop = "-" if test.real_desktop else f"winshun-test-{os.getpid()}-{mine}"
        command = subprocess.list2cmdline([str(self.suite.build.targets["testscope"].file), "run", str(test.seconds), desktop, str(output), "--", *test.command])
        begin = time.perf_counter()
        code = subprocess.run(command, env=environment, cwd=self.suite.build.folder / "tests", creationflags=subprocess.CREATE_NO_WINDOW).returncode
        seconds = time.perf_counter() - begin
        text = output.read_bytes().decode("utf-8", "replace").replace("\r\n", "\n") if output.exists() else ""
        if code == 3000:
            text += f"\nstill running after {test.seconds} s: ended"
        if test.expect:
            passed = re.search(test.expect, text) is not None
        else:
            passed = code == 0
        outcome = "passed" if passed else "failed"
        skips = re.findall(r"^SKIP\s+:\s+(.*(?:\n.*Loc:.*)?)", text, re.M)
        if code and code == test.skip_code or passed and skips and not re.search(r"^PASS\s+: \w+::(?!initTestCase|cleanupTestCase)", text, re.M):
            outcome = "skipped"
            text = skips[0] if skips else text
        if outcome == "failed" and not text.strip():
            text = f"no output; exit code {code & 0xFFFFFFFF:#x}"
        result = Result(test, outcome, seconds, text)
        if outcome != "failed":
            result.things = self.used(test, folder)
        shutil.rmtree(folder, ignore_errors=True)
        return result


def user_is_away(since: float = 60) -> bool:
    """Nobody has touched mouse or keyboard for that many seconds."""
    class LastInput(ctypes.Structure):
        _fields_ = [("size", ctypes.c_uint), ("tick", ctypes.c_uint)]

    info = LastInput(8, 0)
    return bool(ctypes.windll.user32.GetLastInputInfo(ctypes.byref(info))) \
        and (ctypes.windll.kernel32.GetTickCount() - info.tick) % (1 << 32) >= since * 1000


def run_all(runner: Runner, tests: list[Test], jobs: int, said) -> list[Result]:
    """The long ones first; those that share something one after the other; then, alone, the ones that measure time and
    the ones that need the front of the user's own desktop, which are put off while somebody uses it."""
    last = {t: p[0][3] for t, p in runner.suite.store.passes.items() if p}
    away = None

    single = sorted((t for t in tests if t.alone or t.real_desktop), key=lambda t: t.real_desktop)
    together = sorted((t for t in tests if t not in single), key=lambda t: -last.get(t.name, 5))
    results: list[Result] = []
    held: set[str] = set()
    running: dict[concurrent.futures.Future, Test] = {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        while together or running:
            for test in list(together):
                if len(running) >= jobs:
                    break
                if held.isdisjoint(test.locks):
                    together.remove(test)
                    held.update(test.locks)
                    running[pool.submit(runner.run, test)] = test
            done, _ = concurrent.futures.wait(running, return_when=concurrent.futures.FIRST_COMPLETED)
            for future in done:
                held.difference_update(running.pop(future).locks)
                results.append(future.result())
                said(results[-1])
    for test in single:
        if test.real_desktop and away is None:
            away = user_is_away()  # asked once: the tests press keys themselves
        result = Result(test, "put off", 0, "") if test.real_desktop and not away else runner.run(test)
        if test.real_desktop and result.outcome == "skipped":
            result.outcome = "put off"  # it did not get the front: to be tried again
        results.append(result)
        said(results[-1])
    return results


# ---- everything ---------------------------------------------------------------------------------------------

def ninja(*targets: str, quiet: bool = True) -> None:
    out = subprocess.run(["cmake", "--build", BUILD, "--target", *targets], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if out.returncode:
        text = out.stdout.decode("utf-8", "replace")
        wrong = [line for line in text.splitlines() if re.search(r"error|FAILED|错误", line)]
        print("\n".join(wrong[:40]) or text[-4000:])
        raise SystemExit("the build failed")


def default_test_jobs() -> int:
    by_cpu = max(2, (os.cpu_count() or 8) // 3)
    try:
        class _MemoryStatusEx(ctypes.Structure):
            _fields_ = [
                ("dwLength", ctypes.c_ulong),
                ("dwMemoryLoad", ctypes.c_ulong),
                ("ullTotalPhys", ctypes.c_ulonglong),
                ("ullAvailPhys", ctypes.c_ulonglong),
                ("ullTotalPageFile", ctypes.c_ulonglong),
                ("ullAvailPageFile", ctypes.c_ulonglong),
                ("ullTotalVirtual", ctypes.c_ulonglong),
                ("ullAvailVirtual", ctypes.c_ulonglong),
                ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
            ]
        status = _MemoryStatusEx(dwLength=ctypes.sizeof(_MemoryStatusEx))
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            by_ram = max(2, int(status.ullTotalPhys // (4 * 1024 ** 3)))
            return min(by_cpu, by_ram)
    except Exception:
        pass
    return by_cpu


def main() -> int:
    global BUILD
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("pattern", nargs="?", default="", help="regular expression on ctest's names")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build" / "release")
    parser.add_argument("--list", action="store_true", help="say what would run and why; run nothing")
    parser.add_argument("--again", action="store_true", help="also those known to pass")
    parser.add_argument("--once", action="store_true", help="do not try a failed one a second time")
    parser.add_argument("--jobs", type=int, default=default_test_jobs())
    options = parser.parse_args()
    BUILD = options.build_dir.resolve()
    begin = time.perf_counter()

    def clock(what: str) -> None:
        print(f"[{time.perf_counter() - begin:6.1f} s] {what}", flush=True)

    ninja("testscope", "test_objects")
    clock("compiled")
    build, store = Build(BUILD), Store()
    contents = Contents(build)
    now = Now(store, contents)
    suite = Suite(build, store, contents, options.pattern)

    def split(tests: list[Test]) -> tuple[list[Test], list[Test]]:
        """Those to run, and those that passed as things are."""
        rows = {t.name: [p for p in store.passes.get(t.name, ()) if p[1] == t.key()] for t in tests}
        now.learn({i for found in rows.values() for p in found for i in p[2]})
        good = {t.name for t in tests if not options.again and any(now.total(p[2]) == p[0] for p in rows[t.name])}
        return [t for t in tests if t.name not in good], [t for t in tests if t.name in good]

    tests, unknown = suite.tests(set())
    if unknown:
        ninja(*(t.name for t in unknown))
        tests, _ = suite.tests({t.name for t in unknown})
    todo, good = split(tests)
    contents.save()
    store.commit()
    clock(f"{len(tests)} tests, {len(good)} pass as they are, {len(todo)} to run")
    if options.list:
        for test in todo:
            changed = []
            for total, command, things, *_ in store.passes.get(test.name, ())[:1]:
                before = things
                changed = ["its command"] if command != test.key() else []
            print(" ", test.name, "|", "never passed" if not store.passes.get(test.name) else ", ".join(changed) or "something it used")
        return 0
    if not todo:
        return 0
    ninja(*sorted({t.program.name for t in todo if t.program}))
    clock("linked")

    failed_first: list[Result] = []
    skipped = []
    folder = Path(tempfile.mkdtemp(prefix="winshun-tests-"))
    try:
        runner = Runner(suite, now, folder)

        shutil.rmtree(BUILD / "test-failures", ignore_errors=True)
        kept = time.perf_counter()

        def said(result: Result) -> None:
            nonlocal kept
            if result.outcome == "failed":
                clock(f"FAILED {result.test.name} ({result.seconds:.1f} s)")
                log = BUILD / "test-failures" / (re.sub(r"\W+", "-", result.test.name) + ".txt")
                log.parent.mkdir(exist_ok=True)
                log.write_text(result.output, encoding="utf-8")
                return
            if result.outcome == "put off":
                return
            now.learn(result.things)
            store.keep(result.test.name, now.total(result.things) & MASK, result.test.key(), result.things, result.seconds,
                       result.output[:300] if result.outcome == "skipped" else "")
            if time.perf_counter() - kept > 5:
                store.commit()
                kept = time.perf_counter()

        results = run_all(runner, todo, options.jobs, said)
        again = [r.test for r in results if r.outcome == "failed"] if not options.once else []
        unsteady = []
        if again:
            second = run_all(runner, again, max(2, options.jobs // 6), said)
            failed = [r for r in second if r.outcome == "failed"]
            unsteady = [r for r in second if r.outcome != "failed"]
            results = [r for r in results if r.outcome != "failed"] + unsteady
        else:
            failed = [r for r in results if r.outcome == "failed"]
            results = [r for r in results if r.outcome != "failed"]
        skipped = [r for r in results if r.outcome == "skipped"]
        put_off = [r for r in results if r.outcome == "put off"]
        results = [r for r in results if r.outcome != "put off"]
        contents.save()
        store.commit()
    finally:
        shutil.rmtree(folder, ignore_errors=True)

    for r in failed:
        lines = [line for line in r.output.splitlines() if not re.match(r"PASS\s+:", line)]
        print(f"\n=== {r.test.name} failed{'' if options.once else ' twice'} ({r.seconds:.1f} s)\n" + "\n".join(lines[-60:]))
    for r in unsteady:
        print(f"unsteady: {r.test.name} failed beside many others and passed beside few")
    for r in skipped:
        print(f"skipped: {r.test.name}: {' '.join(r.output.split())[:200]}")
    clock(f"{len(results) - len(skipped)} passed, {len(skipped)} skipped, {len(failed)} failed")
    if put_off:
        print(f"put off to the next run, as these need the front and somebody's program has it: {', '.join(r.test.name for r in put_off)}")
    slow = sorted(results, key=lambda r: -r.seconds)[:5]
    if slow and slow[0].seconds > 10:
        print("slowest:", ", ".join(f"{r.test.name} {r.seconds:.0f} s" for r in slow))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    # The compiler and the tests, which inherit it, give way to whatever the user is doing.
    ctypes.windll.kernel32.SetPriorityClass(ctypes.c_void_p(-1), 0x4000)  # BELOW_NORMAL_PRIORITY_CLASS
    ctypes.windll.kernel32.SetErrorMode(0x8003)  # a missing library fails; it asks nobody
    sys.exit(main())
