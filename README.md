# Geostatistics Workbench

A desktop application and a command-line tool for 2D and 3D geostatistics: data, declustering and transforms, experimental variograms, variogram modelling, kriging, simulation, and checks on the results. It fuses **gslib-reborn** (the GSLIB programs), the **WinGslib heritage** and the **VarioWin heritage** code, with Gridding Studio's gridding code, into one product built from copies of the four codebases (D10, D16):

| Source | What the Workbench takes from it |
|---|---|
| **Gridding Studio** | 2D kriging and gridding methods (validated against Surfer), the polar-grid variogram engine, the Powell fitter, grid I/O, CRS handling |
| **VarioWin heritage** | Directional variograms, cell and polygon declustering, normal scores, the Levenberg–Marquardt fitter, the Variogram Studio tabs |
| **WinGslib heritage** | The schema-driven GSLIB program forms, `.par` reading and writing, the process runner, the Qt Charts views |
| **gslib-reborn** | 49 GSLIB Fortran programs, built with Intel ifx (Windows) or gfortran (Linux, macOS) and run as separate executables driven by `.par` files |

All parts read and write one project model, so datasets, weights, normal-score tables, variogram models and grids pass between them without being typed in again. A model fitted in the Variogram Studio fills the variogram section of every GSLIB form; GSLIB outputs come back as project objects.

## Status

Version 0.1.0, development, not released. Last milestone: tag `m11.1` (see [CHANGELOG.md](CHANGELOG.md)). Nothing is pushed and CI does not run until the user decides (D25).

Features:

- **Data**: GeoEAS, CSV and GDAL vector point import, grid import (Surfer `.grd`, GeoTIFF, ESRI ASCII, VTK, GeoEAS), VarioWin `.vwproj` import; grid definitions, cell and polygon declustering, normal score and back-transform, indicator model sets; grid export (GeoEAS, Surfer 7, GeoTIFF, ESRI ASCII, VTK).
- **Coordinate reference systems**: datasets and grids carry a CRS label (EPSG, WKT, PROJ string), results inherit it, import and export read and write it; nothing is reprojected (D47).
- **Variogram Studio**: experimental variograms and maps from four engines (VarioWin directional, Gridding Studio polar grid, native gridded, GSLIB gamv/varmap), model editing, Powell and Levenberg–Marquardt fitting, cross variograms and LMC fitting (Goulard–Voltz), on a worker thread.
- **One request, two engines**: kriging, cokriging, indicator kriging and simulation each take one request that a native C++ service or the GSLIB program runs (`gwb services` lists them; native is the default).
- **Kriging**: native 3D (`native.krige3d`), Gridding Studio 2D (`gs.kriging2d`) and GSLIB kt3d; simple, ordinary, universal (linear/quadratic drift), external drift and locally varying mean; point and block kriging (Surfer block rule as an option); cross-validation; Surfer std-dev convention by default. Cokriging (`native.cokrige3d` / `gslib.cokb3d`, full or collocated, LMC or Markov model 1). Indicator kriging (`native.ik3d` / `gslib.ik3d`, full or median IK, one probability band per cutoff).
- **Simulation**: native SGSIM and SISIM, GSLIB sgsim/sisim and the other GSLIB simulators; postsim (native and GSLIB); variogram and histogram reproduction checks.
- **Gridding Studio 2D methods** (Analysis > Grid data, `gwb grid data`): IDW, modified Shepard, minimum curvature, RBF, natural and nearest neighbour, moving average, polynomial and local polynomial regression, triangulation, with opt-in Surfer-compatible options (D48).
- **GSLIB Toolbox**: 49 programs (58 schemas) with role bindings to project objects, linked/overridden/pinned fields, `.par` import, grid inputs, live console; outputs come back as project objects.
- **3D view** (slices, voxel block, cutaway) and 2D chart views.
- **`gwb` CLI**: `gslib`, `data`, `grid`, `krige`, `cokrige`, `ik`, `lmc fit`, `simulate`, `vario`, `fit`, `declus`, `nscore`, `export`, `project`, `services`, `self-test` ([docs/user/cli.md](docs/user/cli.md)).
- **Projects**: `.gwproj` folders and packed `.gwpz` files, undo/redo, run records, staleness and re-run of stale results.

Tests: 1395 CTest tests on Windows, 1390 on Linux and on macOS, all passing (at `m11.1`: 1394 and 1389; the macOS port added one test case). What is still open: [docs/open-decisions.md](docs/open-decisions.md#still-open).

## Platforms

| Platform | Toolchain | State |
|---|---|---|
| Windows x64 | MSVC (VS 2026) + Intel ifx 2025.3, Qt 6.8.3, vcpkg | Verified: full build, ctest, ZIP package |
| Linux x64 | GCC 13 + gfortran 13, Qt 6.8.3 (aqtinstall), apt packages | Verified on Ubuntu 24.04 (WSL 2): full build, ctest (C and de_DE locales), ASan/UBSan, `.tar.gz` package |
| macOS arm64 | Apple clang 17 + Homebrew gfortran 16, Qt 6.8.3 (aqtinstall), Homebrew packages (`macos-clang` preset) | Verified on macOS 26.2 (Apple Silicon), binaries built for macOS 15.0 and newer (D53): full build, ctest (C and de_DE locales), `.tar.gz` package with an unsigned `.app` |

## Build quick start

- Windows: [docs/dev/windows.md](docs/dev/windows.md). In short, from a VS x64 prompt with `VCPKG_ROOT`, `GW_VCPKG_INSTALLED`, `GW_QT_DIR` and `GW_BUILD_ROOT` set: `cmake --preset msvc-release`, `cmake --build --preset msvc-release`, `ctest --preset msvc-release`.
- Linux: [docs/dev/linux.md](docs/dev/linux.md) (`linux-gcc` and `asan` presets).
- macOS: [docs/dev/macos.md](docs/dev/macos.md) (`macos-clang` preset).
- GSLIB on its own: [third_party/gslib/README.md](third_party/gslib/README.md).

## Repository layout

```text
apps/workbench/     GUI executable (GeostatWorkbench)
apps/gwb/           CLI executable (gwb)
libs/imported/      copied code, original namespaces: gs_* (Gridding Studio), vw_* (VarioWin), wg_* (WinGslib)
libs/gw_model/      project model, variogram model and converters, .gwproj persistence (Qt-free)
libs/gw_engines/    service interfaces and registry, adapters around the copied engines (Qt-free)
libs/gw_estim/      native 3D kriging, SGSIM, SISIM, postsim (Qt-free)
libs/gw_gslib/      GSLIB binder, run orchestrator, output importers (Qt Core)
libs/gw_app/        register_all_services: one service registration for GUI and CLI
libs/gw_ui/         Qt Widgets/Charts: shell, Variogram Studio, Toolbox, dialogs, views
schemas/gslib/      GSLIB program schemas with role bindings
third_party/gslib/  GSLIB Fortran sources (separate CMake project)
tests/              unit, imported, oracle, parity, links, contracts
tools/              check_provenance.py, generate_gslib_oracle.py, import_snapshot.py
docs/               plan, decisions, conventions, formats; user/, dev/, validation/, review/
```

## Documentation

- User guide: [docs/user/](docs/user/README.md)
- Developer guide: [docs/dev/](docs/dev/README.md)
- Plan and decisions: [docs/plan.md](docs/plan.md), [docs/decisions.md](docs/decisions.md) (D1–D52), [docs/open-decisions.md](docs/open-decisions.md) ([digest](docs/open-decisions-digest.md))
- Validation against Surfer, Gridding Studio and GSLIB: [docs/validation/](docs/validation/README.md)
- Review rounds: [docs/review/](docs/review/README.md)
- Changes per milestone: [CHANGELOG.md](CHANGELOG.md)
- Conventions (angles, ranges, nuggets, grids): [docs/conventions.md](docs/conventions.md)

## Licence

The Workbench is free software under the **GNU General Public License, version 3 or later** (GPL-3.0-or-later, D52). See [LICENSE](LICENSE) and, for the component list, [NOTICE](NOTICE).

The applications link Qt Charts (GPL-3.0-only, D21) and CGAL's 2D triangulation (GPL-3.0-or-later, D22). Because Qt Charts is GPL-3.0-only, the combined work and every binary built from this repository are in practice distributed under GPL-3.0 (version 3 only); the "or later" option applies to the Workbench's own source. The package carries `THIRD-PARTY-NOTICES.txt` and a `licenses/` folder generated at install time (`packaging/collect_licenses.cmake`, headers in `packaging/THIRD-PARTY-NOTICES.header*.txt`); the texts are committed under `LICENSES/`.

| Component | Licence | Text |
|---|---|---|
| Gridding Studio code (`libs/imported/gs_*`) | GPL-3.0-or-later, relicensed by its copyright holder (upstream Gridding Studio is licensed separately) | `libs/imported/gs_core/LICENSE` |
| WinGslib code | MIT | `libs/imported/wg_core/LICENSE` |
| VarioWin code | MIT | `libs/imported/vw_core/LICENSE` |
| GSLIB programs (FLUVSIM included, D23) and C++ translated from GSLIB | Stanford University notice | `third_party/gslib/NOTICE` |
| Statios `sgsim2.*` (reference only, never built or packaged) | Statios notice | `third_party/gslib/STATIOS-REFERENCE.md` |
| Qt 6 Core, Gui, Widgets, Svg, platform plugins | LGPL-3.0-only (unmodified libraries) | `LICENSES/LGPL-3.0-only.txt`, `LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS*.txt` |
| Qt Charts (chart views of the GUI) | GPL-3.0-only | `LICENSES/GPL-3.0-only.txt` |
| CGAL 2D triangulation packages (compiled in through `gs_geom`) | GPL-3.0-or-later | `LICENSES/GPL-3.0-or-later.txt` |

Every imported file is listed in `PROVENANCE.json` with its source, commit and hash (716 entries); `python tools/check_provenance.py` verifies the records. These records state the user's choices and are not legal advice.
