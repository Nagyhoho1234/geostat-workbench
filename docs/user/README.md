# User guide

Geostatistics Workbench 0.1.0 (development build). The pages describe the GUI and the `gwb` CLI as they are at tag `m7`.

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

These gaps were found while writing this guide. Workarounds are given where one exists. Wave 4 closed: grid definition creation and editing, native declustering / normal-score / back-transform dialogs, the indicator model set editor, cross-validation (native), grid export, the std-dev convention switch and the GSLIB folder setting. Milestone `m7` closed: CSV point import, the cross-validation view, import of GSLIB postsim outputs as grids, `.gwpz` open/save, the Binding options of GSLIB forms (sill policy, error-nugget folding, seed) and re-running stale results. The leftovers round added GDAL vector point import and grid import (Data menu, `gwb data import-vector|import-grid`), **Load .par...** in the GSLIB Toolbox (`gwb gslib run --par`) and the Toolbox's Input GridStack picker.

| Missing | Workaround |
|---|---|
| Gridding Studio's indicator kriging adapter | Analysis > Indicator kriging… (`native.ik3d` / `gslib.ik3d`, [kriging.md](kriging.md#indicator-kriging)); cokriging is in Analysis > Cokriging…, [kriging.md](kriging.md#cokriging). The deterministic 2D methods (IDW, minimum curvature, RBF, …) are in Analysis > Grid data… ([kriging.md](kriging.md#other-gridding-studio-2d-methods-grid-data)) |

No screenshots are included. The GUI was not captured for this version.
