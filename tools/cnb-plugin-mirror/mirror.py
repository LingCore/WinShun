#!/usr/bin/env python3
"""Keep a copy of every package of the plugin library on CNB (cnb.cool).

People in mainland China reach GitHub slowly or not at all, and the public
GitHub relays are slow for some of them (GitHub #603). The plugin library's
list names each package's file, size and SHA-256; this script puts those
files, under the same names, into one release of the CNB repository:

    https://cnb.cool/<repo>/-/releases/download/plugin-library/<file>

The list itself and its signature are kept there too (index.json,
index.json.sig), which Win顺 asks for last, when GitHub and its relays give
neither.

Win顺 asks for a package there first where that is the near place
(src/plugin/Gallery.cpp, packageSources) and checks what it gets against the
list's SHA-256, as it does with any source: a copy here can be missing or
late, never wrong.

Each run: read the list from GitHub; upload what the release lacks or holds
with another size or digest, each file checked against the list before it
goes up; take away an older version once its successor has been here a week
(an app with a list from yesterday still finds its packages). Run it again
at any time. Each run leaves mirror-status.json beside the packages: when,
how many, what failed.

It runs by itself on CNB every few hours (cnb.yml beside this file, on the
branch `plugin-mirror` of the CNB repository: see README.md), and by hand:

    CNB_TOKEN=... python mirror.py [--dry-run]

Only the standard library. The token: CNB_TOKEN (a pipeline has its own).
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

INDEX = "https://github.com/LingCore/WinShun-plugins/releases/download/index/index.json"
RELAYS = ("", "https://gh-proxy.com/", "https://ghfast.top/")  # GitHub itself first: the freshest
TAG = "plugin-library"
KEEP_DAYS = 7
STATUS = "mirror-status.json"
MAX_PACKAGE = 512 * 1024 * 1024
AGENT = "WinShun-plugin-mirror"


def say(text: str) -> None:
    print(text, flush=True)


def fetch(url: str, limit: int, timeout: int = 120) -> bytes:
    """The file at `url`, from GitHub or through a relay; never more than `limit` bytes."""
    last: Exception | None = None
    for relay in RELAYS:
        try:
            request = urllib.request.Request(relay + url, headers={"User-Agent": AGENT})
            with urllib.request.urlopen(request, timeout=timeout) as answer:
                body = answer.read(limit + 1)
            if len(body) > limit:
                raise ValueError("larger than the list says")
            return body
        except (urllib.error.URLError, TimeoutError, OSError, ValueError) as error:
            last = error
    raise RuntimeError(f"{url}: {last}")


class Cnb:
    def __init__(self, api: str, repo: str, token: str) -> None:
        self.base = f"{api.rstrip('/')}/{repo}/-"
        self.api = api.rstrip("/")
        self.token = token

    def call(self, method: str, url: str, body: dict | None = None):
        if not url.startswith("https://"):
            url = self.base + url
        data = None if body is None else json.dumps(body).encode("utf-8")
        headers = {"Authorization": f"Bearer {self.token}", "Accept": "application/json", "User-Agent": AGENT}
        if data is not None:
            headers["Content-Type"] = "application/json; charset=utf-8"
        request = urllib.request.Request(url, data=data, method=method, headers=headers)
        with urllib.request.urlopen(request, timeout=120) as answer:
            text = answer.read()
        return json.loads(text) if text.strip() else None

    def release(self) -> dict | None:
        try:
            return self.call("GET", f"/releases/tags/{TAG}")
        except urllib.error.HTTPError as error:
            if error.code == 404:
                return None
            raise

    def upload(self, release_id: str, name: str, body: bytes) -> None:
        """A one-time address, the bytes put there, then the confirmation that makes them the release's."""
        for attempt in range(1, 4):
            try:
                slot = self.call("POST", f"/releases/{release_id}/asset-upload-url",
                                 {"asset_name": name, "size": len(body), "overwrite": True, "ttl": 0})
                put = urllib.request.Request(slot["upload_url"], data=body, method="PUT",
                                             headers={"Content-Type": "application/octet-stream", "User-Agent": AGENT})
                with urllib.request.urlopen(put, timeout=900) as answer:
                    answer.read()
                verify = slot["verify_url"]
                self.call("POST", verify if verify.startswith("https://") else self.api + "/" + verify.lstrip("/"))
                return
            except (urllib.error.URLError, TimeoutError, OSError, KeyError) as error:
                if attempt == 3:
                    raise RuntimeError(f"{name}: {error}") from error
                say(f"  {name}: {error}; once more")
                time.sleep(3 * attempt)


def wanted_packages(index: dict) -> dict[str, dict]:
    """file name -> {url, size, sha256}: what the list names, and nothing with a name that is not a plain file's."""
    wanted: dict[str, dict] = {}
    for plugin in index.get("plugins", []):
        url, name = plugin.get("url") or "", plugin.get("file") or ""
        digest, size = (plugin.get("sha256") or "").lower(), plugin.get("size") or 0
        if not url:
            continue  # comes with Win顺: no package
        plain = name and name == os.path.basename(name) and name.endswith(".wsplugin") and not name.startswith(".")
        if not plain or name != urllib.parse.unquote(url.rsplit("/", 1)[-1]) or len(digest) != 64 or not 0 < size <= MAX_PACKAGE:
            say(f"skipped {plugin.get('id')}: its entry is not one this mirror takes ({name!r}, {size} bytes)")
            continue
        wanted[name] = {"url": url, "size": size, "sha256": digest}
    return wanted


def plugin_of(name: str) -> str:
    """`ra9fael.qr` of `ra9fael.qr-0.2.4.wsplugin`: a version has no hyphen before it but its own."""
    return name[: -len(".wsplugin")].rsplit("-", 1)[0]


def age_days(asset: dict, now: datetime.datetime) -> float:
    stamp = asset.get("updated_at") or asset.get("created_at") or ""
    try:
        then = datetime.datetime.fromisoformat(stamp.replace("Z", "+00:00"))
    except ValueError:
        return 0.0  # unknown: not old
    return (now - then).total_seconds() / 86400


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--dry-run", action="store_true", help="say what would be uploaded and taken away, change nothing")
    parser.add_argument("--index", default=INDEX, help="the list's address (default: the plugin library's)")
    options = parser.parse_args()

    token = os.environ.get("CNB_TOKEN", "")
    if not token:
        say("No CNB_TOKEN.")
        return 2
    repo = os.environ.get("CNB_REPO_SLUG") or "lcstp/WinShun"
    cnb = Cnb(os.environ.get("CNB_API_ENDPOINT") or "https://api.cnb.cool", repo, token)

    index_bytes = fetch(options.index, 8 * 1024 * 1024)
    index = json.loads(index_bytes)
    wanted = wanted_packages(index)
    if len(wanted) < 10:  # a list cut short must not empty the mirror
        say(f"The list names only {len(wanted)} packages: nothing done.")
        return 1

    release = cnb.release()
    if release is None:
        say(f"No release {TAG} in {repo}: make it once (README.md).")
        return 1
    there = {asset["name"]: asset for asset in release.get("assets") or []}

    failed: list[str] = []
    uploaded = 0
    for name, package in sorted(wanted.items()):
        have = there.get(name)
        if have and int(have.get("size") or 0) == package["size"] and (have.get("hash_value") or "").lower() in ("", package["sha256"]):
            continue
        if options.dry_run:
            say(f"would upload {name} ({package['size']} bytes)")
            continue
        try:
            body = fetch(package["url"], package["size"])
            if len(body) != package["size"] or hashlib.sha256(body).hexdigest() != package["sha256"]:
                raise RuntimeError(f"{name}: what GitHub gives is not what the list says")
            cnb.upload(release["id"], name, body)
            uploaded += 1
            say(f"uploaded {name} ({len(body)} bytes)")
        except (RuntimeError, urllib.error.URLError, OSError) as error:
            failed.append(name)
            say(f"FAILED {error}")

    # An older version goes once the one that took its place has been here a
    # week; a plugin the list no longer has, once its file is that old.
    now = datetime.datetime.now(datetime.timezone.utc)
    newest = {plugin_of(name): name for name in wanted}
    removed = 0
    for name, asset in sorted(there.items()):
        if name in wanted or not name.endswith(".wsplugin"):
            continue
        successor = there.get(newest.get(plugin_of(name), ""))
        if age_days(successor or asset, now) < KEEP_DAYS or (plugin_of(name) in newest and successor is None):
            continue
        if options.dry_run:
            say(f"would take away {name}")
            continue
        try:
            cnb.call("DELETE", f"/releases/{release['id']}/assets/{asset['id']}")
            removed += 1
            say(f"took away {name}")
        except (urllib.error.URLError, OSError) as error:
            say(f"could not take away {name}: {error}")  # only room: not a failure

    # The list and its signature, for when GitHub and its relays give
    # neither (the app asks here last). A pair from one moment: the list
    # read again after the signature must be the one read at the start,
    # else both wait for the next run.
    if not options.dry_run and options.index == INDEX:
        try:
            signature = fetch(options.index + ".sig", 64 * 1024)
            if fetch(options.index, 8 * 1024 * 1024) == index_bytes:
                for name, body in (("index.json", index_bytes), ("index.json.sig", signature)):
                    have = there.get(name)
                    if not have or (have.get("hash_value") or "").lower() != hashlib.sha256(body).hexdigest():
                        cnb.upload(release["id"], name, body)
                        say(f"uploaded {name}")
            else:
                say("the list changed meanwhile: it and its signature at the next run")
        except (RuntimeError, urllib.error.URLError, OSError) as error:
            failed.append("index.json")
            say(f"FAILED {error}")

    say(f"{len(wanted)} packages in the list, {uploaded} uploaded, {removed} taken away, {len(failed)} failed")
    if not options.dry_run:
        # When it last ran and what came of it, for anyone to read beside the
        # packages: how fresh the copy is, and that the clock still runs it.
        status = {"synced": now.strftime("%Y-%m-%dT%H:%M:%SZ"), "list": index.get("generated", ""), "packages": len(wanted),
                  "uploaded": uploaded, "removed": removed, "failed": failed,
                  "by": "clock" if os.environ.get("CNB_IS_CRONEVENT") == "true" else os.environ.get("CNB_EVENT") or "hand"}
        try:
            cnb.upload(release["id"], STATUS, json.dumps(status, indent=1).encode("utf-8"))
        except RuntimeError as error:
            say(f"FAILED {error}")
            return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
