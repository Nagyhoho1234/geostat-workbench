# User guide

Geostatistics Workbench 0.1.0 (development build). The pages describe the GUI and the `gwb` CLI as they are at tag `i3`.

1. [Getting started](getting-started.md): start the program, import data, the project tree, undo, saving `.gwproj` projects.
2. [Variogram Studio](variogram-studio.md): experimental variograms, variogram maps, model editing and fitting.
3. [GSLIB Toolbox](gslib-toolbox.md): bound forms, linked/overridden/pinned fields, running programs, results.
4. [Kriging](kriging.md): native 3D, Gridding Studio 2D and GSLIB kt3d; the standard-deviation convention.
5. [Simulation](simulation.md): native SGSIM/SISIM and GSLIB simulators, postsim, reproduction checks.
6. [3D view and charts](view3d.md).
7. [`gwb` command-line reference](cli.md).

Conventions used by every part (angles, ranges, nuggets, grid layout) are in [../conventions.md](../conventions.md). Read §2 (angles) and §3 (variogram model) before comparing numbers with GSLIB, VarioWin or Surfer.

## What is not in the GUI yet

These gaps were found while writing this guide. Workarounds are given where one exists.

| Missing | Workaround |
|---|---|
| Creating or editing a grid definition (`GridDef`) | None in the GUI or in `gwb`. GSLIB programs run from the Toolbox with the grid fields typed in, but the native Krige and Simulate dialogs need a grid definition object, so they cannot be used on a project made in the GUI. This is the most serious gap |
| Creating an indicator model set (needed by native SISIM) | None in the GUI. GSLIB sisim/ik3d copy the active model to every cutoff, with a warning |
| Native declustering and normal-score dialogs | Use GSLIB `declus` and `nscore` in the Toolbox; their outputs become a weight set and a transform table |
| Cross-validation | GSLIB `kt3d` with `koption` = 1 in the Toolbox |
| Grid export (GRD, GeoTIFF, VTK) and CSV/GDAL vector import | None |
| `.gwpz` single-file projects, `.par` file import | None (the library supports them; there is no menu entry) |
| Choice of the standard-deviation convention | None; the Surfer convention is always used in the GUI. See [kriging](kriging.md#standard-deviation-convention) |
| Sill policy and error-nugget folding for GSLIB forms | Override the affected fields by hand; `gwb` has `--rescale-sill`, `--sill-as-is`, `--fold-error-nugget` |
| GSLIB executable directory setting | Environment variable `GW_GSLIB_BIN_DIR`, or the config file (see [GSLIB Toolbox](gslib-toolbox.md#gslib-executables)) |
| "Re-run with current inputs" for stale results | Run the operation again by hand |
| Gridding Studio's other 2D methods (IDW, minimum curvature, RBF, …) | None; only kriging is exposed |

No screenshots are included. The GUI was not captured for this version.
