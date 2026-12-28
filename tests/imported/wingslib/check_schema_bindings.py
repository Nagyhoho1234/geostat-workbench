#!/usr/bin/env python3
"""Check the "bindings" block of every operation schema (geostat-workbench, WS3).

Usage: check_schema_bindings.py <schemas-dir>

For every schemas/gslib/*.json and schemas/native/*.json:
  * a "bindings" object is present (every GSLIB schema must have one);
  * it validates against schemas/bindings.schema.json (needs the Python
    "jsonschema" package; without it the structural checks still run and the
    script exits with 4, which CTest reports as skipped);
  * every name it uses exists in the schema: scalar fields for data/grid/
    search/transform/seed/count/cutoffs.count/outputs, counted-list names for
    cutoffs.thresholds/cdf, repeat-group names and their item fields for
    variogram bindings (docs/schema-grammar.md section 5);
  * outputs[].field is a FilePath field, outputs[].count an Int field, and
    outputs[].when parses and names numeric fields (section 4).
Exit code: 0 ok, 1 problems, 4 jsonschema unavailable (no other problems).
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

CANONICAL_3D = ["it", "cc", "ang1", "ang2", "ang3", "aa", "aa1", "aa2"]
CANONICAL_2D = ["it", "cc", "ang", "aa", "a2"]
COMPARISON = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*(==|!=|<=|>=|<|>)\s*([-+]?(\d+(\.\d*)?|\.\d+)([eE][-+]?\d+)?)\s*$")


class SchemaIndex:
    """Names declared by one schema: scalar fields, counted lists, repeat groups."""

    def __init__(self, doc: dict, fragments: Path):
        self.fields = {f["name"]: f for f in doc.get("fields", [])}
        self.counted: dict[str, dict] = {}
        self.groups: dict[str, dict] = {}   # name -> {"fields": {...}, "parent": name|None}
        self._walk(doc.get("sequence", []), fragments, None)

    def _walk(self, seq: list, fragments: Path, parent: str | None) -> None:
        for e in seq:
            kind = e.get("kind")
            if kind == "countedList":
                self.counted[e["name"]] = e
            elif kind == "repeatGroup":
                if "itemFieldsRef" in e:
                    frag = json.loads((fragments / (e["itemFieldsRef"] + ".json")).read_text(encoding="utf-8"))
                    items = frag.get("itemFields", [])
                else:
                    items = e.get("itemFields", [])
                self.groups[e["name"]] = {"fields": {f["name"]: f for f in items}, "parent": parent}
                self._walk(e.get("itemSequence", []), fragments, e["name"])


def check_condition(when: str, idx: SchemaIndex, where: str, errors: list[str]) -> None:
    if not when.strip():
        return
    for part in when.split("&&"):
        m = COMPARISON.match(part)
        if not m:
            errors.append(f"{where}: bad condition {when!r}")
            return
        f = idx.fields.get(m.group(1))
        if f is None or f.get("type") not in ("Int", "Float"):
            errors.append(f"{where}: condition names {m.group(1)!r}, not a numeric top-level field")


def check_names(name: str, b: dict, idx: SchemaIndex, errors: list[str]) -> None:
    def scalar(v, where):
        if v not in idx.fields:
            errors.append(f"{name}: {where} names unknown field {v!r}")

    data = b.get("data", {})
    for k in ("file", "x", "y", "z", "weight", "secondary"):
        if k in data:
            scalar(data[k], f"data.{k}")
    for v in data.get("variables", []):
        scalar(v, "data.variables")
    for v in data.get("trim", []):
        scalar(v, "data.trim")
    if "file" in data and idx.fields.get(data["file"], {}).get("type") not in (None, "FilePath"):
        errors.append(f"{name}: data.file {data['file']!r} is not a FilePath field")
    for axis, triple in b.get("grid", {}).items():
        for v in triple:
            scalar(v, f"grid.{axis}")
    search = b.get("search", {})
    for k in ("radii", "angles"):
        for v in search.get(k, []):
            scalar(v, f"search.{k}")
    tr = b.get("transform", {})
    for k in ("flag", "table_file"):
        if k in tr:
            scalar(tr[k], f"transform.{k}")
    for v in tr.get("tails", []):
        scalar(v, "transform.tails")
    for k in ("seed", "count"):
        if k in b:
            scalar(b[k], k)
    real = b.get("realizations", {})
    if "file" in real:
        scalar(real["file"], "realizations.file")
        if idx.fields.get(real["file"], {}).get("type") not in (None, "FilePath"):
            errors.append(f"{name}: realizations.file {real['file']!r} is not a FilePath field")
    for v in real.get("n", []):
        scalar(v, "realizations.n")
    for k in ("column", "cells"):   # M5
        if k in real and idx.fields.get(real[k], {}).get("type") != "Int":
            errors.append(f"{name}: realizations.{k} {real[k]!r} is not an Int field")
    cut = b.get("cutoffs")
    if cut:
        if "count" in cut:
            scalar(cut["count"], "cutoffs.count")
        for k in ("thresholds", "cdf"):
            if k in cut and cut[k] not in idx.counted:
                errors.append(f"{name}: cutoffs.{k} {cut[k]!r} is not a counted list")
            elif k in cut and "count" in cut and idx.counted[cut[k]].get("countField") != cut["count"]:
                errors.append(f"{name}: cutoffs.{k} is not counted by cutoffs.count {cut['count']!r}")

    vg = b.get("variogram")
    if vg:
        shape = vg.get("shape")
        item_map = vg.get("item_fields", {})

        def check_group(group_key: str, nst_key: str, nugget_key: str, canonical: list[str], nested: bool):
            g = vg.get(group_key)
            if g not in idx.groups:
                errors.append(f"{name}: variogram.{group_key} {g!r} is not a repeat group")
                return
            items = idx.groups[g]["fields"]
            for c in canonical:
                fld = item_map.get(c, c)
                if fld not in items:
                    errors.append(f"{name}: variogram item {c!r} -> {fld!r} missing in group {g!r}")
            if nested:
                outer = vg.get("per_cutoff")
                if outer not in idx.groups:
                    errors.append(f"{name}: variogram.per_cutoff {outer!r} is not a repeat group")
                    return
                if idx.groups[g]["parent"] != outer:
                    errors.append(f"{name}: variogram.structures {g!r} is not nested in {outer!r}")
                outer_items = idx.groups[outer]["fields"]
                for k in (nst_key, nugget_key):
                    if vg.get(k) not in outer_items:
                        errors.append(f"{name}: variogram.{k} {vg.get(k)!r} is not an item field of {outer!r}")
            else:
                for k in (nst_key, nugget_key):
                    scalar(vg.get(k), f"variogram.{k}")

        if shape == "gslib3d-2line":
            check_group("structures", "nst", "nugget", CANONICAL_3D, False)
        elif shape == "gslib2d-1line":
            check_group("structures", "nst", "nugget", CANONICAL_2D, False)
        elif shape == "indicator-nested":
            check_group("structures", "nst", "nugget", CANONICAL_3D, True)
        elif shape == "coreg-fixed":
            check_group("secondary_structures", "secondary_nst", "secondary_nugget", CANONICAL_3D, False)
            check_group("residual_structures", "residual_nst", "residual_nugget", CANONICAL_3D, False)

    # M5: grid_inputs[] (section 5.3): file is a FilePath field, column an Int field.
    for i, gi in enumerate(b.get("grid_inputs", [])):
        where = f"{name}: grid_inputs[{i}]"
        if idx.fields.get(gi.get("file"), {}).get("type") != "FilePath":
            errors.append(f"{where}: file {gi.get('file')!r} is not a FilePath field")
        if "column" in gi and idx.fields.get(gi["column"], {}).get("type") != "Int":
            errors.append(f"{where}: column {gi['column']!r} is not an Int field")
        check_condition(gi.get("when", ""), idx, where, errors)
        check_condition(gi.get("surface", ""), idx, where, errors)

    for i, out in enumerate(b.get("outputs", [])):
        where = f"{name}: outputs[{i}]"
        f = idx.fields.get(out.get("field"))
        if f is None:
            errors.append(f"{where}: unknown field {out.get('field')!r}")
        elif f.get("type") != "FilePath":
            errors.append(f"{where}: field {out['field']!r} is not FilePath")
        if "count" in out and idx.fields.get(out["count"], {}).get("type") != "Int":
            errors.append(f"{where}: count {out['count']!r} is not an Int field")
        # M5: without a grid binding the realizations input's GridStack gives the geometry (gtsim).
        if out.get("grid") == "grid" and "grid" not in b and "realizations" not in b and "grid_inputs" not in b:
            errors.append(f"{where}: uses the grid binding but the schema binds no grid")
        check_condition(out.get("when", ""), idx, where, errors)


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    root = Path(sys.argv[1])
    bindings_schema = json.loads((root / "bindings.schema.json").read_text(encoding="utf-8"))
    try:
        import jsonschema  # type: ignore
        validator = jsonschema.Draft202012Validator(bindings_schema)
    except ImportError:
        validator = None

    errors: list[str] = []
    files = sorted((root / "gslib").glob("*.json")) + sorted((root / "native").glob("*.json"))
    count = 0
    for path in files:
        doc = json.loads(path.read_text(encoding="utf-8"))
        name = path.relative_to(root).as_posix()
        if doc.get("program") != path.stem:
            errors.append(f"{name}: program {doc.get('program')!r} differs from the file name")
        b = doc.get("bindings")
        if b is None:
            errors.append(f"{name}: no bindings block")
            continue
        count += 1
        if validator is not None:
            for err in sorted(validator.iter_errors(b), key=lambda e: list(e.path)):
                loc = "/".join(str(p) for p in err.path) or "(root)"
                errors.append(f"{name}: bindings/{loc}: {err.message}")
        check_names(name, b, SchemaIndex(doc, path.parent / "_fragments"), errors)

    for e in errors:
        print(f"bindings: {e}", file=sys.stderr)
    mode = "jsonschema + names" if validator is not None else "names only (jsonschema missing)"
    print(f"bindings: {count} schemas checked ({mode}), {len(errors)} problems")
    if errors:
        return 1
    return 0 if validator is not None else 4


if __name__ == "__main__":
    sys.exit(main())
