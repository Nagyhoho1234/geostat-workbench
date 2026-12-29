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

Any entry may carry `"when": "<condition>"` (the grammar of §4, evaluated on the values read so far): the entry is read and written only when the condition holds; an unknown field or a malformed condition keeps the entry. cokb3d / newcokb3d use it for the residual variogram block, which `newcokb3d.f` reads only for `imodel = 2` (MM2). Implemented in `ParFile` (`sequenceEntryActive`, GW-ADAPT), `write_par_text` and the `.par` import.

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
| `realizations.column` | field | RealizationsColumn | M5: set to 1, the column of the values in the staged file (pfsim `ipcol`, trans `ivrd`) |
| `realizations.cells` | field | RealizationsCells | M5: set to the stack's nodes per realization (trans `nxyz`). When `realizations.file` is also `data.file` (trans), a bound GridStack replaces the dataset there and the data binding is skipped with a warning |
| `realizations.explicit` | boolean | — | M5: `true` = only a GridStack chosen for the run (Toolbox picker, `--stack`, re-run record) is used, not `from_active`'s newest one (`BindingContext::realizations_input_is_default`); trans, whose usual input is point data |
| `grid_inputs[]` | array (§5.3) | GridInputFile, GridInputColumn | M5 (additive): a project `Grid` band, `GridStack` realization or `Dataset` column written as the gridded file a program reads (kt3d `extfl`, sgsim `lvmfl`, cokb3d `secfl` / `lvmfl`, postik `distin`); `BindingContext::grid_inputs[slot]` |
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
| `headerless` | `grid` with `"grid": "grid"` only (E18): the file has no GeoEAS header, just `nx·ny·nz` whitespace-separated numbers in GSLIB order (dual3d `koption = 0`); read as one band (named by `bands`) |
| `stratigraphic_z` | `realizations` only (E18): Int field with the layer count `nz`. The stack gets x/y from the grid binding and the stratigraphic Z the program uses internally, `zsiz = 1/nz`, `zmn = zsiz/2` (relative position in [0, 1), not an elevation; fluvsim). A run note says so |
| `snapshots` | `realizations` only (E18): `{"interval": <Int field>, "iterations": <Int field>}`. The file holds a snapshot of each realization every `interval` iterations and one when the program stops (anneal); a realization that ran K iterations has `(K − 1) / interval + 1`, K counted from the console (`Working on <iteration>` lines). Only the last snapshot of each realization (its final image) is imported. When `interval ≥ iterations` there is one snapshot each; with one realization the file's last block is taken; otherwise, when the console does not give the counts, the file stays in the run directory with a note |

A run succeeds when every expected output exists and parses; the exit code is informative only.

### 5.3 `grid_inputs[]` (M5)

A program that reads a value at every node of a grid (external drift, local mean, collocated secondary, ik3d ccdfs) gets one entry per such file:

```json
"grid_inputs": [
  { "slot": "drift", "file": "extfl", "column": "iextve", "when": "ktype>=2 && koption==0",
    "label": "External drift / local mean grid" }
]
```

| Key | Required | Meaning |
|---|---|---|
| `slot` | yes | Identifier of the input (`[a-z][a-z0-9_]*`, unique in the schema). It is the key of `BindingContext::grid_inputs`, of the Toolbox picker and of `gwb gslib … --grid-input <slot>=<object>[:<band>]` |
| `file` | yes | FilePath field that receives the staged file name (`<slot>.dat` in the run directory) |
| `column` | no | Int field that receives the 1-based column of the selected values in the staged file |
| `when` | no | Condition (§4). When false the slot is not bound and nothing is staged or checked |
| `all_bands` | no | `true`: every band of a `Grid` is written, in band order (postik reads ncut ccdf columns); `column` is not used |
| `missing` | no | Number written for NaN. Absent: a selected value that is NaN refuses the run (`gw.gslib.grid_input_missing`), because these programs use the value at every node |
| `label` | no | Picker label |
| `surface` | no | Condition (§4). When true the program reads one layer: the source must be nx × ny × 1 with the grid's x/y geometry, a `Dataset` nx·ny rows (sasim `secfl` with `vertAvgFlag = 1`) |

**Source** (`gw::gslib::GridInputSource{object, band, realization}`): a `Grid` (`band` = band name, empty = the first band), a `GridStack` (`realization`, 0-based; one column is written), or a `Dataset` whose rows are the grid nodes (`band` = column name; one column). There is no default: an unset slot keeps the form value with a warning, as the other roles do.

**Staging.** The orchestrator writes a GeoEAS file (title = object name, one column per written band, column names = band / realization / column names) with the rows in GSLIB grid order (x fastest, then y, then z), shortest exact numbers, NaN as `missing`. The binder sets `file` = `<slot>.dat` and `column`.

**Geometry check** (binder, before the run). With a `grid` binding, the source geometry must equal the program's effective grid (after pins; origin shift removed; nx/ny/nz exactly, origins and sizes within 1e-6 of the cell size): GSLIB reads the file node by node and never checks it. A mismatch refuses the run (`gw.gslib.grid_input_geometry`), naming both grids. A `Dataset` source must have nx·ny·nz rows; when it has X/Y(/Z) roles, row k must lie at node k (same tolerance). Without a `grid` binding the source geometry must equal the bound realizations GridStack (anneal, pfsim) or an earlier grid input, and the `realizations.n` fields when they exist; otherwise it becomes the geometry of the `grid` / `realizations` outputs (`outputs[].grid = "grid"`, postik), as for the realizations input. Without any such geometry those outputs stay in the run directory with a note.

**Record and staleness.** The `file` field's binding is `{"role": "grid_inputs.file", "source": <object id>, "rev": <revision>, "notes": ["slot 'drift'", "band 'estimate'" | "realization 3" | "column 'NAME'", …]}`, `column` is `grid_inputs.column` with the same source. The source object is therefore a dependency of every output (a changed drift grid makes the kriged grid stale), and `prepare_rerun` rebuilds the slot from that binding (slot from the field, band / realization / column from the notes) and stages the file again. A pinned `file` field keeps the user's file: nothing is staged and no geometry is checked.

### 5.4 `unimported[]` (E18)

An output file the importers cannot read honestly is listed with the reason:

```json
"unimported": [
  { "field": "outfl", "when": "koption>0", "note": "the jackknife output has one 'x y z estimate true' line per row of the jackknife file …" }
]
```

`field` (FilePath field) and `note` are required, `when` (§4) is optional. While the condition holds the binder adds the warning "`<file> (<field>)` is not imported, it stays in the run directory: `<note>`", which the Toolbox shows above the form and the run records in `RunRecord::notes`. Nothing else changes: the program still writes the file into the run directory.

## 6. Native operations

A native schema has `"backend": "native"`, `fields` and `bindings`, and no `sequence`/`executable`. The binder fills it exactly as for GSLIB; `IOperation::prepare` receives the bound values. Native program ids may contain dots: `"program": "declus.cell"` (file `schemas/native/declus.cell.json`) → operation `native.declus.cell`.
