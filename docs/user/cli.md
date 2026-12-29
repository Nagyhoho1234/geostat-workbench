# `gwb` command-line reference

`gwb` is the headless command line of the Workbench. It lists the registered services, binds and runs GSLIB programs, and (wave 4) creates grid definitions, declusters, normal-scores, kriges natively and exports grids, on an existing `.gwproj` project. It links Qt Core only.

Run it from the build's `bin` directory with Qt's `bin` directory on `PATH`:

```bat
set PATH=C:\Qt\6.8.3\msvc2022_64\bin;%PATH%
gwb --help
```

The usage texts on this page match `gwb.exe` built from tag `m11.1` (`gwb --help` checked against `C:\gw\build\m11`).

## What `gwb` does not do

`gwb vario` and `gwb fit` (leftovers round) compute experimental variograms, variogram maps and model fits like the Variogram Studio. `gwb` imports point data from CSV (`gwb data import-csv`) and from point layers of GDAL vector files (`gwb data import-vector`), and grids from Surfer, GeoTIFF, ESRI ASCII, VTK or GeoEAS files (`gwb data import-grid`); each creates the project when it does not exist. GeoEAS point import is GUI-only.

## `gwb`

```text
usage: gwb <command> ...
commands:
  gslib list|show|bind|run ...   GSLIB programs (gwb gslib --help)
  data import-csv ...            point data from a CSV/semicolon/tab file (gwb data --help)
  data import-vector ...         point layer of a Shapefile/GeoPackage/GeoJSON/... (GDAL)
  data import-grid ...           a grid from Surfer .grd, GeoTIFF, .asc, .vtk or GeoEAS
  grid list|create ...           grid definitions (gwb grid --help)
  grid data|methods ...          deterministic gridding: IDW, RBF, minimum curvature, ...
  krige ...                      kriging / cross-validation, native or GSLIB (gwb krige --help)
  cokrige ...                    cokriging (LMC or Markov model 1), native or GSLIB cokb3d
  ik ...                         indicator kriging (probabilities per cutoff), native or GSLIB ik3d
  lmc fit ...                    fit a coregionalization model (Goulard-Voltz) to direct + cross variograms
  simulate ...                   SGSIM / SISIM, native or GSLIB (gwb simulate --help)
  vario ...                      experimental variogram or map via a registered engine (gwb vario --help)
  fit ...                        variogram model fit via a registered fitter (gwb fit --help)
  declus ...                     native declustering -> weight set (gwb declus --help)
  nscore ...                     native normal score -> transform table (gwb nscore --help)
  export ...                     write a grid: GeoEAS, Surfer .grd, GeoTIFF, .asc, .vtk (gwb export --help)
  project settings|stale|rerun-stale ...
                                 modelling settings; list / re-run stale results (gwb project --help)
  services                       registered services by kind (default marked *)
  self-test [--schemas DIR] [--gslib-bin DIR]
                                 installation check: services, schemas, bundled GSLIB;
                                 one result line, exit 0 = OK, 1 = a check failed
```

Exit codes of every command: 0 succeeded, 1 run failed (or the project could not be saved), 2 usage error, 3 binding or precondition error (missing object, bad grid specification). Commands that change the project save it unless `--no-save` is given. Object options take a name or a UUID; without them the project's active selection is used.

`gwb --help` / `-h` prints this and exits with 0; `gwb` without arguments prints it and exits with 2. An unknown command exits with 2.

## `gwb services`

Lists the services registered by `gw::app::register_all_services`, the same registration the GUI uses. `*` marks the default of a kind.

```text
experimental_engine:
    gs.polar_grid          Polar grid (Gridding Studio)
  * vw.directional         Directional variogram (VarioWin, gamv semantics)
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
  * native.krige3d         Kriging 3D (native)
simulator:
  * native.sgsim           Sequential Gaussian simulation (native)
    native.sisim           Sequential indicator simulation (native)
```

## `gwb self-test`

Checks an installation without a project: the services are registered (the same registration as `gwb services`), the schemas directory is found and every schema in it loads, and the GSLIB directory is found. A missing GSLIB directory is reported but is not a failure (a build tree may have none). It prints one line and exits with 0 when every check passed, 1 when one failed, 2 on a usage error. `--self-test` is accepted as an alias. `--schemas DIR` and `--gslib-bin DIR` check other directories than the defaults (see [Paths](#paths)).

```text
> gwb self-test
gwb self-test: OK (15 services, 58/58 schemas in C:/GeostatWorkbench/bin/schemas, GSLIB 49 programs in C:/GeostatWorkbench/bin/gslib)
> gwb self-test --schemas C:\nowhere
gwb self-test: FAILED: schemas directory not found (C:\nowhere) (15 services, GSLIB 49 programs in C:/GeostatWorkbench/bin/gslib)
```

The desktop application has the same kind of check: `GeostatWorkbench.exe --self-test [project.gwproj]` builds the main window with every menu and tool installed, as at a normal start, shows it, processes events, and checks the menus, the services, the schemas, the Qt platform and SVG plugins and a Qt Charts render; with a project argument it also opens the project. It prints one line (`GeostatWorkbench self-test: OK (...)` or `... FAILED: ...`) and exits with 0 or 1. It runs without a display when `QT_QPA_PLATFORM=offscreen` is set. `GeostatWorkbench.exe` is a Windows GUI program, so a console does not wait for it: from `cmd` use `start "" /wait bin\GeostatWorkbench.exe --self-test` (then `%errorlevel%` is its exit code), from PowerShell `Start-Process -Wait -PassThru` as below. When its output is redirected, the line goes to the file or pipe; otherwise it is written to the console it was started from. With `GW_SELF_TEST_MODULES=<file>` set, it also writes the path of every DLL the process loaded to that file. The package smoke test (`tools/package_smoke.ps1`) uses this to check that no DLL comes from outside the package.

```powershell
PS> $env:QT_QPA_PLATFORM = 'offscreen'
PS> $p = Start-Process bin\GeostatWorkbench.exe -ArgumentList '--self-test' -Wait -PassThru -NoNewWindow -RedirectStandardOutput result.txt
PS> Get-Content result.txt; $p.ExitCode
GeostatWorkbench self-test: OK (7 menus, 15 services, 58 schemas, GSLIB 49 programs, Qt 6.8.3 offscreen, charts)
0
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
  --sill-policy require|rescale|as-is   (normal-score programs; default require)
  --rescale-sill | --sill-as-is   short forms of --sill-policy rescale / as-is
  --fold-error-nugget   fold the model's error nugget into c0
  --stack NAME|ID    GridStack for a realizations input (postsim, gam, gtsim, ...; default: the newest)
  --param-set NAME|ID   start from a saved parameter set (its pins stay pinned)
  --par FILE            start from a GSLIB parameter file of the program; its values are pinned,
                        except the data file / columns and realizations input the project binds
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
| `--par FILE` | Starts from a GSLIB parameter file of the program (after `--param-set`, before `--set`). Its values are pinned, except the data file and columns, realizations input and input transform table, which the project binds when it can, and the output names. A file of another program, too few lines or text in a number field: exit 3 with the reason ([GSLIB Toolbox](gslib-toolbox.md#loading-a-par-file)) |
| `--dataset`, `--variables`, `--weights`, `--secondary`, `--model`, `--indicator-models`, `--coreg`, `--grid`, `--transform` | Replace parts of the active selection. A NAME matches the last object with that name |
| `--seed N`, `--nsim N` | Seed and realization count |
| `--sill-policy require\|rescale\|as-is` | Normal-score programs: refuse a total sill ≠ 1 (default), divide the sills by the total sill (recorded as an approximation), or write them unchanged. The GUI's Sill policy control |
| `--rescale-sill` | Same as `--sill-policy rescale` |
| `--sill-as-is` | Same as `--sill-policy as-is` |
| `--stack NAME\|ID` | Realization stack written as the input of `postsim` / `postsim2` / `gam` / `gtsim` / `pixelplt` / `addcoord` (default: the newest stack); it also sets `nx`, `ny`, `nz`, `nsim` and the output grid's geometry ([Simulation](simulation.md#gslib-postsim-and-postsim2)) |
| `--grid-input SLOT=NAME\|ID[:ITEM]` | Gridded input file (kt3d drift, sgsim secondary, cokb3d secondary / lvm, postik ccdf, sisim_lm prior, …) from a Grid (ITEM = band), GridStack (ITEM = realization, 1-based) or Dataset (ITEM = column); repeatable. `gwb gslib show <program>` lists the slots ([GSLIB Toolbox](gslib-toolbox.md#known-limits)) |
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

`--set nx=20` on sgsim with a bound 50 × 50 grid definition writes and imports a 20 × 50 stack (fixed in wave 4, E-D-4); `gwb` prints the warning "grid fields overridden: outputs are read on the effective grid 20 x 50 x 1 …".

## `gwb data`

```text
usage:
  gwb data import-csv --project DIR --file FILE [options]
    --delimiter auto|comma|semicolon|tab|whitespace   (default auto)
    --decimal auto|dot|comma                         (default auto)
    --header auto|yes|no                             (default auto)
    --skip N                lines skipped before the header / first row
    --missing TOK[,TOK...]  missing-value tokens (default NA,N/A,NaN,null,-999;
                            an empty field is always missing; use ';' to separate
                            tokens that contain a comma)
    --x COL --y COL         coordinate columns: name, or 1-based number among the numeric
                            columns (text columns not counted); default: detected
    --z COL|none            Z column (default: detected; none = 2D)
    --variables A,B,...     variable columns (default: every other numeric column)
    --name NAME             dataset name (default: the file stem)
    --crs TEXT              coordinate reference system: EPSG:n, WKT or a PROJ string
    --activate              make the new dataset the active one (always done when the
                            project has no active dataset)
    --no-save               do not save the project
  The project is created when DIR does not exist. Text columns are left out.
```

The parser and the detection rules are the GUI's ([Data menu → CSV import](data.md#csv-import)). The dataset is added as one object (no run record). Exit code 3 for an unreadable file or an unknown column.

```bat
gwb data import-csv --project demo.gwproj --file wells.csv
```

```text
dataset 105b1fe6-… 'wells': 3 rows, 4 columns, 3D; delimiter semicolon, decimal comma, header yes
  1 missing value(s)
  text column left out: Well
```

```text
  gwb data import-vector --project DIR --file FILE [options]
    --list                  list the layers (points, other geometries, fields) and exit
    --layer NAME            the layer (required when several layers hold points)
    --variables A,B,...     numeric fields to keep (default: all)
    --no-z                  ignore Z of 3D points (2D dataset)
    --name NAME             dataset name (default: the file stem, + ':layer' with several layers)
    --crs TEXT|none         replace the file's CRS
    --activate, --no-save   as for import-csv

  gwb data import-grid --project DIR --file FILE [options]
    --band NAME             band name (default value; GeoEAS keeps its column names)
    --griddef NAME|ID       grid definition of a GeoEAS file (required for .dat)
    --add-griddef           also add the grid's geometry as a grid definition
    --name NAME             grid name (default: the file stem)
    --crs TEXT|none         replace the file's CRS (stored on the grid)
    --no-save               do not save the project

  gwb data set-crs --project DIR --object NAME|ID --crs TEXT|none [--no-save]
```

Rules as in the GUI ([vector point import](data.md#vector-point-import), [grid import](data.md#grid-import)): lines and polygons are refused; the file's CRS is stored on the dataset or grid and printed (`CRS: …`). `gwb data set-crs` sets or clears (`none`) the CRS of a dataset or grid; results made later inherit it ([coordinate reference systems](data.md#coordinate-reference-systems)). Exit code 2 for CRS text PROJ cannot read, 3 for an unknown object. Exit code 3 for an unreadable file, a missing layer or field, or a GeoEAS file without `--griddef`; 2 for an unknown grid extension.

## `gwb grid`

```text
usage:
  gwb grid list   --project DIR
  gwb grid create --project DIR [--name NAME] [--activate] [--no-save]
                  (--dataset NAME|ID (--cell-size DX[,DY[,DZ]] | --counts NX,NY[,NZ]) [--3d] [--margin M]
                   | --def NX,NY,NZ,XMN,YMN,ZMN,XSIZ,YSIZ,ZSIZ)
```

`create` adds a grid definition from a dataset extent (same rules as the [Data menu](data.md#grid-definitions)) or from nine typed values; `--activate` makes it the active grid. One cell size applies to every axis; three counts imply `--3d`. No run record is written (it is an edit). `list` prints every grid definition and marks the active one.

```bat
gwb grid create --project demo.gwproj --cell-size 2 --margin 1 --name g2 --activate
```

```text
grid 9c035ac6-… 'g2': 24 x 24 x 1, origin (1.5, 1.5, 0), cell (2, 2, 1)
```

### `gwb grid data` / `gwb grid methods`

```text
usage: gwb grid data --project DIR [--dataset NAME|ID] [--variable COLUMN] [--grid NAME|ID]
                     [--method ID] [--set KEY=VALUE]... [--tmin T] [--tmax T] [--name NAME] [--no-save]
```

Grids a variable with one of Gridding Studio's deterministic methods (`gs.idw`, the default, `gs.shepard`, `gs.min_curvature`, `gs.rbf`, `gs.natural_neighbour`, `gs.nearest_neighbour`, `gs.moving_average`, `gs.polynomial`, `gs.local_polynomial`, `gs.triangulation`; see [kriging.md](kriging.md#other-gridding-studio-2d-methods-grid-data)). `--set` gives a method option and repeats; `gwb grid methods` lists the options and defaults of every method. An unknown method or option, a value out of range or of the wrong type: exit code 2. The run record keeps every option; `gwb project rerun-stale` repeats it.

```bat
gwb grid data --project demo.gwproj --method gs.idw --set power=3 --set max_data=12
```

## `gwb krige`

Kriging of the active (or given) dataset, variable, model and grid definition with any registered estimator (`--service native.krige3d`, the default, `gs.kriging2d` or `gslib.kt3d`: the same request, only the engine differs; see [GSLIB kt3d](kriging.md#native-or-gridding-studio-or-gslib)); a grid and a run record. `--xvalid` runs leave-one-out cross-validation instead and adds a `CrossValidation` object (native estimators). Options: `--type ok|sk|kt|ked|lvm`, `--mean`, `--drift-grid NAME|ID` or `--drift-dataset NAME|ID` (ked / lvm: the drift or local mean at the grid nodes: a grid, or a dataset whose rows are the nodes), `--drift-band BAND` (band of the grid, default `drift` else the first; column of the node dataset, required), `--drift-column COLUMN` (the drift at the data; default: the drift grid sampled at the data), recorded as binding `drift` (a changed drift makes the result stale; `gwb project rerun-stale` re-reads it; see [external drift](kriging.md#external-drift-and-local-mean)), `--drift x,y[,…]` (the trend terms of `--type kt` or `ked`, from `x,y,z,xx,yy,zz,xy,xz,yz`; `gs.kriging2d` takes `x,y` or `x,y,xx,yy,xy`; recorded as `drift_terms` and re-run), `--tmin`, `--tmax` (trimming limits), `--radii R1[,R2[,R3]]` (missing or 0 = from the model's longest bounded structure), `--search-angles A1,A2,A3` (default: the model's angles), `--ndmin`, `--ndmax`, `--noct`, `--disc`, `--stddev`, `--fold-error-nugget`, `--name`,

`--block-rule gauss-legendre|surfer` — the [block rule](kriging.md#block-rule) of `gs.kriging2d` block kriging (`--disc` with X or Y above 1): `gauss-legendre` (default, Gridding Studio) or `surfer` (reproduces Surfer's block grids). It is recorded as `parameters.block_rule` and as a run note "block rule: …"; `native.krige3d` ignores it. And

`--stddev-convention surfer|noise-free` — the [std-dev convention](kriging.md#standard-deviation-convention); default: the project setting (`surfer` in a new project), which adds the error nugget to point variances. The first run note states the convention used:

```text
run af47e731-…: succeeded
  native.krige3d: 576 of 576 nodes estimated
  note: std-dev convention: noise-free surface (Gridding Studio / GSLIB): reported standard deviation excludes the error nugget (0)
  output b4e546e5-… grid 'Primary kriged (native.krige3d)'
```

## `gwb cokrige`

Cokriging of `--primary` (default: the first active variable) with `--secondary COL[,COL]` (full cokriging, columns of the same dataset) or `--collocated --secondary-grid NAME|ID [--secondary-band BAND]` (collocated). The model is `--lmc NAME|ID` (default: the active coregionalization model; its variables are matched to the primary and secondaries by name, else by position) or, collocated only, `--mm1 --model NAME|ID --rho R [--secondary-variance V]` (Markov model 1; default variance: the secondary grid's). `--service native.cokrige3d|gslib.cokb3d`, `--type sk|ok|ok-trad`, `--means M1,M2[,M3]` (simple cokriging; default the data means), `--radii`, `--search-angles` (default from the primary model), `--ndmin`, `--ndmax` (primary data), `--ndmax-sec` (secondary data), `--disc`, `--tmin`, `--tmax`, `--stddev`, `--name`, `--no-save`. See [cokriging](kriging.md#cokriging).

```text
gwb cokrige --project p.gwproj --secondary Secondary --type ok --radii 25
gwb cokrige --project p.gwproj --collocated --mm1 --model "primary model" --rho 0.6 --secondary-grid elev --type sk
```

`gwb lmc fit --experimental NAME|ID[,…] --variables V1,V2[,V3] --structures TYPE:RANGE[:AZIMUTH:ANIS1][,…] [--no-nugget] [--weight pairs|pairs-h2|equal] [--name NAME]` fits a coregionalization model to the direct and cross semivariograms of the given experimental variograms (`gwb vario --variable P,S` computes a cross semivariogram) with the Goulard–Voltz algorithm: the basic structures are given, every coefficient matrix is kept positive semi-definite. The model becomes the active coregionalization model and depends on the experimental variograms (stale when they change). A pair without a curve is refused.

```text
gwb vario --project p.gwproj --variable P --lag 2 --nlags 12 --name vp
gwb vario --project p.gwproj --variable S --lag 2 --nlags 12 --name vs
gwb vario --project p.gwproj --variable P,S --lag 2 --nlags 12 --name vps
gwb lmc fit --project p.gwproj --experimental vp,vs,vps --variables P,S --structures spherical:10,spherical:25
```

## `gwb ik`

Indicator kriging of `--variable` (default: the first active variable) with `--models NAME|ID` (an indicator model set; default the active one) on `--grid NAME|ID` (default the active grid definition): one band `prob_le_<cutoff>` per cutoff. `--service native.ik3d|gslib.ik3d`, `--type ok|sk`, `--global-cdf F1,F2,...` (one per cutoff; default the proportion of data at or below each cutoff, declustered with `--weight-set NAME`), `--radii`, `--search-angles` (default from the first model), `--ndmin`, `--ndmax`, `--noct`, `--tmin`, `--tmax`, `--no-order-relations` (native only), `--name`, `--no-save`. See [indicator kriging](kriging.md#indicator-kriging).

```text
gwb ik --project p.gwproj --type sk --global-cdf 0.299,0.470,0.725,0.874,0.959 --radii 25 --ndmax 16
gwb ik --project p.gwproj --service gslib.ik3d --radii 25
```

## `gwb simulate`

Sequential simulation with any registered simulator (`--service native.sgsim`, the default, `native.sisim`, `gslib.sgsim` or `gslib.sisim`): the same request as the Simulate dialog, a realization stack and a run record. Options: `--dataset --variable --model --indicator-models --grid --transform` (default: the active selection), `--realizations N` (default 1), `--seed S` (default: the project's seed mode), `--type ok|sk`, `--mean`, `--radii`, `--search-angles`, `--ndmin --ndmax --noct --nodmax --mgrid`, `--no-assign` (do not assign data to nodes), `--no-back-transform` (SGSIM: keep normal scores), `--categorical` (SISIM), `--sill-policy require|rescale|as-is`, `--fold-error-nugget` (default: the project settings), `--name`, `--no-save`. `gwb simulate --help` lists them all.

A simulation is recorded only when it succeeds (D41): realizations are written to `runs/.staging/<uuid>/` and moved to `runs/<id>/` with the run record on success; a failed or cancelled run leaves no record and no folder (exit 1). The GUI follows the same rule.

## `gwb vario`, `gwb fit`

```text
usage: gwb vario --project DIR [--dataset NAME|ID] [--variable COLUMN[,TAIL]] [--service ID]
                 [--lag L] [--nlags N] [--lag-tol T] [--directions AZ,AZTOL[,BANDH[,DIP,DIPTOL[,BANDV]]][;...]]
                 [--estimator NAME] [--cutoff C] [--weights SET] [--tmin T] [--tmax T] [--standardize]
                 [--sectors N] [--map] [--gslib-bin DIR] [--schemas DIR] [--name NAME] [--no-save]
usage: gwb fit --project DIR [--experimental NAME|ID] [--fitter gs.powell|vw.lm] [--start NAME|ID | --start-active]
               [--weighting equal|pairs|pairs-over-distance|cressie] [--curves I,J,...] [--max-lag L]
               [--fix-nugget] [--free-angles] [--fix-ratios] [--max-iter N] [--tolerance T]
               [--activate] [--name NAME] [--no-save]
```

`vario` computes an experimental variogram with any registered experimental engine (`vw.directional`, the default, `gs.polar_grid`, `native.gridded`, `gslib.gamv`) or, with `--map`, a variogram map (`gs.polar_grid.map`, the default, `gslib.varmap`). Defaults: the active dataset, variable and weight set; one omnidirectional direction; 10 lags of half the data extent's diagonal / 10. `fit` fits a model to an experimental variogram (default: the newest one) with `gs.powell` (default) or `vw.lm`, starting from `--start`, the active model (`--start-active`) or one spherical structure (half the largest lag, sill of the far lags, as the Studio's first structure). Both write the result and a RunRecord exactly as the Variogram Studio does (same parameters and bindings), so `gwb project rerun-stale` and the Studio's re-run repeat them. An option a service cannot honour (e.g. `--fix-nugget` with `vw.lm`) is a failed run (exit 1) with the refusal as message.

## `gwb project settings`

```text
usage: gwb project settings --project DIR [--sill-policy require|rescale|as-is]
                              [--fold-error-nugget on|off] [--seed N|sequence]
                              [--stddev-convention surfer|noise-free] [--angles variowin|azimuth] [--no-save]
```

Prints the project's modelling settings ([conventions.md §6.1](../conventions.md#61-modelling-settings-projectsettings-fix-round-b)) and changes the ones given. The GUI shows the same values (Toolbox binding options, Simulate and Krige dialogs, Variogram Studio angle switch); `gwb gslib run`, `gwb krige` and `gwb simulate` use them as defaults.

## `gwb declus`, `gwb nscore`

`declus` runs `vw.declus.cell` (or `--method polygon`) and adds a weight set (`--name`, default `declus`) and a summary; GSLIB declus options `--ncell --cmin --cmax --noff --anis-y --anis-z --maximize --cell-size`. `nscore` runs `vw.nscore`: a score column (`--column`, default `<variable>_ns`) and a transform table; `--weights` (default: the active weight set; `--unweighted` for none), `--zmin --zmax --ltail --ltpar --utail --utpar`.

```text
run be95daef-…: succeeded
  weight set 'declus': naive mean 4.35043, declustered mean 2.50319
  note: chosen cell size 5
```

## `gwb project`

```text
usage: gwb project stale --project DIR
       gwb project rerun-stale --project DIR [--object NAME|ID] [--gslib-bin DIR] [--schemas DIR]
                              [--no-save] [--quiet]
```

`stale` lists every stale object, the run that produced it and whether it can be re-run (and why not). `rerun-stale` repeats those runs, upstream first, with their recorded parameters on the current inputs and updates the stale results in place, as **Re-run all stale** in the GUI ([Re-running stale results](getting-started.md#re-running-stale-results)); `--object` re-runs the run of one object. Native kriging, cross-validation, declustering, normal score, back-transform, native simulation (recorded seed), postsim and GSLIB runs are covered. It prints one block per re-run and how many objects are still stale; exit code 1 when a re-run failed.

```text
re-run of native.krige3d (run 3f0c…): succeeded
  new run 81d2…
  native.krige3d: 2500 of 2500 nodes estimated
  output 5b9e… grid 'k'
```

When a normal-score program refuses the model, `gwb gslib run` names the option after the error: "gwb: use --sill-policy rescale (or as-is) to run with this model" (and `--fold-error-nugget` for an error nugget).

## `gwb export`

```text
usage: gwb export --project DIR --grid NAME|ID --out FILE [--band NAME]
```

Writes a grid object; the format follows the extension (`.dat` GeoEAS with every band, `.grd` Surfer 7, `.tif` GeoTIFF, `.asc` ESRI ASCII, `.vtk` VTK; the last four take one band of a 2D grid). See [Data menu](data.md#grid-export).
