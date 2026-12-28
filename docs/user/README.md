# User guide

Geostatistics Workbench 0.1.0 (development build). The pages describe the GUI and the `gwb` CLI as they are at tag `i3`, plus the wave-4 additions (Data menu, `gwb grid/krige/declus/nscore/export`, std-dev convention switch, GSLIB folder setting).

1. [Getting started](getting-started.md): start the program, import data, the project tree, undo, saving `.gwproj` projects.
2. [Data menu](data.md): grid definitions, declustering, normal score, back-transform, indicator model sets, grid export.
3. [Variogram Studio](variogram-studio.md): experimental variograms, variogram maps, model editing and fitting.
4. [GSLIB Toolbox](gslib-toolbox.md): bound forms, linked/overridden/pinned fields, running programs, results.
5. [Kriging](kriging.md): native 3D, Gridding Studio 2D and GSLIB kt3d; the standard-deviation convention.
6. [Simulation](simulation.md): native SGSIM/SISIM and GSLIB simulators, postsim, reproduction checks.
7. [3D view and charts](view3d.md).
8. [`gwb` command-line reference](cli.md).

Conventions used by every part (angles, ranges, nuggets, grid layout) are in [../conventions.md](../conventions.md). Read §2 (angles) and §3 (variogram model) before comparing numbers with GSLIB, VarioWin or Surfer.

## What is not in the GUI yet

These gaps were found while writing this guide. Workarounds are given where one exists. Wave 4 closed: grid definition creation and editing, native declustering / normal-score / back-transform dialogs, the indicator model set editor, cross-validation (native), grid export, the std-dev convention switch and the GSLIB folder setting.

| Missing | Workaround |
|---|---|
| CSV/GDAL vector import | None (GeoEAS only) |
| Viewing a cross-validation result | The Krige dialog's Cross-validate creates a `CrossValidation` object (summary in the run record); there is no plot or table view of it yet |
| Importing GSLIB postsim outputs as grids | Use the native Postsim dialog |
| `.gwpz` single-file projects, `.par` file import | None (the library supports them; there is no menu entry) |
| Sill policy and error-nugget folding for GSLIB forms | Override the affected fields by hand; `gwb` has `--rescale-sill`, `--sill-as-is`, `--fold-error-nugget` |
| "Re-run with current inputs" for stale results | Run the operation again by hand |
| Gridding Studio's other 2D methods (IDW, minimum curvature, RBF, …) | None; only kriging is exposed |

No screenshots are included. The GUI was not captured for this version.
