# Geostatistics Workbench

A desktop application and a command-line tool for 2D and 3D geostatistics: data, declustering and transforms, experimental variograms, variogram modelling, kriging, simulation, and checks on the results. It is built from copies of four existing codebases:

| Source | What the Workbench takes from it |
|---|---|
| **Gridding Studio** | 2D kriging and gridding (validated against Surfer), the polar-grid variogram engine, the Powell fitter, grid I/O |
| **VarioWin** | Directional variograms, cell and polygon declustering, normal scores, the Levenberg–Marquardt fitter, the Variogram Studio tabs |
| **WinGslib** | The schema-driven GSLIB program forms, `.par` reading and writing, the process runner, the Qt Charts views |
| **GSLIB** (gslib-reborn) | 49 Fortran programs, built with Intel ifx and run as separate executables |

All parts read and write one project model, so datasets, weights, normal-score tables, variogram models and grids pass between them without being typed in again. A model fitted in the Variogram Studio fills the variogram section of every GSLIB form; GSLIB outputs come back as project objects.

## Status

Version 0.1.0, development. Milestone `m7` is done (header contracts `contracts-v4`). Not released.

What works (Windows, MSVC build):

- GeoEAS and CSV point import, VarioWin `.vwproj` import, `.gwproj` projects (and packed `.gwpz` copies) with undo/redo; re-run of stale results.
- Variogram Studio: experimental variograms (four engines), variogram maps, model editing, auto-fit (Powell, Levenberg–Marquardt).
- GSLIB Toolbox: 58 program schemas with role bindings, linked/overridden/pinned fields, runs with live console, results imported as objects.
- Data menu: grid definitions, declustering, normal score, back-transform, indicator model sets, grid export.
- Kriging: native 3D kriging, Gridding Studio 2D kriging, GSLIB kt3d; cross-validation with a result view.
- Simulation: native SGSIM and SISIM, GSLIB sgsim/sisim and the other GSLIB simulators, native postsim and GSLIB postsim import, variogram and histogram reproduction checks.
- A 3D view (slices, voxel block, cutaway) and 2D chart views.
- `gwb`, a CLI for GSLIB runs, CSV import, grids, native kriging, declustering, normal score, export and re-running stale results on a project.
- `GeostatWorkbench --self-test` and `gwb self-test` check an installation without opening a window.

Known gaps (for example GDAL vector import, `.par` import, Gridding Studio 2D methods other than kriging) are listed in [docs/user/](docs/user/README.md#what-is-not-in-the-gui-yet); open decisions in [docs/open-decisions-digest.md](docs/open-decisions-digest.md).

## Build quick start

### Windows (MSVC + ifx): the tested platform

Requirements:

- Visual Studio 2026 (MSVC, `cl.exe`), CMake ≥ 3.28, Ninja
- Qt 6.8.3 `msvc2022_64` with Qt Charts
- vcpkg (manifest mode; `vcpkg.json` lists the libraries)
- Intel ifx 2025.3, only if you build the GSLIB executables yourself

The presets read four environment variables:

| Variable | Meaning | Example |
|---|---|---|
| `VCPKG_ROOT` | vcpkg checkout | `C:\gw\vcpkg` |
| `GW_VCPKG_INSTALLED` | vcpkg installed tree | `C:\gw\vcpkg_installed` |
| `GW_QT_DIR` | Qt prefix | `C:\Qt\6.8.3\msvc2022_64` |
| `GW_BUILD_ROOT` | parent of the build directories | `C:\gw\build` |

From a `cmd` prompt:

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set VCPKG_ROOT=C:\gw\vcpkg
set GW_VCPKG_INSTALLED=C:\gw\vcpkg_installed
set GW_QT_DIR=C:\Qt\6.8.3\msvc2022_64
set GW_BUILD_ROOT=C:\gw\build
cmake --preset msvc-release -DGW_GSLIB_BIN_DIR=C:/path/to/gslib/bin
cmake --build --preset msvc-release
ctest --preset msvc-release
```

- `msvc-release` installs the vcpkg dependencies from the manifest (a cold GDAL/CGAL build takes a long time). `msvc-local` uses an existing installed tree and skips the manifest install. `msvc-debug` is a Debug build.
- `GW_GSLIB_BIN_DIR` points at prebuilt GSLIB executables. Without it, `GW_BUILD_GSLIB=AUTO` builds them from `third_party/gslib` when a Fortran compiler is found; set `GW_BUILD_GSLIB=OFF` to skip GSLIB. Building GSLIB on its own: [third_party/gslib/README.md](third_party/gslib/README.md).
- Qt's `bin` directory must be on `PATH` to run the programs. The outputs are in `%GW_BUILD_ROOT%\<preset>\bin`: `GeostatWorkbench.exe` (GUI) and `gwb.exe` (CLI).

Verified on this machine: `cmake --list-presets` and `cmake --preset msvc-local` configure; the GUI, `gwb` and the test suite (1033 CTest tests) are built in the `msvc-local` tree.

### Linux and macOS: untested

Presets `linux-gcc`, `asan` (Linux) and `macos-clang` exist, and `.github/workflows/ci.yml` describes jobs for Ubuntu 24.04 (GCC 14 + ifx) and macOS 15 (AppleClang + Homebrew gfortran). **None of them has been run:** the code has never been compiled on Linux or macOS, and CI has not been enabled. Expect fixes to be needed. On macOS, GSLIB is built with gfortran and `sisim_lm` is excluded.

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
docs/               plan, decisions, conventions, formats; user/ and dev/ guides
```

## Documentation

- User guide: [docs/user/](docs/user/README.md)
- Developer guide: [docs/dev/](docs/dev/README.md)
- Plan and decisions: [docs/plan.md](docs/plan.md), [docs/decisions.md](docs/decisions.md), [docs/open-decisions.md](docs/open-decisions.md)
- Conventions (angles, ranges, nuggets, grids): [docs/conventions.md](docs/conventions.md)

## License

The Workbench is **proprietary**. Its own license text is not issued yet; until then the LessStrict Proprietary Software License applies to code not covered by a component notice. See [LICENSE](LICENSE).

Component licenses:

| Component | License | Text |
|---|---|---|
| Gridding Studio code | LessStrict Proprietary Software License | `libs/imported/gs_core/LICENSE` |
| WinGslib code | MIT | `libs/imported/wg_core/LICENSE` |
| VarioWin code | MIT | `libs/imported/vw_core/LICENSE` |
| GSLIB programs and C++ translated from GSLIB | Stanford University notice | `third_party/gslib/NOTICE` |
| Statios `sgsim2.*` (reference only, never built or packaged) | Statios notice | `third_party/gslib/STATIOS-REFERENCE.md` |
| Qt 6 Core, Gui, Widgets, Svg, platform plugins | LGPL-3.0-only (unmodified DLLs) | `LICENSES/LGPL-3.0-only.txt`, `LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt` |
| Qt Charts (chart views of the GUI) | GPL-3.0-only | `LICENSES/GPL-3.0-only.txt` |
| CGAL 2D triangulation packages (compiled in through `gs_geom`) | GPL-3.0-or-later | `LICENSES/GPL-3.0-or-later.txt` |

Every imported file is listed in `PROVENANCE.json` with its source, commit and hash; `python tools/check_provenance.py` verifies the records.

The package carries `THIRD-PARTY-NOTICES.txt` and a `licenses/` folder generated at install time (`packaging/collect_licenses.cmake`); the licence texts it copies are committed under `LICENSES/`.
