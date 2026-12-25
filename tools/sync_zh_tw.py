#!/usr/bin/env python3
"""Generate or verify WinShun's six Traditional Chinese (Taiwan, zh_TW) Qt .ts catalogs.

Each *_zh_TW.ts catalog is derived deterministically from its reference *_en.ts
source entries using OpenCC (s2twp) plus tools/zh_tw_glossary.json (Taiwan
terminology and exact overrides). Contributors refining Taiwan phrasing can edit
tools/zh_tw_glossary.json and re-run this script without wrestling with XML diffs.

Usage:
    python tools/sync_zh_tw.py          # regenerate all six *_zh_TW.ts files
    python tools/sync_zh_tw.py --check  # exit 1 if any *_zh_TW.ts is out of sync
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent
GLOSSARY_PATH = ROOT / "tools" / "zh_tw_glossary.json"

CATALOGS = (
    "src/app/i18n/winshun",
    "src/capture-plugin/i18n/capture",
    "src/devtools-plugin/i18n/devtools",
    "src/gestures-plugin/editor/i18n/gestures",
    "src/modelview-plugin/i18n/models",
    "src/ocr-search-plugin/i18n/ocr-search",
)

# Protect placeholders, HTML tags, URLs, Windows paths, CLI switches, and
# technical identifiers from OpenCC / glossary substitution.
PROTECT_RE = re.compile(
    r"(?:"
    r"%L?(?:[0-9]+|n)"
    r"|<[^>]+>"
    r"|(?:https?|winshun)://[^\s\"'<>，。；、）)）]+"
    r"|[A-Za-z]:\\[^\s\"'<>，。；、）)）]*"
    r"|--[A-Za-z0-9][A-Za-z0-9-]*"
    r"|\b[A-Za-z0-9_.-]+\.(?:exe|dll|ini|json|ts|qm|zip|pdf|png|jpg|webp|wsplugin|wsedit|lnk)\b"
    r")"
)
PLACEHOLDER_RE = re.compile(r"%L?(?:[0-9]+|n)")


def placeholders(text: str) -> list[str]:
    return sorted(PLACEHOLDER_RE.findall(text))


class Converter:
    def __init__(self, glossary_path: Path) -> None:
        try:
            import opencc
        except ImportError as exc:
            raise SystemExit(
                "opencc is required to sync zh_TW catalogs (pip install opencc-python-reimplemented)"
            ) from exc

        data = json.loads(glossary_path.read_text(encoding="utf-8"))
        self.cc = opencc.OpenCC("s2twp")
        self.overrides: dict[str, str] = dict(data.get("overrides", {}))
        self.pre_map: dict[str, str] = dict(data.get("pre_replace", {}))
        self.post_map: dict[str, str] = dict(data.get("post_replace", {}))

        if self.pre_map:
            keys = sorted(self.pre_map.keys(), key=len, reverse=True)
            self.pre_re = re.compile("|".join(re.escape(k) for k in keys))
        else:
            self.pre_re = None

        if self.post_map:
            keys = sorted(self.post_map.keys(), key=len, reverse=True)
            self.post_re = re.compile("|".join(re.escape(k) for k in keys))
        else:
            self.post_re = None

    def convert(self, context: str, source: str) -> str:
        ctx_key = f"{context}\x00{source}"
        if ctx_key in self.overrides:
            return self.overrides[ctx_key]
        if source in self.overrides:
            return self.overrides[source]

        tokens: list[str] = []

        def stash(replacement: str) -> str:
            idx = len(tokens)
            tokens.append(replacement)
            return f"\ue000{idx}\ue001"

        # 1. Protect technical tokens first.
        work = PROTECT_RE.sub(lambda m: stash(m.group(0)), source)

        # 2. Apply single-pass longest-match Taiwan glossary on Simplified source,
        #    stashing each replacement so OpenCC cannot alter it.
        if self.pre_re is not None:
            work = self.pre_re.sub(lambda m: stash(self.pre_map[m.group(0)]), work)

        # 3. Run OpenCC s2twp on remaining text.
        work = self.cc.convert(work)

        # 4. Restore stashed tokens (in reverse in case of any nesting).
        if tokens:
            work = re.sub(r"\ue000(\d+)\ue001", lambda m: tokens[int(m.group(1))], work)

        # 5. Clean up any OpenCC post-conversion quirks.
        if self.post_re is not None:
            work = self.post_re.sub(lambda m: self.post_map[m.group(0)], work)

        return work


def xml_text(text: str) -> str:
    # Match Qt lupdate's XML escaping (&, <, >, and quotes where appropriate).
    return escape(text, {'"': "&quot;", "'": "&apos;"})


def render_catalog(en_path: Path, converter: Converter) -> tuple[str, int]:
    root = ET.parse(en_path).getroot()
    lines = [
        '<?xml version="1.0" encoding="utf-8"?>',
        "<!DOCTYPE TS>",
        '<TS version="2.1" language="zh_TW" sourcelanguage="zh_CN">',
    ]
    count = 0
    for ctx in root.findall("context"):
        cname = ctx.findtext("name") or ""
        ctx_messages: list[str] = []
        for msg in ctx.findall("message"):
            tr = msg.find("translation")
            if tr is not None and tr.attrib.get("type") in ("obsolete", "vanished"):
                continue
            source = msg.findtext("source")
            if source is None:
                continue
            plural = msg.attrib.get("numerus") == "yes"
            comment = msg.findtext("comment")
            extracomment = msg.findtext("extracomment")

            translated = converter.convert(cname, source)
            if not translated:
                raise RuntimeError(f"Empty translation in {en_path} [{cname}]: {source!r}")
            if placeholders(translated) != placeholders(source):
                raise RuntimeError(
                    f"Placeholder mismatch in {en_path} [{cname}]: {source!r} -> {translated!r}"
                )

            open_tag = '    <message numerus="yes">' if plural else "    <message>"
            ctx_messages.append(open_tag)
            ctx_messages.append(f"        <source>{xml_text(source)}</source>")
            if comment is not None:
                ctx_messages.append(f"        <comment>{xml_text(comment)}</comment>")
            if extracomment is not None:
                ctx_messages.append(f"        <extracomment>{xml_text(extracomment)}</extracomment>")
            if plural:
                ctx_messages.append("        <translation>")
                ctx_messages.append(f"            <numerusform>{xml_text(translated)}</numerusform>")
                ctx_messages.append("        </translation>")
            else:
                ctx_messages.append(f"        <translation>{xml_text(translated)}</translation>")
            ctx_messages.append("    </message>")
            count += 1

        if ctx_messages:
            lines.append("<context>")
            lines.append(f"    <name>{xml_text(cname)}</name>")
            lines.extend(ctx_messages)
            lines.append("</context>")

    lines.append("</TS>")
    return "\n".join(lines) + "\n", count


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify existing *_zh_TW.ts catalogs match the generator without writing",
    )
    args = parser.parse_args(argv)

    converter = Converter(GLOSSARY_PATH)
    total = 0
    stale: list[str] = []

    for base in CATALOGS:
        en_path = ROOT / f"{base}_en.ts"
        tw_path = ROOT / f"{base}_zh_TW.ts"
        content, count = render_catalog(en_path, converter)
        total += count
        if args.check:
            current = tw_path.read_text(encoding="utf-8") if tw_path.exists() else None
            if current != content:
                stale.append(tw_path.relative_to(ROOT).as_posix())
        else:
            tw_path.write_text(content, encoding="utf-8", newline="\n")

    if args.check:
        if stale:
            print("Out-of-sync zh_TW catalogs (run `python tools/sync_zh_tw.py`):", file=sys.stderr)
            for path in stale:
                print(f"  {path}", file=sys.stderr)
            return 1
        print(f"All {len(CATALOGS)} zh_TW catalogs are up to date ({total} entries).")
        return 0

    print(f"Synced {len(CATALOGS)} zh_TW catalogs ({total} entries).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
