#!/usr/bin/env python3
"""Import a verbatim snapshot of a source repository into geostat-workbench.

Usage:
    python tools/import_snapshot.py tools/import_specs/<source>.json [--source-repo PATH]

A spec names the source repository, the commit to import and a list of
mappings (git pathspec glob -> destination directory, with a prefix to strip
and optional exclusions). Files are read with `git show <commit>:<path>`, so the
snapshot is exactly the committed content, independent of the working tree.

Every imported file gets an entry in PROVENANCE.json with its SHA-256 at import
and status "verbatim". Later adaptations change the status (see
tools/check_provenance.py and docs/dev/provenance.md). Re-running an import for the
same source replaces that source's previous "verbatim" entries whose files are
unchanged; adapted files are never overwritten (the script stops instead).
"""
from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import subprocess
import sys
from pathlib import Path, PurePosixPath

REPO = Path(__file__).resolve().parent.parent
PROVENANCE = REPO / "PROVENANCE.json"


def git(repo: Path, *args: str) -> bytes:
    return subprocess.run(["git", "-C", str(repo), "-c", "safe.directory=*", *args],
                          check=True, capture_output=True).stdout


def load_provenance() -> dict:
    if PROVENANCE.exists():
        return json.loads(PROVENANCE.read_text(encoding="utf-8"))
    return {"format": "gw-provenance", "version": 1, "sources": {}, "files": []}


def save_provenance(p: dict) -> None:
    p["files"].sort(key=lambda e: e["path"])
    PROVENANCE.write_text(json.dumps(p, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def matches(path: str, pattern: str) -> bool:
    # fnmatch with '**' meaning any number of directories
    if "**" in pattern:
        return fnmatch.fnmatchcase(path, pattern) or fnmatch.fnmatchcase(path, pattern.replace("**/", ""))
    return fnmatch.fnmatchcase(path, pattern)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("spec")
    ap.add_argument("--source-repo", help="override the spec's local path")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()

    spec = json.loads(Path(a.spec).read_text(encoding="utf-8"))
    src = Path(a.source_repo or spec["local_path"])
    commit = git(src, "rev-parse", spec["commit"]).decode().strip()
    tracked = git(src, "ls-tree", "-r", "--name-only", commit).decode().splitlines()

    prov = load_provenance()
    prov["sources"][spec["source"]] = {
        "url": spec["url"], "commit": commit, "license": spec["license"],
    }
    existing = {e["path"]: e for e in prov["files"]}

    planned: dict[str, str] = {}
    for m in spec["map"]:
        strip = m.get("strip", "")
        excl = m.get("exclude", [])
        hits = [p for p in tracked if matches(p, m["from"]) and not any(matches(p, x) for x in excl)]
        if not hits and not m.get("optional"):
            print(f"error: mapping {m['from']!r} matched no files", file=sys.stderr)
            return 1
        for p in hits:
            rel = p[len(strip):] if strip and p.startswith(strip) else PurePosixPath(p).name
            dst = str(PurePosixPath(m["to"]) / rel)
            if dst in planned and planned[dst] != p:
                print(f"error: {dst} mapped from both {planned[dst]} and {p}", file=sys.stderr)
                return 1
            planned[dst] = p

    for dst, p in sorted(planned.items()):
        e = existing.get(dst)
        if e and e["status"] != "verbatim":
            print(f"error: {dst} is '{e['status']}' — will not overwrite an adapted file", file=sys.stderr)
            return 1
        if e and e["source"] != spec["source"]:
            print(f"error: {dst} already imported from {e['source']}", file=sys.stderr)
            return 1

    n = 0
    for dst, p in sorted(planned.items()):
        data = git(src, "show", f"{commit}:{p}")
        digest = hashlib.sha256(data).hexdigest()
        if not a.dry_run:
            out = REPO / dst
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(data)
        existing[dst] = {
            "path": dst, "source": spec["source"], "source_path": p,
            "sha256_at_import": digest, "status": "verbatim", "notices": [],
        }
        n += 1
    prov["files"] = list(existing.values())
    if not a.dry_run:
        save_provenance(prov)
    print(f"{spec['source']} @ {commit[:7]}: {n} files {'(dry run)' if a.dry_run else 'imported'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
