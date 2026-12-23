#!/usr/bin/env python3
"""The library of the complete offline setup (WinShun-<version>-x64-offline-setup.exe).

A PC in an intranet reaches no GitHub, so the plugin library there is empty. The offline setup
carries the official plugins with it: this makes <out>\\index.json, a list as the published one
is (schema 1, each entry's package a file beside it), and copies the packages next to it. The
app shows it when the published list cannot be had (gallery::readOffline) and installs from it
as from the library: each package is checked against its entry's size and SHA-256.

  python tools/make_offline_library.py --packages dist/library-plugins --out <stage>/library-plugins/offline
        [--entries F:/WinShun-plugins/plugins] [--exclude winshun.capture,winshun.localmodel]

--packages: the folder scripts/release.ps1 packs <id>-<version>.wsplugin into (the highest version of
each id is taken). --entries: a checkout of the plugin library's plugins/ folder, whose entries give
what a package does not: the library's kinds (categories), the keywords a search finds it by. Without
it the entries are made from the packages alone.
Left out by default: the screenshot (it comes with the program as a folder, installed by the first-run
guide) and the local model (32 MB of a program that is no use without models, which come from the web).
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import re
import shutil
import sys
import zipfile
from pathlib import Path

DEFAULT_EXCLUDE = ("winshun.capture", "winshun.localmodel", "winshun.media")
REPO = "LingCore/WinShun-plugins"
MAX_PACKAGE = 64 << 20  # gallery::kMaxPackageBytes


def version_key(text: str) -> tuple:
    return tuple(int(n) if n.isdigit() else 0 for n in re.split(r"[.\-+]", text))


def read_manifest(package: Path) -> dict:
    """plugin.json at the root of the package, or in its one folder (install::inspect reads both)."""
    with zipfile.ZipFile(package) as z:
        names = z.namelist()
        for name in names:
            if name == "plugin.json" or re.fullmatch(r"[^/]+/plugin\.json", name):
                return json.loads(z.read(name).decode("utf-8-sig"))
    raise ValueError(f"{package.name}: no plugin.json")


def command_keywords(manifest: dict) -> list[str]:
    out: list[str] = []
    for command in manifest.get("commands", []) or []:
        keyword = command.get("keyword")
        for k in [keyword] if isinstance(keyword, str) else keyword or []:
            if isinstance(k, str) and k and k not in out:
                out.append(k)
    return out


def entry_for(package: Path, manifest: dict, base: dict) -> dict:
    data = package.read_bytes()
    version = str(manifest["version"])
    runtime = manifest.get("runtime") or {}
    entry: dict = {
        "id": manifest["id"],
        "repo": base.get("repo") or REPO,
        "categories": base.get("categories", []),
        "bundled": False,
        "version": version,
        "url": package.name,  # beside the list
        "sha256": hashlib.sha256(data).hexdigest(),
        "size": len(data),
        "name": manifest.get("name") or manifest["id"],
        "description": manifest.get("description", ""),
        "author": manifest.get("author", ""),
        "homepage": manifest.get("homepage", ""),
        "keywords": base.get("keywords") or command_keywords(manifest),
        "permissions": manifest.get("permissions", []),
        "minWinShun": manifest.get("minWinShun", ""),
        "review": "official",
    }
    if not entry["categories"]:
        del entry["categories"]
    if runtime.get("program"):
        entry["runtime"] = {"mode": runtime.get("mode", "once"), "program": runtime["program"]}
    elif runtime:
        entry["runtime"] = {"mode": runtime.get("mode", "once")}
    if base.get("version") == version:  # what the entry says of this version
        for key in ("notes", "releaseDate", "dateAdded"):
            if key in base:
                entry[key] = base[key]
    return entry


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--packages", required=True, type=Path, help="folder of <id>-<version>.wsplugin")
    ap.add_argument("--out", required=True, type=Path, help="folder to make (index.json and the packages)")
    ap.add_argument("--entries", type=Path, help="the plugin library's plugins/ folder (categories, keywords)")
    ap.add_argument("--exclude", default=",".join(DEFAULT_EXCLUDE), help="ids left out, comma separated")
    args = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")

    excluded = {i.strip() for i in args.exclude.split(",") if i.strip()}
    newest: dict[str, tuple[tuple, Path, dict]] = {}
    for package in sorted(args.packages.glob("*.wsplugin")):
        manifest = read_manifest(package)
        pid = manifest["id"]
        if not package.name.startswith(pid + "-"):
            raise ValueError(f"{package.name}: its manifest says {pid}")
        if pid in excluded:
            continue
        if package.stat().st_size > MAX_PACKAGE:
            raise ValueError(f"{package.name}: bigger than the {MAX_PACKAGE >> 20} MB a package may be")
        key = version_key(str(manifest["version"]))
        if pid not in newest or key > newest[pid][0]:
            newest[pid] = (key, package, manifest)
    if not newest:
        print("no package to put in the offline library", file=sys.stderr)
        return 1

    if args.out.exists():
        shutil.rmtree(args.out)
    args.out.mkdir(parents=True)
    plugins = []
    for pid in sorted(newest):
        _, package, manifest = newest[pid]
        base: dict = {}
        if args.entries and (args.entries / f"{pid}.json").is_file():
            base = json.loads((args.entries / f"{pid}.json").read_text(encoding="utf-8-sig"))
        plugins.append(entry_for(package, manifest, base))
        shutil.copyfile(package, args.out / package.name)
    listing = {"schema": 1, "generated": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
               "plugins": plugins}
    (args.out / "index.json").write_text(json.dumps(listing, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    total = sum((args.out / Path(p["url"]).name).stat().st_size for p in plugins)
    print(f"offline library: {len(plugins)} plugins, {total / (1 << 20):.1f} MB -> {args.out}")
    for p in plugins:
        print(f"  {p['id']} {p['version']}" + ("" if p.get("categories") else "  (no category known)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
