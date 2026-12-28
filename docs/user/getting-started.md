# Getting started

## Start the program

`GeostatWorkbench.exe` is in the build's `bin` directory. Qt's `bin` directory must be on `PATH` (for example `C:\Qt\6.8.3\msvc2022_64\bin`).

```bat
GeostatWorkbench.exe                  :: empty, untitled project
GeostatWorkbench.exe C:\work\demo.gwproj   :: open a project folder
```

`--help` and `--version` are the standard Qt options (unverified: on Windows a GUI program shows them in a message box, not on the console).

The main window has:

- the **project tree** (left dock),
- the **properties** panel (right dock): id, revision, stale state, what the object was built from and what uses it; for a grid its size and band notes; for a run record and for the objects a run made, the run's parameters and notes,
- the **log** (bottom dock): messages and errors,
- the central pages: **Variogram Studio**, **GSLIB Toolbox**, and closable chart, 3D and reproduction pages that you open from the tree.

Menus: File, Edit, View (show or hide the docks), Analysis (Krige…, Simulate…, Postsim…, Check reproduction…, 3D view), Tools (Settings…), Help.

## Import data

**File → Import GeoEAS Points…** reads a GeoEAS / GSLIB data file (`*.dat *.txt *.out`). The import dialog asks for:

- the dataset name,
- the X, Y and Z columns (choose "(none)" for Z to get a 2D dataset),
- the variable columns (one or more),
- missing-value codes, separated by spaces (default `-999`). Matching values become missing (NaN).

The GSLIB sample data are in `third_party/gslib/data/` (for example `cluster.dat`).

**File → Import VarioWin Project…** imports a `.vwproj` file into the open project as one undoable step. Vector datasets are skipped, and VarioWin's settings are stored as parameter sets, not recomputed.

**Data → Import CSV points…** reads comma, semicolon, tab or blank separated text; see [Data menu](data.md#csv-import). **Data → Import vector points…** reads point layers of Shapefile, GeoPackage, GeoJSON and other GDAL vector files ([Data menu](data.md#vector-point-import)). There is no Excel import.

## The project tree

![The main window: project tree on the left, Variogram Studio in the centre, properties on the right, messages at the bottom](images/main-window.png)

Objects are grouped by kind: Datasets, Variogram models, Indicator model sets, Coregionalization models, Experimental variograms, Variogram maps, Grid definitions, Grids, Realizations, Transform tables, Declustering results, Cross-validations, Reproduction checks, Parameter sets, Runs.

- **Stale objects** are marked "(stale)". An object is stale when one of the objects it was built from has changed since. The tooltip lists which inputs changed. Nothing is recomputed automatically: right-click → **Re-run** (see [below](#re-running-stale-results)) or run the operation again.
- **Double-click** opens an object: experimental variograms and models open in the Variogram Studio, other objects open in a chart page.
- **Right-click** gives: Set active, Open, Open chart view, Rename, Delete, and, depending on the kind:
  - Dataset, Variogram model, Grid definition: Krige…, Simulate…
  - Indicator model set, Transform table: Simulate…
  - Realizations: Check reproduction…, Postsim…, 3D view
  - Grid: 3D view
  - any stale object: Re-run, Re-run all stale

### Re-running stale results

Right-click a stale object → **Re-run** repeats the run that produced it (the latest successful run record listing it as an output) with the parameters recorded in that run, on the **current** revisions of the same input objects, and replaces the stale result in place: it keeps its id and name, gets the new values and dependencies, and is fresh again. Objects built from it then turn stale in their turn (re-run them next). **Analysis → Re-run all stale** (also in the context menu) re-runs every stale object's run, upstream runs first, one after the other; the messages panel lists each re-run and every run it skipped with the reason. A re-run writes a new run record.

| Produced by | How it re-runs | Undo |
|---|---|---|
| Data → Decluster… / Normal score… / Back-transform…, Krige → Cross-validate | on the spot; declustering overwrites its weight set, normal score its score column | one step |
| Krige… (`native.krige3d`, `gs.kriging2d`) | in the background, like the dialog | one step |
| Simulate… (`native.sgsim`, `native.sisim`), Postsim… | in the background, with the **recorded seed** | one step |
| GSLIB Toolbox programs | through the Toolbox orchestrator with the recorded form values, bindings, seed and binding options | one step (two for programs that write to the dataset) |

**Re-run** is disabled, with a tooltip saying why, when:

- no run record produced the object (Variogram Studio results, reproduction checks, imported data, hand edits): recompute it in its tool;
- an input object of the run was deleted;
- the run was kriging with external or universal drift (the run record does not keep the drift settings);
- the service is not in this build.

The search radii, the realization count and every other parameter are taken from the run record as numbers: radii that were "0 = from the model" were recorded as the ranges of the model at that time. Declustering and normal score update the dataset, so re-running one makes the other's result stale again; re-run it too. `gwb project rerun-stale` does the same from the command line ([CLI](cli.md#gwb-project)).

### The active selection

The project keeps one *active* dataset, variable list, weight set, variogram model, indicator model set, coregionalization model, grid definition and transform table. "Set active" in the tree and the dataset/variable/weights choices in the Variogram Studio change it. GSLIB forms bind to the active selection, and dialogs start from it.

## Undo and redo

**Edit → Undo / Redo** (Ctrl+Z / Ctrl+Y). The menu text names the step ("Undo Edit variogram structure").

Undoable: adding, removing, renaming and editing objects, model edits, binding overrides in GSLIB forms, adding results.

Not undoable: running a program. Undoing "add result" removes the object from the project; the run record and its run directory stay. Undo history is not saved with the project.

## Save and open projects

A project is a **directory** named `<name>.gwproj`:

```text
MyStudy.gwproj/
  project.json        header, object list, active selection, seed state
  objects/<id>.json   one file per object
  data/<id>.gwcol     dataset columns (binary)
  grids/<id>.gwgrid   grids and realization stacks (binary)
  runs/<id>/          one directory per run: .par, inputs, outputs, console log, run.json
```

- **File → Save As…** asks for a name and appends `.gwproj`.
- **File → Open Project…** opens a folder dialog: choose the `.gwproj` folder itself.
- **File → Open Recent** lists recent projects.
- **File → Save Packed Copy (.gwpz)…** saves the project, then writes it as one `.gwpz` file (a zip of the `.gwproj` folder) for sharing. You choose whether the run directories go in. The open project stays where it is.
- **File → Open Packed Project (.gwpz)…** unpacks the file into a new folder next to it, named after the file (`share.gwpz` → `share/`, or `share (2)/` when that exists), and opens the `.gwproj` inside. Saving then writes to that unpacked folder, not to the `.gwpz`.
- New, Open and Exit ask before discarding unsaved changes.

Saving is crash-safe: each file is written to a temporary name and renamed, and `project.json` is written last. Runs of a project that has never been saved go to a temporary directory (`<temp>/geostat-workbench/unsaved-<id>/runs`) and move into the project at the first Save As.

A run that was still running when the program stopped is shown as "interrupted" when the project is reopened.

Format details: [../gwproj-v1.md](../gwproj-v1.md).

## Settings

**Tools → Settings…** chooses the default experimental variogram engine, the default variogram fitter and the **GSLIB executables folder**. The folder is stored as `gslibPath` in the Toolbox config file (see [GSLIB Toolbox](gslib-toolbox.md#gslib-executables)); empty = the bundled `<application folder>/gslib`. When the environment variable `GW_GSLIB_BIN_DIR` is set it wins, and the dialog says so.

## A typical workflow

1. Import `cluster.dat` (X = Xlocation, Y = Ylocation, variables Primary, Secondary).
2. **Data → New grid definition…**: from the dataset extent with a cell size (for example 1) or node counts; the grid becomes active.
3. **Data → Decluster…** (or GSLIB `declus`): a weight set on the dataset. **Data → Normal score…** with those weights (or GSLIB `nscore`): a normal-score column and a transform table.
4. Variogram Studio: compute a variogram of the normal scores, fit a model.
5. **Analysis → Simulate…** (native SGSIM) or GSLIB Toolbox → `sgsim`: the form is already filled from the model, the data, the weights, the transform table and the grid definition. The realizations appear under Realizations.
6. Right-click the realizations → Check reproduction…, Postsim…, 3D view.
7. File → Save As…

The [Data menu](data.md) page describes steps 2 and 3 in detail.
