# Decision record: geostatistics fusion

This file records your decisions, in the order you made them. It takes precedence over the recommendations in `FUSION_PLAN.md` §8 and `ROADMAP.md` §3 wherever they differ.

## Round 1 (2026-12-27)

| # | Decision | Consequence for the plan |
|---|---|---|
| U1 | **Keep the Statios files in gslib-reborn and reference them.** No removal and no history rewrite. | `sgsim/sgsim2.f` and `sgsim2.inc` stay, with an attribution or reference file. The fused software credits Statios. FUSION_PLAN §4.2 no longer drops them. |
| D1 | **Hybrid.** GSLIB programs run as separate executables driven by `.par` files. Selected methods are native C++. Fortran is never linked into the application. | As planned. |
| D9 | **Isolate the GSLIB code and keep its notices.** | GSLIB executables ship with their notices. Ported routines keep the Stanford notice in their own files. Get legal confirmation before a commercial release. |
| D16 | **No new C++ port.** The existing WinGslib and VarioWin C++ are the two ports, and they must be fused properly. They need one **common interface**, with parameters passed directly between components ("intertwined"): nothing is re-entered by hand. | Replaces the "import selectively and rewrite" approach. Needs an interface design: a shared session/parameter model that VarioWin, the GSLIB toolbox and gridding all read and write. |
| Links | **All four links are required.** (1) A VarioWin-fitted model fills the variogram section of every GSLIB program form. (2) GSLIB outputs (gamv/varmap, realizations) open in VarioWin. (3) Shared data and project: declustering weights and normal scores are shared, and one project holds the VarioWin session and the GSLIB runs. (4) Gridding uses the same model, and GSLIB grids open as normal grids. | Core requirement of the interface design. |
| D19 | **Start now, in parallel** with PR #1 and the Surfer QA. | The fusion repository is started immediately. |
| D3–D5 | **Intel ifx 2025.3.** gfortran was tried before and was a dead end. Install ifx carefully. | The GSLIB build uses ifx, which is what your existing `smoke_test` scripts already expect. **ifx does not support macOS**, so macOS builds come without bundled GSLIB executables unless you decide otherwise. CI needs an ifx install step (Intel publishes one for Windows and Linux). |
| D10 | **A brand-new, separate repository**: a 4th piece of software, independent of gridding-software, gslib-reborn, WinGslib and VarioWin. | The new application is built from copies of all four sources and depends on none of them afterwards. Provenance is recorded per imported file. |

## ifx installation

- **Source:** the Intel oneAPI HPC Toolkit 2025.3.0.378 Windows offline installer. The URL comes from Intel's own CI repository, `oneapi-src/oneapi-ci`.
- **Component:** only `intel.oneapi.win.ifort-compiler` (includes ifx).
- **Visual Studio:** integration is turned off (`NEED_VS20xx_INTEGRATION=0`), so Visual Studio 2026 is not touched.
- **Location:** the default `C:\Program Files (x86)\Intel\oneAPI`. The existing MPI install there is left as it is.

## Round 2 (2026-12-27)

| # | Decision | Consequence |
|---|---|---|
| Name | **Geostatistics Workbench**, repository `geostat-workbench` | New, separate repository. |
| macOS | **gfortran on macOS only**; ifx on Windows and Linux. | macOS gets GSLIB executables built with gfortran. The known gfortran issues (the `dssim.f` syntax error, the `/iaco/` OpenMP mismatch, the `sisim_lm` crash) must be fixed or excluded for macOS. Other platforms are unaffected. |
| D11 | **Statistical parity** for native SGSIM/SISIM. | Exact legacy results come from the GSLIB executables. |
| D12 | **3D from the start.** | Every native component (data model, variogram model, experimental variograms, declustering, kriging, simulation, I/O, views) is designed for 3D now. This is a large scope increase: Gridding Studio's gridding core is 2D, so 3D kriging and 3D grids are new. |
| D6 | **A new unified variogram model** for the Workbench. It covers Gridding Studio (12 types, error and micro nugget), VarioWin (5 types) and GSLIB (`it/cc/aa/ang1-3/anis1-2`), with 3D anisotropy. | Converters to and from all three conventions, with round-trip tests. |
| D7 / D8 | **Both engines and both fitters behind one API.** VarioWin's directional engine and the polar-grid engine share one result type. Powell is the default fitter; VarioWin's Levenberg–Marquardt can be selected. | |
| D14 / D15 | **WinGslib's forms and its 9 Qt Charts views are kept.** | Adds the Qt Charts module as a dependency. |
| D17 / D20 | **Keep the VarioWin sample files**: you confirm you have the right to redistribute them. **Add the Stanford notice** to every C++ file translated from GSLIB Fortran. | |

ifx 2025.3.0 (Build 20251010) is installed: Fortran compiler only, Visual Studio integration off, VS 2026 untouched. Build environment: `vcvars64.bat`, then `compiler\2025.3\env\vars.bat intel64`. A hello-world compile, link and run works.

## Round 3 (2026-12-27), questions from WORKBENCH_PLAN.md

| # | Decision | Consequence |
|---|---|---|
| Qt Charts | **Keep the Charts views now; settle licensing before any release.** | The Charts code stays isolated in its two directories, so a commercial Qt licence or a native replacement remains a contained change. Release blocker: licence. |
| Windows toolchain | **MSVC (VS 2026) with ifx.** Linux: GCC with ifx. macOS: AppleClang with gfortran. | Gridding Studio's libraries must build with MSVC: a test compile on day 3, with clang-cl as the fallback. |
| D13 | **Approved:** copied libraries in `libs/imported/` with their own namespaces, five new `gw_*` libraries, one GUI app, one CLI. | WORKBENCH_PLAN §4 |
| D18 | **No back-flow.** The Workbench diverges freely, and the source repositories stay as they are. | No upstream patch tagging. Provenance records are still kept for licensing. |
| Std-dev | **Surfer convention by default:** the error variance is included in the standard deviation. The current convention (noise-free surface) is available as an option. | Matches Surfer out of the box. Block kriging gets its own investigation. |
| Licence | **Proprietary**, with MIT notices for the WinGslib/VarioWin code, the Stanford notice for GSLIB-derived code, and a Statios reference. | |
| Visibility | **Private GitHub repository.** The Statios files are kept with a reference and left out of installers. | |
| CI ifx | **CI may download Intel's ifx installer** (official URLs pinned to 2025.3), cached between runs. | |

## Round 4 (2026-12-28), release review of the open decisions

| # | Decision | Consequence |
|---|---|---|
| D21 | **GPL is accepted for the Qt Charts views.** Qt Charts is used under GPL-3.0-only. | Replaces the Round 3 "settle licensing before any release" item and closes E8. The Charts code stays in its own directories. THIRD-PARTY-NOTICES lists Qt Charts as a GPL-3.0 part and the package ships the GPL-3.0 text. |
| D22 | **GPL is accepted for the CGAL triangulation.** CGAL's 2D (constrained) Delaunay triangulation packages are used under GPL-3.0-or-later. They are compiled in through the copied Gridding Studio geometry library (gs_geom). | Closes E-P-6. THIRD-PARTY-NOTICES lists CGAL as a GPL part, next to its LGPL support packages, and the package ships the licence texts. |
| D23 | **FLUVSIM is part of GSLIB** and is under the same GSLIB (Stanford) licence. | Closes E7. FLUVSIM is treated exactly like the other GSLIB programs, and every special case is removed from the notices, provenance and docs. |
| D24 | **Qt licence texts ship with the package**: LGPL-3.0 for the Qt modules used under the LGPL, GPL-3.0 for Qt Charts, and Qt's third-party attributions for the shipped modules. | Closes release blocker E-P-5. The texts are installed under licenses/, and tools/package_smoke.ps1 checks that they are there. |
| D25 | **Nothing is pushed to GitHub, and CI does not run, until thorough testing is done.** | E9 and E10 stay parked. No remote, PR or CI run until the user says so. |
| D26 | **The remaining digest items are left to Claude** ("do as you wish"). The choices: keep the native RNG (statistical parity, D11); keep the first-in-data tie rule, with the GSLIB order as an option; keep the VarioWin angle default and its toggle; keep GDAL in the package; keep the QPainter 3D view (VTK later); ZIP-only packaging for now (the installer is chosen at release); keep the other accepted defaults; implement the contained product gaps. | Recorded item by item in open-decisions.md. What is still unresolved is in its "Still open" list. |

GPL-3.0 terms apply to any binary distribution that includes these parts. These records state the user's choice and are not legal advice.

## Round 5 (2026-12-28), integration review

| # | Decision | Consequence |
|---|---|---|
| D27 | **kb2d (and native 2D kriging paths that share the convention) refuses dipping variogram models.** Accepted as is by the user on 2026-12-28 (review finding D-13, docs/review/integration-data.md). | No automatic horizontal section for kb2d: a model with dip or plunge is refused with `gw.convert.not_2d` (conventions.md §3.5). D-13 is closed. |

## Round 6 (2026-12-28), leftovers round (fix/leftovers)

Taken by Claude where the open items left a choice ("do as you wish", D26). Each row names the open item it settles.

| # | Decision | Consequence |
|---|---|---|
| D28 | **Native operations run through the gw_app job functions** (snapshot → compute → commit, plus commit_native), shared by the GUI, `gwb` and re-run. `IOperation`/`IPreparedRun` and schemas/native are not implemented (E-D-3, services M10). | The contract types stay documented as unused; remove them or keep them at the next breaking contract revision (with the normalize_sill_to_one alias, E46). |
| D29 | **Deterministic gridding is a separate contract:** `ServiceKind::Interpolator` / `IInterpolator`, options described by each service and passed as JSON, not `IEstimator` (E-G-10). An anisotropy ratio of 1 is isotropic and passes Gridding Studio's default angle 0. | Additive (contracts-v6 additions, together with `run_notes()` on experimental and map engines, services L1). Cokriging and indicator kriging are not adapted: no cross-variogram object, and indicator kriging would need its own request; native SISIM + postsim cover that workflow. |
| D30 | **Loading a `.par` into a Toolbox form:** fields that describe a project input (data file, its columns, realizations file and nx/ny/nz, transform table) stay linked while the project binds them; every other value becomes an override; output names stay plain values. The whole load is one undo step. | `.par` column numbers refer to the file's own data file, not to the project export. |
| D31 | **Accept model:** accepting a stale object records its inputs' current revisions without bumping its own revision (`accept_dependencies`, one undo step), so results built from it stay fresh (UI L6). | The Model tab's stale label offers the action it names. |
| D32 | **VarioWin settings in Workbench vocabulary** (D-12): `parameter_set` schema_version 2 stores `.vwproj` settings under service ids and run-record keys with GSLIB azimuths; version-1 sets marked `_source: vwproj` are migrated on load. A migrated set has no `variable` key; the dataset's Variable role supplies it. | docs/gwproj-v1.md §3 and §8. Older Workbench builds read schema-2 sets as unknown parameters. |
| D33 | **Variogram Studio jobs:** computations run on a worker thread; an engine that does not check the cancel flag finishes and its result is discarded. Cancelled or failed Studio runs write no RunRecord. A weight set that an engine refuses is dropped in the Studio with a note (`requested_weight_set` recorded); the CLI and re-run still refuse. Polar-map `pairs` are the sector/lag bin's count repeated over its raster cells. | E-WS9-2, services M4/M5, data D-06. |
| D34 | **Vector import takes points only:** line and polygon layers are refused (a centroid is not a sample location) and a mixed layer is refused, not filtered. `Dataset` gets no CRS field in this round; the importer reports the CRS. | Adding a CRS field changes the C2 contract and the codec; left for when a CRS-aware workflow exists. |
| D35 | **Band metadata is a free-text map** band name → note on `Grid` (`band_notes`), stored in the .gwgrid header; the object payload carries an informative copy that is not read back (UI M3). | Kriged grids name the std-dev convention on their bands; imported grids name their source file. |
| D36 | **Native run-parameter codecs stay in gw_app** (D-20): one writer and one reader, guarded by a write-then-parse test, rather than one codec per struct in gw_engines, which would move re-run compatibility rules into the engine contract. | D-20 is closed as decided, not as changed. |
| D37 | **Stress tests** carry the `stress` label (CMake helper flag `STRESS`), stay in the default ctest run without the `unit` label (outside the `-L "unit\|imported"` gate), stay under about a minute each and scale with `GW_STRESS_SCALE`. **User-guide screenshots** are generated only by `gw_doc_screenshots` (offscreen) and committed as palette PNGs. | E-D-7, E-D-1; docs/dev/testing.md. |

## Still open

- Visual Studio version on CI runners (VS 2022 is fine if GitHub doesn't offer VS 2026). Parked with CI (D25).
