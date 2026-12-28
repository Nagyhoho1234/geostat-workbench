# Operation schema grammar (contract C5)

One grammar describes every operation: the 48+ GSLIB programs and the native operations (docs/plan.md §2.4). It is WinGslib's schema grammar, read by `loadProgramSchema()` (`libs/imported/wg_core/src/ProgramSchema.*`) and unchanged, plus two optional keys that the `.par` engine ignores: `backend` and `bindings`.

Code surface: `libs/gw_gslib/include/gw/gslib/roles.hpp`. JSON Schema for `bindings`: `schemas/bindings.schema.json`. Files: `schemas/gslib/*.json`, `schemas/gslib/_fragments/*.json`, `schemas/native/*.json`.

## 1. Top level

| Key | Type | Required | Meaning |
|---|---|---|---|
| `program` | string | yes | Program id (`"kt3d"`). The operation id is `gslib.<program>` or, for native schemas, `native.<program>` |
| `executable` | string | GSLIB only | Executable base name |
| `title` | string | yes | UI title |
| `invocation` | `"argv"` \| `"stdin"` | no (`argv`) | How the `.par` path is passed to the executable |
| `fields` | array | yes | Scalar fields (§2) |
| `sequence` | array | GSLIB only | `.par` line layout (§3). Native schemas have none |
| `backend` | `"gslib"` \| `"native"` | no (`gslib`) | **Extension.** `native` dispatches the bound values to the C++ service registered under the operation id (`IOperation`) |
| `bindings` | object | no | **Extension.** Role bindings (§5) |

Keys starting with `_` (`_note`, `_comment`) are comments. Unknown keys are ignored by the loader; that is how `backend` and `bindings` stay compatible with the imported WinGslib code.

## 2. Fields

```json
{"name": "ktype", "type": "Int", "label": "kriging type", "default": 1,
 "help": "tooltip text", "options": [{"value": 0, "label": "0: SK"}, {"value": 1, "label": "1: OK"}],
 "greedy": false}
```

- `type`: `Int`, `Float`, `String`, `FilePath`.
- `options` (Int only): rendered as a combo box; does not change `.par` content.
- `greedy` (last field of a line only): reads the rest of the line as one string.

## 3. Sequence entries

| `kind` | Keys | Meaning |
|---|---|---|
| `line` | `fields: [names]` | One `.par` line with these fields |
| `countedList` | `name`, `countField`, `itemType`, `itemLabel` | N values on one line, N = value of `countField`; stored as an array under `name` |
| `repeatGroup` | `name`, `countField`, and either `itemFields` + `itemLines` (flat), `itemFields` + `itemSequence` (nested, any depth), or `itemFieldsRef` | N repetitions; stored as an array of objects under `name`. `itemFieldsRef` names a fragment in `_fragments/` holding `itemFields` + `itemLines`; it must not be combined with inline `itemFields`/`itemLines` |

Values of a filled form are the JSON image of WinGslib's `QVariantMap`: scalars by field name, counted lists as arrays, repeat groups as arrays of objects (`ParameterSet::values`).

## 4. Conditions (`when`)

Used by `outputs[].when`. Grammar:

```text
condition  := comparison ( "&&" comparison )*
comparison := field op number
op         := "==" | "!=" | "<" | "<=" | ">" | ">="
```

`field` is a top-level Int or Float field. Whitespace is free. An empty condition is true. Anything else is a parse error (`gw.gslib.bad_condition`). Evaluated by `gw::gslib::evaluate_condition`.

## 5. `bindings`

Every value in `bindings` names fields of the same schema. The role set is closed (`gw::gslib::Role`); adding a role, shape or output kind is a contract change.

| Key | Value | Roles | Session source |
|---|---|---|---|
| `data.file` | field | DataFile | GeoEAS export of the active `Dataset` (with origin shift) |
| `data.x/y/z` | field | DataX/Y/Z | column index of the X/Y/Z role in the exported file (1-based, 0 = none) |
| `data.variables` | [fields] | DataVariable | selected variables |
| `data.weight` | field | DataWeight | column of the selected `WeightSet` |
| `data.secondary` | field | DataSecondary | Secondary role column |
| `data.trim` | [tmin, tmax] | DataTrim | trimming limits |
| `grid.x/y/z` | [n, mn, siz] | GridX/Y/Z | active `GridDef` |
| `variogram` | object (§5.1) | VariogramNst/Nugget/Structures | active model, converted (conventions.md §3) |
| `search.radii` | [3 fields] | SearchRadii | per `search.from` |
| `search.angles` | [3 fields] | SearchAngles | per `search.from` |
| `search.from` | `"variogram-major-structure"` \| `"session"` | — | longest structure of the model, or the session ellipsoid |
| `transform.flag` | field | TransformFlag | 1 when a table is bound |
| `transform.table_file` | field | TransformTableFile | the dataset's `TransformTable` written as `.trn` |
| `transform.tails` | [zmin, zmax, ltail, ltpar, utail, utpar] | TransformTails | the table's tails |
| `seed` | field | Seed | `Project::next_seed()` |
| `count` | field | Count | number of realizations (with a bound `realizations` input: the GridStack's count) |
| `realizations.file` | field | RealizationsFile | m7 (additive): a `GridStack` written as a GSLIB realizations file (one column, realization-major, NaN = -1e30, below every tmin: postsim trims only below tmin). The GridStack is `BindingContext::realizations_input`: the newest GridStack of the project, or `gwb gslib … --stack`. Its `GridDef` becomes the geometry of `grid` / `realizations` outputs without a grid binding (postsim, gtsim); with a grid binding it fills the grid fields (gam, pixelplt, addcoord) |
| `realizations.n` | [nx, ny, nz] | RealizationsDims | the GridStack's nx, ny, nz |
| `cutoffs.count` | field | — | number of cutoffs |
| `cutoffs.thresholds` | counted list name | CutoffThresholds | quantiles of the declustered distribution, or the indicator set's cutoffs |
| `cutoffs.cdf` | counted list name | CutoffCdf | declustered cdf at the thresholds |
| `outputs` | array (§5.2) | OutputFile | run directory, short names |

### 5.1 `variogram`

```json
"variogram": { "shape": "gslib3d-2line", "nst": "nst", "nugget": "c0", "structures": "structures",
               "normalize_sill": true, "item_fields": { "aa": "ahmax", "aa1": "ahmin", "aa2": "avert" } }
```

| `shape` | Layout | Keys |
|---|---|---|
| `gslib3d-2line` | `it cc ang1 ang2 ang3` / `aa aa1 aa2` per structure | `nst`, `nugget`, `structures` |
| `gslib2d-1line` | `it cc ang aa a2` (kb2d) | `nst`, `nugget`, `structures`; `item_fields` maps `ang`, `aa`, `a2` |
| `indicator-nested` | per cutoff: `nst c0` + structures (ik3d, sisim*) | `per_cutoff` (outer group), `nst`, `nugget` (item fields of the outer group), `structures` (inner group) |
| `coreg-fixed` | secondary block + residual block (cokb3d MM2) | `secondary_structures`, `secondary_nst`, `secondary_nugget`, `residual_structures`, `residual_nst`, `residual_nugget` |

Canonical item names: `it`, `cc`, `ang1`, `ang2`, `ang3`, `aa`, `aa1`, `aa2` (3D) and `it`, `cc`, `ang`, `aa`, `a2` (2D). `item_fields` maps a canonical name to the schema's item field when they differ. `normalize_sill`: the binder offers to rescale sills to 1 (SGSIM/SISIM on normal scores) and records the note.

Values are written in GSLIB units: practical ranges (`aa`, `aa1 = anis1·aa`, `aa2 = anis2·aa`), angles as `ang1..3`, `c0 = nugget_micro`. Refusals (conventions.md §3.5) block the run until resolved.

### 5.2 `outputs[]`

```json
{ "field": "outfl", "kind": "realizations", "grid": "grid", "count": "nsim",
  "unest": -99.0, "back_transformed": true, "when": "itrans==1" }
```

| Key | Meaning |
|---|---|
| `field` | FilePath field naming the output |
| `kind` | `points`, `transform_table`, `grid`, `realizations`, `experimental` (gamv), `varmap`, `model_curve`, `experimental_gridded` (gam: directions from the grid steps, engine `gslib_gam`), `cross_validation` (kt3d `koption = 1`: a `CrossValidation` object; the dataset is not changed) |
| `grid` | `"grid"`: use the grid binding to interpret the file (`grid`, `realizations`); without a grid binding, the `GridDef` of the realizations input (gtsim) |
| `count` | field with the number of realizations |
| `unest` | value mapped to NaN on import |
| `back_transformed` | realizations are already in data units |
| `when` | condition (§4); the output is expected only when true |
| `bands` | `grid` only: band names given to the file's columns when the counts match (kriging programs: `["estimate", "variance"]`, the native names) |

A run succeeds when every expected output exists and parses; the exit code is informative only.

## 6. Native operations

A native schema has `"backend": "native"`, `fields` and `bindings`, and no `sequence`/`executable`. The binder fills it exactly as for GSLIB; `IOperation::prepare` receives the bound values. Native program ids may contain dots: `"program": "declus.cell"` (file `schemas/native/declus.cell.json`) → operation `native.declus.cell`.
