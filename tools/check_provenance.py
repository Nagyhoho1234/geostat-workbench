#!/usr/bin/env python3
"""Check PROVENANCE.json against the tree (run in CI).

Rules:
  * every file under the imported areas has exactly one entry;
  * every entry's file exists;
  * "verbatim" files still have their SHA-256 at import;
  * "adapted" files carry a note;
  * files with the "stanford-gslib" notice contain the Stanford notice text;
  * status is one of verbatim | verbatim+notice | adapted | reference-only.
Exit code 1 on any violation.
"""
from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
IMPORTED_AREAS = ["libs/imported", "schemas/gslib", "third_party/gslib", "third_party/fast_float", "samples", "tests/imported"]
STATUSES = {"verbatim", "verbatim+notice", "adapted", "reference-only"}
STANFORD_MARK = "Stanford Center for Reservoir Forecasting"
# Build glue and notices written in the Workbench (not imported). NOTICE and
# STATIOS-REFERENCE.md: third_party/gslib notice files (WS2). gw_external.cmake:
# Workbench ExternalProject glue for third_party/gslib (I1).
IGNORED_NAMES = {"CMakeLists.txt", "README.md", ".gitkeep", "NOTICE", "STATIOS-REFERENCE.md", "gw_external.cmake"}


def main() -> int:
    prov = json.loads((REPO / "PROVENANCE.json").read_text(encoding="utf-8"))
    errors: list[str] = []
    seen: dict[str, dict] = {}
    for e in prov["files"]:
        p = e["path"]
        if p in seen:
            errors.append(f"duplicate entry: {p}")
        seen[p] = e
        if e.get("status") not in STATUSES:
            errors.append(f"{p}: bad status {e.get('status')!r}")
        if e.get("source") not in prov["sources"]:
            errors.append(f"{p}: unknown source {e.get('source')!r}")
        f = REPO / p
        if not f.is_file():
            errors.append(f"{p}: listed but missing")
            continue
        if e["status"] == "verbatim":
            if hashlib.sha256(f.read_bytes()).hexdigest() != e["sha256_at_import"]:
                errors.append(f"{p}: modified but still marked verbatim (set status 'adapted' with a note)")
        if e["status"] == "adapted" and not e.get("note"):
            errors.append(f"{p}: adapted without a note")
        if "stanford-gslib" in e.get("notices", []):
            if STANFORD_MARK not in f.read_text(encoding="utf-8", errors="replace"):
                errors.append(f"{p}: flagged stanford-gslib but the notice text is missing")

    for area in IMPORTED_AREAS:
        root = REPO / area
        if not root.exists():
            continue
        for f in root.rglob("*"):
            if not f.is_file() or f.name in IGNORED_NAMES:
                continue
            rel = f.relative_to(REPO).as_posix()
            if rel not in seen:
                errors.append(f"{rel}: in an imported area but not in PROVENANCE.json")

    for msg in errors:
        print(f"provenance: {msg}", file=sys.stderr)
    print(f"provenance: {len(seen)} entries, {len(errors)} problems")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
