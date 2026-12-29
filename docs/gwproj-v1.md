# `.gwproj` project format, version 1 (contract C6)

Code surface: `libs/gw_model/include/gw/model/persistence.hpp`. Implementation: WS6.

## 1. Layout

A project is a directory:

```text
MyStudy.gwproj/
├── project.json          # header, object list, active selection, seed state (written last)
├── objects/<uuid>.json   # one per object: metadata + payload
├── data/<uuid>.gwcol     # Dataset columns (binary)
├── grids/<uuid>.gwgrid   # Grid bands (float64) and GridStack realizations (float32)
└── runs/<uuid>/          # one per RunRecord: .par, stdin file, exported inputs, outputs,
                          # console log, run.json (the RunRecord)
```

`<uuid>` is the object id, lower-case `8-4-4-4-12`. Undo history is not persisted.

All text files are UTF-8 JSON without BOM. Paths inside JSON are relative to the project root and use `/`.

## 2. `project.json`

```json
{
  "format": "gwproj",
  "version": 1,
  "app": "0.1.0",
  "name": "MyStudy",
  "objects": ["<uuid>", "..."],
  "active": {
    "dataset": "<uuid>", "variables": ["Cu"], "weight_set": "declus",
    "model": "<uuid>", "indicator_models": null, "coregionalization": null,
    "grid": "<uuid>", "transform": null
  },
  "seeds": { "next": 69071 },
  "settings": {
    "sill_policy": "require", "fold_error_nugget": false, "fixed_seed": null,
    "variance_includes_error_nugget": true, "azimuth_angles": false
  }
}
```

- `format` must be `"gwproj"`, otherwise `gw.persist.not_a_project`.
- `version` is the format version. A reader refuses a higher version (`gw.persist.newer_format`). Within version 1, only additive changes are allowed: new optional keys. Readers ignore unknown keys.
- `settings` (additive key, fix round B): the project's modelling settings (conventions.md §6.1). Every key is optional; a missing key, or a `project.json` written before the key existed, reads as the default shown above, which is how older version-1 projects migrate (no version change, nothing rewritten until the next save). A present key with the wrong type or an unknown `sill_policy` name is `gw.persist.decode`. `fixed_seed` is `null` (use the seed sequence) or an integer. `.gwpz` packs `project.json` unchanged, so it carries the settings too.
- `objects` gives the insertion order (used by `Project::list`). An object file that is not listed is ignored (left over from a crashed save); a listed object without a file is an error (`gw.persist.missing_file`).

## 3. `objects/<uuid>.json`

```json
{
  "id": "<uuid>",
  "kind": "variogram_model",
  "name": "Cu sph+exp",
  "schema_version": 1,
  "revision": 7,
  "dependencies": [ { "id": "<uuid>", "rev": 3 } ],
  "payload": { }
}
```

- `kind` is `gw::object_kind_name()`: `dataset`, `variogram_model`, `indicator_model_set`, `coregionalization_model`, `experimental_variogram`, `variogram_map`, `grid_def`, `grid`, `grid_stack`, `transform_table`, `decluster_result`, `cross_validation`, `reproduction_check`, `parameter_set`, `run_record`.
- Renaming an object (`rename_object`) changes `name` and emits `Modified` but does **not** bump `revision`, so it never makes dependents stale. Revisions are never reused, also after undo. Staleness flips in either direction are reported as `ChangeKind::StalenessChanged` (contracts-v2; replaces `BecameStale`).
- `revision` and `dependencies` restore staleness exactly: an object is stale when a dependency's stored `rev` differs from that object's current `revision`, or the dependency no longer exists.
- contracts-v5 (review UI H1): a dependency may carry `"part"` (`"column:<name>"`, `"weights:<name>"`,
  `"roles"`, `"transforms"`, `"origin_shift"`, and `"crs"` for a dataset with a CRS, D47); the object then has `"part_revisions": {"<part>": <rev>}`,
  the revision at which each part of it last changed. A part dependency is stale when its part changed
  after the stored `rev` (or is gone), or the object's `revision` is below it. Files without
  `part_revisions` are read as if every part changed at the stored `revision`.
- Additive keys of the m8 fix rounds, all within format version 1 and schema version 1 (no
  migration step; a file without a key reads as the default given, and readers older than m8 ignore
  the keys): `project.json` `settings` (round B, §2); dependency `part` and object `part_revisions`
  (round C, above); `experimental_variogram` `bin_layout` (`"centred_on_multiples"`,
  `"half_open_from_zero"`, `"grid_steps"`; default: the engine's own layout) and `standardized`
  (default `false`), curve `categorical` (default `false`); `variogram_map` `standardized`,
  `lag_spacing`, `nlags` (defaults `false`, 0, 0) (round A). A round-trip test saves and reloads a
  project with all of them (`test_model_integrity.cpp`, "m8 keys round-trip").
- `schema_version` is per object. Payloads with a lower version are upgraded by `migrate_payload()` (in `gw_model`, one function per kind and step) before decoding. A higher version is refused (`gw.persist.newer_object_schema`). Every kind starts at 1. Current versions: `reproduction_check` 2 (contracts-v4, I3: adds `realizations`, the 0-based stack realizations used; a version-1 payload is migrated to `0 … n-1`, one per stored realization variogram); `parameter_set` 2 (review data D-12: settings imported from a `.vwproj` are stored in the Workbench vocabulary, see §8; a version-1 set marked `"_source": "vwproj"` is converted, every other version-1 set is read unchanged)); `dataset` 2 and `grid` 2 (D47: `"crs": {"name", "epsg", "wkt"}` or `null` in the dataset payload, and in the `.gwgrid` header for a grid; a version-1 object has no CRS); `coregionalization_model` 2 (leftovers round, item 3: the linear model of coregionalization is stored as matrices — `{"variables": [...], "structures": [{type, length, anis, angles}...] (no sill), "sills": [n×n matrix per structure], "nugget_micro": n×n, "nugget_error": n×n, "vertical_defined": bool, "notes": "..."}`; every matrix is symmetric and must be positive semi-definite. A version-1 payload (`"models"`, the packed upper triangle of `variogram_model`s) is converted when its members share one set of basic structures; one that is not an LMC (different structures per member) is read unchanged in the version-1 form and refused by validation when used, `gw.convert.lmc_structures`; fixture `tests/data/gwproj/lmc_schema1.gwproj`); every other kind 1.
- Payload fields use the C++ member names in `snake_case`. Enums are written as lower-case names (`"exponential"`, `"semivariogram"`, `"succeeded"`), never as integers. NaN is written as `null`.
- Bulk data is not inlined:
  - `dataset`: payload holds names, roles, weight sets, transforms, origin shift, and `"columns_file": "data/<uuid>.gwcol"`. Weight sets are stored inline (one double per row).
  - `grid`: payload holds `GridDef`, band names and `"file": "grids/<uuid>.gwgrid"`.
  - `grid_stack`: payload holds `GridDef`, `nreal` and `"file": "grids/<uuid>.gwgrid"`.
- `run_record` objects store the record inline **and** in `runs/<uuid>/run.json` (identical content), so a run directory is self-describing when copied out of the project.

## 4. `.gwcol` (dataset columns)

| Offset | Size | Content |
|---|---|---|
| 0 | 8 | magic `"GWCOL"`, `0x00`, format `0x01`, `0x00` |
| 8 | 8 | `N`: header length in bytes, uint64 little-endian |
| 16 | N | UTF-8 JSON header |
| 16+N | pad | zero bytes up to the next multiple of 8 |
| … | rows × ncol × 8 | float64 little-endian, column-major (column 0 all rows, then column 1, …) |

Header: `{"rows": 140, "dtype": "f64le", "columns": [{"name": "x"}, {"name": "Cu"}, …]}`. Column order is the order of `Dataset::columns`. NaN = missing.

## 5. `.gwgrid` (grids and realization stacks)

| Offset | Size | Content |
|---|---|---|
| 0 | 8 | magic `"GWGRD"`, `0x00`, format `0x01`, `0x00` |
| 8 | 8 | `N`: header length, uint64 little-endian |
| 16 | N | UTF-8 JSON header |
| 16+N | pad | zero bytes up to the next multiple of 64 (memory-mapping alignment) |
| … | | data |

Header: `{"grid": {"nx":…, "ny":…, "nz":…, "xmn":…, "ymn":…, "zmn":…, "xsiz":…, "ysiz":…, "zsiz":…, "azimuth": 0}, "dtype": "f64le" | "f32le", "bands": ["estimate", "variance"], "nreal": 0}`.

- `Grid`: `dtype = "f64le"`, one block of `nx·ny·nz` values per band, in band order.
  Optional `"band_notes": {"<band>": "<note>", …}` (additive): one line per band saying what the values mean
  (e.g. the std-dev convention of a kriging variance, the source of an imported grid). Absent = no notes; older
  readers ignore it. The object payload carries an informative copy.
  Optional `"crs": {"name": "…", "epsg": 23700 | null, "wkt": "…"}` (D47, grid schema 2): the grid's coordinate
  reference system; absent = none. The object payload carries an informative copy.
- `GridStack`: `dtype = "f32le"`, `bands = ["value"]`, `nreal` blocks of `nx·ny·nz` values, realization-major. The file is memory-mappable; `GridStack::create/open` read and write it in place.
- Value order inside a block: x fastest, then y, then z (GSLIB order). NaN = no data.

## 6. Writing and crash safety

- Every file is written to `<name>.tmp`, flushed, then renamed over `<name>` (`write_file_atomic`).
- Save order: sidecars (`data/`, `grids/`) → `objects/` → `project.json` last. A crash before the final rename leaves the previous `project.json`, which references only complete files.
- Files of removed objects are deleted after `project.json` has been written.
- `save_as` copies `runs/` and sidecars into the new directory, then writes as above.
- Unsaved project (contracts-v2, E32): `Project::runs_root()` is `<system temp>/geostat-workbench/unsaved-<session uuid>/runs` until the first `save_as`, which moves that `runs/` into the project and deletes the scratch root. After that, and for opened projects, `runs_root()` is `<project>/runs`. `RunRecord::workdir` (`runs/<uuid>`) resolves against `runs_root().parent_path()`.

## 7. Runs

- `Project::begin_run` records a run as `running` before it starts and writes `runs/<uuid>/run.json`.
- `Project::finish_run` (contracts-v3: `RunCompletion`) writes the final state, outputs, console tail, the process `exit_code` and the run notes (appended to `notes`) to the object and to `run.json`. No format change: both fields already existed in version 1.
- On load, a record still in `running` becomes `interrupted` (and is saved as such at the next save).
- Run directories are never deleted by undo. Removing a RunRecord object is not possible through commands in v1.

## 8. Sharing and import

- `.gwpz` is a zip of the `.gwproj` directory (optionally without `runs/`). `unpack_gwpz` extracts into a target directory and returns the project path.
- `.vwproj` (VarioWin) is imported one way into an open project as one undoable macro command (`import_vwproj`).
- The settings VarioWin replays on load become `parameter_set` objects in the Workbench vocabulary (review data D-12), the same keys as the parameters of the run record of that service, plus `"_source": "vwproj"`; each depends on the imported dataset:

  | VarioWin (`.vwproj`) | `operation` | `values` |
  |---|---|---|
  | `decluster.method` `cell`, `cellParams` | `vw.declus.cell` | `method: "cell"`, `ncell` (= `numCellSizes`; VarioWin 0 = one size: `ncell` 1, `cmax` = `cmin`), `cmin`, `cmax`, `noff` (= `numOffsets`), `anis_y`, `anis_z`, `minimize_mean` (= `minimize`), `variable` |
  | `decluster.method` `polygonal` | `vw.declus.polygon` | `method: "polygon"`, `variable` |
  | `transform.kind` `normalScore` | `vw.nscore` | `variable` |
  | `transform.kind` `log` | `native.transform.log` (no service yet) | `shift` (y = ln(z + shift)), `variable` |
  | `variogram` | `vw.directional` | `variables` (`[{head, tail, estimator: 0, cutoff: 0}]`), `lag_spacing`, `lag_tol` (VarioWin ≤ 0: `lag_spacing` / 2), `nlags` (= `numLags` − 1: VarioWin counts lag 0), `directions` (`azimuth` = GSLIB azimuth = 90° − `directionDeg`, `az_tol` = `angleToleranceDeg`, `dip` = `dipDeg` or 0, `dip_tol` 90, `bandh`/`bandv` 1e21) |

  `variable` / `variables` are written when the dataset was imported; sets migrated from schema version 1 do not have them (the variable is the Variable role of the dataset the set depends on). The import notes stay `native.variowin.session` with `values.notes`.
- GSLIB `.par` files are read through WinGslib's `readParFile` into a `ParameterSet` (WS8).
