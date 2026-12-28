# `gwb` command-line reference

`gwb` is the headless command line of the Workbench. It lists the registered services and binds and runs GSLIB programs on an existing `.gwproj` project. It links Qt Core only.

Run it from the build's `bin` directory with Qt's `bin` directory on `PATH`:

```bat
set PATH=C:\Qt\6.8.3\msvc2022_64\bin;%PATH%
gwb --help
```

All usage texts and outputs on this page were captured from `C:\gw\build\msvc-local\bin\gwb.exe` (built from tag `i3`).

## What `gwb` does not do

`gwb` cannot create a project, import data, compute variograms, fit models, krige or simulate natively. Projects come from the GUI (or from code). The plan's `gwb data|declus|nscore|vario|fit|krige|project` commands do not exist.

## `gwb`

```text
usage: gwb <command> ...
commands:
  gslib list|show|bind|run ...   GSLIB programs (gwb gslib --help)
  services                       registered services by kind (default marked *)
```

`gwb --help` / `-h` prints this and exits with 0; `gwb` without arguments prints it and exits with 2. An unknown command exits with 2.

## `gwb services`

Lists the services registered by `gw::app::register_all_services`, the same registration the GUI uses. `*` marks the default of a kind.

```text
experimental_engine:
    gs.polar_grid          Polar grid (Gridding Studio)
    vw.directional         Directional variogram (VarioWin, gamv semantics)
    native.gridded         Gridded variogram (native, grid axes and diagonals)
    gslib.gamv             GSLIB gamv
variogram_map_engine:
  * gs.polar_grid.map      Variogram map (polar grid sectors)
    gslib.varmap           GSLIB varmap
variogram_fitter:
  * gs.powell              Powell (bounded, weighted least squares)
    vw.lm                  Levenberg-Marquardt fit (VarioWin)
declusterer:
  * vw.declus.cell         Cell declustering (VarioWin / GSLIB declus)
    vw.declus.polygon      Polygonal declustering (VarioWin)
transform:
  * vw.nscore              Normal score transform (VarioWin + GSLIB back-transform)
estimator:
    gs.kriging2d           Kriging 2D (Gridding Studio)
    native.krige3d         Kriging 3D (native)
simulator:
  * native.sgsim           Sequential Gaussian simulation (native)
    native.sisim           Sequential indicator simulation (native)
```

## `gwb gslib`

```text
usage:
  gwb gslib list [--schemas DIR]
  gwb gslib show <program> [--schemas DIR]
  gwb gslib bind <program> --project DIR [context] [--set FIELD=VALUE]...
  gwb gslib run  <program> --project DIR [context] [--set FIELD=VALUE]... [run options]
context (default: the project's active selection):
  --dataset NAME|ID  --variables A,B  --weights NAME  --secondary NAME
  --model NAME|ID  --indicator-models NAME|ID  --coreg NAME|ID
  --grid NAME|ID  --transform NAME|ID  --seed N  --nsim N
  --rescale-sill | --sill-as-is   --fold-error-nugget
  --param-set NAME|ID   start from a saved parameter set (its pins stay pinned)
  --set FIELD=VALUE     form value (JSON or text); the field is pinned
run options:
  --gslib-bin DIR  --schemas DIR  --timeout SECONDS  --threads N
  --keep-stage  --no-save  --quiet
exit codes: 0 succeeded, 1 run failed/cancelled, 2 usage, 3 binding or precondition error
```

`gwb gslib --help` prints this. The subcommands have no `--help` of their own (`gwb gslib list --help` is a usage error).

`<program>` is a schema name, with or without the `gslib.` prefix (`kt3d` or `gslib.kt3d`).

### Paths

- Schemas: `--schemas DIR`, else `GW_SCHEMAS_DIR`, else `<gwb directory>/schemas`, else the source tree's `schemas/` (compiled in).
- GSLIB executables: `--gslib-bin DIR`, else `GW_GSLIB_BIN_DIR`, else the GSLIB Toolbox config (`gslibPath`), else `<gwb directory>/gslib`. A development build has no `bin/gslib`, so pass `--gslib-bin` or set `GW_GSLIB_BIN_DIR`; otherwise `run` stops with `gw.gslib.no_executable` (exit 3).

### `list`

One line per schema: operation id, title, the roles it binds and its outputs (`->kind`).

```text
gslib.kt3d           KT3D                                     data grid variogram:gslib3d-2line search ->grid ->points
gslib.nscore         NSCORE                                   data ->points ->transform_table
gslib.sgsim          SGSIM                                    data grid variogram:gslib3d-2line search transform ->realizations ->realizations ->transform_table
```

### `show <program>`

Prints the schema as JSON (fields, sequence, bindings). An unknown program exits with 3 (`no schema for 'x' in <dir>`).

### `bind <program>`

Binds the form to the project and prints one JSON object with:

| Key | Content |
|---|---|
| `operation` | `gslib.<program>` |
| `values` | the bound form values (field → value) |
| `bindings` | per bound field: `role`, `source` (object id), `rev`, `overridden`, `notes` |
| `par` | the `.par` text that `run` would write |
| `warnings` | binder warnings |
| `refusals` | conversion refusals that would block a run: `code`, `fields`, `message` |

Nothing is written to the project. With a refusal, `bind` still prints the JSON and exits with 3:

```json
"refusals": [{"code": "gw.convert.sill_not_normalized", "fields": ["nst", "c0", "structures"],
              "message": "total sill is 22, 1 is required (normal scores)"}]
```

`run` stops before starting the program, with the message on stderr (exit 3):

```text
gwb: run blocked: total sill is 22, 1 is required (normal scores) [gw.convert.sill_not_normalized]
```

### `run <program>`

Binds, stages, runs the executable, imports the outputs and saves the project (unless `--no-save`). Output:

```text
run 6d27b916-5e92-474e-8f82-644c6a753762: succeeded
  output 4294160f-1e39-4720-b3a4-e4759333d433 grid 'kt3d: kt3d.out'
  workdir demo.gwproj\runs\6d27b916-5e92-474e-8f82-644c6a753762
```

Without `--quiet` the program's console output is printed first. Ctrl+C cancels the run (exit 1).

| Option | Meaning |
|---|---|
| `--set FIELD=VALUE` | Sets a form field (JSON value, else text) and pins it. Repeatable |
| `--param-set NAME\|ID` | Starts from a saved parameter set; its pinned fields stay pinned |
| `--dataset`, `--variables`, `--weights`, `--secondary`, `--model`, `--indicator-models`, `--coreg`, `--grid`, `--transform` | Replace parts of the active selection. A NAME matches the last object with that name |
| `--seed N`, `--nsim N` | Seed and realization count |
| `--rescale-sill` | Divide the sills by the total sill for normal-score programs (recorded as an approximation) |
| `--sill-as-is` | Write the sills unchanged |
| `--fold-error-nugget` | Add the error nugget to `c0` (recorded as an approximation) |
| `--timeout SECONDS` | Stop the run after this time |
| `--threads N` | `OMP_NUM_THREADS` for the program (default 1) |
| `--keep-stage` | Keep the staging directory (`<temp>/gwr/<8 hex>`) |
| `--no-save` | Do not save the project after the run |
| `--quiet` | Do not echo the program's console output |

## Examples

Verified against a test project holding `cluster.dat`, a spherical model and a 50 × 50 grid definition:

```bat
gwb gslib bind kt3d --project demo.gwproj
gwb gslib run kt3d --project demo.gwproj --gslib-bin C:/gw/build/i1-gslib/bin
gwb gslib run sgsim --project demo.gwproj --gslib-bin C:/gw/build/i1-gslib/bin --rescale-sill --nsim 5 --quiet
```

The sgsim run added the realization stack, a transform table and columns on the dataset.

Known problem: `--set nx=20` on sgsim with a bound 50 × 50 grid definition fails at import (`gw.gslib.bad_output: gw.geoeas.grid_size`, "5000 records, expected 2500 x 5"): the importer uses the bound grid definition, not the overridden grid fields.
