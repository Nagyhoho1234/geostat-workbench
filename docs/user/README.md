# User guide

Geostatistics Workbench 0.1.0 (development build). The pages describe the GUI and the `gwb` CLI as they are at tag `m11.1`.

1. [Getting started](getting-started.md): start the program, import data, the project tree, undo, saving `.gwproj` projects.
2. [Data menu](data.md): point, vector and grid import, coordinate reference systems, grid definitions, declustering, normal score, back-transform, indicator model sets, grid export.
3. [Variogram Studio](variogram-studio.md): experimental variograms, variogram maps, model editing and fitting, cross variograms and coregionalization models.
4. [GSLIB Toolbox](gslib-toolbox.md): 49 programs, bound forms, linked/overridden/pinned fields, `.par` import, grid inputs, running programs, results.
5. [Kriging](kriging.md): native 3D, Gridding Studio 2D and GSLIB kt3d (drift, external drift, LVM, blocks), cokriging, indicator kriging, the Gridding Studio 2D methods with Surfer-compatible options, the standard-deviation convention.
6. [Simulation](simulation.md): native SGSIM/SISIM and GSLIB simulators, postsim, reproduction checks.
7. [3D view and charts](view3d.md).
8. [`gwb` command-line reference](cli.md).

Conventions used by every part (angles, ranges, nuggets, grid layout) are in [../conventions.md](../conventions.md). Read §2 (angles) and §3 (variogram model) before comparing numbers with GSLIB, VarioWin or Surfer.

## What is not in the GUI

The gaps found while this guide was first written (wave 4) are closed. What remains:

| Missing | Workaround |
|---|---|
| Gridding Studio's own indicator kriging and cokriging code has no adapter | Analysis > Indicator kriging… (`native.ik3d` / `gslib.ik3d`, [kriging.md](kriging.md#indicator-kriging)) and Analysis > Cokriging… ([kriging.md](kriging.md#cokriging)) cover the methods |
| Categorical IK and soft indicators | GSLIB Toolbox (ik3d) or SISIM + postsim |
| Some GSLIB outputs are not imported (dual3d jackknife, fluvsim side files, anneal files without snapshot counts) | Open them from the run directory; the toolbox names them ([gslib-toolbox.md](gslib-toolbox.md#known-limits)) |

The screenshots in `images/` are generated offscreen by `gw_doc_screenshots` ([../dev/testing.md](../dev/testing.md#user-guide-screenshots)).
