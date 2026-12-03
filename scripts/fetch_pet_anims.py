"""Fetch a pet animation sprite-sheet pack from aigengtu.com into res/pets/<pack>.

Usage:
    python scripts/fetch_pet_anims.py [pack]      # pack defaults to "qwen"

Data source: https://aigengtu.com/public/pet-anims.json
Images:      https://img.aigengtu.com/pets/<pack>/<name>.webp

The downloaded assets are third-party, NON-COMMERCIAL and require attribution.
See res/pets/<pack>/ATTRIBUTION.md. Do not republish them commercially.
"""

from __future__ import annotations

import argparse
import concurrent.futures as cf
import hashlib
import io
import json
import os
import re
import sys
import urllib.parse
import urllib.request

DATA_URL = "https://aigengtu.com/public/pet-anims.json"
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/120 Safari/537.36"
WORKERS = 6
RETRIES = 3
INVALID = re.compile(r'[\\/:*?"<>|\x00-\x1f]')

# Upstream projects that must be credited for every pack in this catalogue.
CREDITS = [
    {"name": "dsh-pet", "url": "https://github.com/PC2005-cloud/dsh-pet",
     "role": "original desktop-pet character and animation source"},
    {"name": "hunmer/aboutme-pets", "url": "https://github.com/hunmer/aboutme-pets",
     "role": "converted assets to transparent sprite sheets, AI-generated batches"},
]
LICENSE_NOTICE = (
    "禁止商用；二创须署名 dsh-pet 与 hunmer/aboutme-pets。"
    "See ATTRIBUTION.md in the same directory."
)


ASCII = re.compile(r"[^a-z0-9._-]+")


def safe_name(action_id: str) -> str:
    """Filesystem-safe stem for an action id (ids are CJK phrases)."""
    name = INVALID.sub("_", action_id).strip().strip(".")
    return name or "unnamed"


def load_name_map(path: str) -> dict[str, str]:
    """Optional id -> english slug map, so files stay ASCII-named and stable."""
    if not os.path.isfile(path):
        return {}
    with io.open(path, encoding="utf-8") as handle:
        return {key: value for key, value in json.load(handle).items()}


def unique_names(actions: list[dict], name_map: dict[str, str]) -> list[str]:
    """Assign one unique .webp file name per action, de-duplicating collisions.

    The english map wins; unmapped ids fall back to a transliteration-free
    slug of their ASCII parts, then to a positional name.
    """
    names: list[str] = []
    used: set[str] = set()
    for index, action in enumerate(actions):
        stem = name_map.get(action["id"]) or ASCII.sub("-", safe_name(action["id"])).strip("-.").lower()
        if not stem:
            stem = "anim-%03d" % (index + 1)
        name = stem + ".webp"
        suffix = 2
        while name in used:
            name = "%s-%d.webp" % (stem, suffix)
            suffix += 1
        used.add(name)
        names.append(name)
    return names


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def is_webp(path: str) -> bool:
    with open(path, "rb") as handle:
        head = handle.read(12)
    return head[:4] == b"RIFF" and head[8:12] == b"WEBP"


def download(url: str, path: str) -> tuple[bool, str]:
    """Download url to path with retries. Returns (ok, note)."""
    if os.path.exists(path) and is_webp(path) and os.path.getsize(path) > 0:
        return True, "cached"
    last = "not attempted"
    for _ in range(RETRIES):
        tmp = path + ".part"
        try:
            request = urllib.request.Request(url, headers={"User-Agent": UA})
            with urllib.request.urlopen(request, timeout=90) as response:
                if response.status != 200:
                    last = "HTTP %s" % response.status
                    continue
                with open(tmp, "wb") as out:
                    for chunk in iter(lambda: response.read(1 << 20), b""):
                        out.write(chunk)
            if not is_webp(tmp) or os.path.getsize(tmp) == 0:
                last = "invalid webp"
                if os.path.exists(tmp):
                    os.remove(tmp)
                continue
            os.replace(tmp, path)
            return True, "new"
        except Exception as exc:  # noqa: BLE001 - retry on any transport error
            last = "%s: %s" % (type(exc).__name__, exc)
            if os.path.exists(tmp):
                try:
                    os.remove(tmp)
                except OSError:
                    pass
    return False, last


def load_data(cache: str) -> dict:
    """Read pet-anims.json, downloading it when the cache is absent."""
    if not os.path.exists(cache):
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        request = urllib.request.Request(DATA_URL, headers={"User-Agent": UA})
        with urllib.request.urlopen(request, timeout=60) as response, open(cache, "wb") as out:
            out.write(response.read())
    return json.loads(io.open(cache, encoding="utf-8").read())


def build_manifest(pack: dict, entries: list[dict]) -> dict:
    return {
        "schema": 1,
        "pack": {
            "id": pack["id"],
            "name": pack["name"],
            "lede": pack.get("lede", ""),
            "count": len(entries),
        },
        "origin": {
            "site": "https://aigengtu.com/pet-anims",
            "data": DATA_URL,
            "credits": CREDITS,
            "fetchedWith": "scripts/fetch_pet_anims.py",
        },
        "license": {
            "commercialUse": "prohibited",
            "attribution": "required",
            "notice": LICENSE_NOTICE,
        },
        "frameFormat": "transparent webp sprite sheet, frames ordered left-to-right then top-to-bottom",
        "actions": entries,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pack", nargs="?", default="qwen", help="pack id, e.g. qwen/gpt/claude/dsh")
    parser.add_argument("--cache", default=os.path.join(REPO, ".cache", "pet-anims.json"),
                        help="local copy of pet-anims.json (kept in .cache/, not committed)")
    args = parser.parse_args(argv)

    data = load_data(args.cache)
    pack = next((p for p in data["packs"] if p["id"] == args.pack), None)
    if pack is None:
        available = ", ".join(p["id"] for p in data["packs"])
        print("unknown pack %r; available: %s" % (args.pack, available), file=sys.stderr)
        return 2

    dest = os.path.join(REPO, "res", "pets", args.pack)
    os.makedirs(dest, exist_ok=True)

    actions = pack["actions"]
    name_map = load_name_map(os.path.join(dest, "name-map.json"))
    names = unique_names(actions, name_map)
    unmapped = [action["id"] for action in actions if action["id"] not in name_map]
    if name_map and unmapped:
        print("warning: %d ids are not in name-map.json" % len(unmapped), file=sys.stderr)
    print("pack=%s actions=%d dest=%s" % (args.pack, len(actions), dest))

    results: dict[str, tuple[bool, str]] = {}
    with cf.ThreadPoolExecutor(max_workers=WORKERS) as pool:
        futures = {}
        for action, name in zip(actions, names):
            path = os.path.join(dest, name)
            futures[pool.submit(download, action["img"], path)] = path
        for index, future in enumerate(cf.as_completed(futures), start=1):
            results[futures[future]] = future.result()
            if index % 20 == 0:
                print("progress %d/%d" % (index, len(actions)))

    entries: list[dict] = []
    failed: list[tuple[str, str]] = []
    total_bytes = 0
    for action, name in zip(actions, names):
        path = os.path.join(dest, name)
        ok, note = results[path]
        if not ok:
            failed.append((action["id"], note))
            continue
        size = os.path.getsize(path)
        total_bytes += size
        entries.append({
            "id": action["id"],
            "file": name,
            "category": action.get("cat", ""),
            "frames": action["frames"],
            "columns": action["cols"],
            "rows": action["rows"],
            "fps": action["fps"],
            "frameWidth": action["w"],
            "frameHeight": action["h"],
            "sheetWidth": action["w"] * action["cols"],
            "sheetHeight": action["h"] * action["rows"],
            "bytes": size,
            "sha256": sha256_file(path),
            "source": action["img"],
            "preview": action.get("thumb", ""),
        })

    manifest = build_manifest(pack, entries)
    manifest["origin"]["dataGeneratedAt"] = data.get("generatedAt")
    if name_map:
        manifest["origin"]["nameMap"] = "name-map.json"
    with io.open(os.path.join(dest, "manifest.json"), "w", encoding="utf-8", newline="\n") as handle:
        json.dump(manifest, handle, ensure_ascii=False, indent=2)
        handle.write("\n")

    print("downloaded=%d failed=%d bytes=%.1fMB" % (len(entries), len(failed), total_bytes / 1048576))
    for name, note in failed:
        print("FAILED %s -> %s" % (name.encode("unicode_escape").decode(), note), file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
