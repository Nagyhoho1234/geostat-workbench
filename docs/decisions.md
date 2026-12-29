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

## Round 7 (2026-12-28), leftovers round 2 (fix/leftovers)

The items the leftovers round left open, implemented at the user's request.

| # | Decision | Consequence |
|---|---|---|
| D38 | **Gridded GSLIB inputs are a closed `grid_inputs` role** (review UI M5): a named slot per gridded file (`bindings.grid_inputs[] = {slot, file, column?, when?, all_bands?, surface?, missing?, explicit?}`) bound to a project Grid band, GridStack realization or Dataset column, with no default object. The stager writes GeoEAS in GSLIB order (x fastest); a geometry mismatch or a NaN node (unless the schema gives `missing`) refuses the run, nothing is resampled. Sources are recorded as run inputs with their revision. | Bound: kt3d extfl, sgsim/sgsim_fc lvmfl, cokb3d/newcokb3d secfl and lvmfl, postik distin, sisim_lm prmfl, sasim secfl (one layer when vertAvgFlag = 1), anneal training image, pfsim ccdf; anneal/pfsim realizations and (opt-in, `explicit`) the trans input come from a GridStack. postik, pfsim and trans results are imported on that geometry. kRoleCount 26 -> 30 (additive C5 change). |
| D39 | **`.par` sequence entries may carry `"when"`** (the §4 grammar of schema-grammar.md), honoured by ParFile, `write_par_text` and `.par` import, so conditional blocks are modelled without new kinds (item 5). | The cokb3d/newcokb3d residual variogram block is read only when imodel = 2, as in cokb3d.f readparm: the MM1 fixture was right and the schema wrong; it now imports and round-trips. GW-ADAPT in wg_core ParFile/ProgramSchema. |
| D40 | **External drift and locally varying mean go through the kriging request** (services M10): the drift source is a Grid band or a node Dataset column (binding `drift`, `drift_band`; data column `external_drift_variable`), recorded and re-read on re-run. kt3d.f carries a GW-ADAPT that restores GSLIB ktype 2/3 (the bundled source returned -999 for KED and never added the local mean back). A drift Grid with another geometry is sampled at the containing cell by `native.krige3d` (run note) and refused by kt3d; data without a drift value are skipped by every engine. | `gs.kriging2d` does KED without trend terms and refuses LVM. The GSLIB executables must be rebuilt from this source (the shared m9 build predates the fix; the final ctest uses a build of this worktree). |
| D41 | **A service simulation is recorded only when it succeeds** (item 4): realizations are written to `runs/.staging/<uuid>/`; on success `Project::begin_staged_run` renames the folder to `runs/<id>/` and the GridStack is added and the run finished in one step. Failed or cancelled runs leave no record and no folder; leftover staging folders are removed on open and save. The run log stays append-only and outside undo (plan §2.3): undo removes the GridStack, the record stays. | Toolbox GSLIB program runs still record failures, because their record keeps the `.par` and console output for diagnosis. `native.postsim` writes no files and keeps its order. |
| D42 | **The coregionalization model is stored as an LMC** (item 3, UI M6): shared basic structures with one n x n sill matrix each plus micro and error nugget matrices (`coregionalization_model` schema 2; schema-1 files migrate, a schema-1 model that is not an LMC loads unchanged and is refused when used). A non-PSD model is never auto-fixed; PSD projection happens only inside fitting (Goulard-Voltz, `nearest_psd`). | `validate()` gives one detail code per refusal. Cross variograms come from `vw.directional` (gamv ivtype 2, natively) or `gslib.gamv`; `gwb lmc fit` and the Studio Coregionalization tab fit and edit it. |
| D43 | **Cokriging is a service kind `cokriger`** with `native.cokrige3d` (default) and `gslib.cokb3d` behind one request (full or collocated, LMC or MM1; simple, ordinary, ordinary-traditional). Native reports the true cokriging variance; cokb3d's variance convention is reproduced only in the GSLIB-compatible mode used by the parity tests. `gslib.cokb3d` refuses an LMC that cokb3d's own single-precision check rejects (it would stop at a y/n prompt) instead of patching cokb3d. | Analysis > Cokriging..., `gwb cokrige`; the user switches to `native.cokrige3d` for such models. D28 is unchanged: cokriging uses the gw_app job steps. |
| D44 | **D29 kept for indicator kriging:** Gridding Studio's grid_indicator (OIK/SIK, order relations, probability/E-type/quantile) gets no adapter in this round. Neither IInterpolator (no model input, one band) nor IEstimator (one VariogramModel) can carry an IndicatorModelSet and multi-band ccdf output without an additive contract change, estimated at 4-6 hours with its GUI and ik3d validation, so it is not cheap. | Indicator kriging stays available through the GSLIB Toolbox (ik3d, postik, now with Grid inputs) and SISIM + postsim. A later round may add an `indicator_models` input and multi-band output, validated per cutoff against ik3d. |
| D45 | **MSVC executable links go through `cmake/gw_link_retry.cmake`**, which retries only LNK1235, up to 2 times, and passes every other error and exit code through (`GW_LINK_RETRY=OFF` disables it). /Z7 and the link pool of 8 stay (E45). | The root cause is not proven; see E45 for what was ruled out. `test_gw_build_graph` guards the build graph (one writer per static library, every link ordered after its libraries). |

## Round 8 (2026-12-29), Surfer differences, GSLIB outputs, LNK1235 (fix/gs-diffs)

E-V-7 / E11, E18 / D38 and E45, implemented at the user's request. The lead decided each item.

| # | Decision | Consequence |
|---|---|---|
| D48 | **Surfer differences of the copied gs_gridding are fixed in the Workbench copy as opt-in GW-ADAPT behaviours; Gridding Studio's results stay the default** (E-V-7, E11; no back-flow, D18). RBF: `RbfConfig::polynomial` (None / Constant / Linear) and `r_squared_rule` (GriddingStudio / Surfer); `gs.rbf` `surfer_compatible` selects Surfer's term per kernel (constant for MQ and IMQ, linear for multilog, natural cubic, TPS) and its automatic R² (data-extent diagonal² / (25 n), two significant digits). Natural neighbour: `NatNeighConfig::hull_margin_cells` = 0.4 (`gs.natural_neighbour` `surfer_compatible`) blanks nodes within 0.4 × min(dx, dy) of the hull, as Surfer. Minimum curvature: `MinCurvatureConfig::outside_data = ExtendGrid` (`gs.min_curvature` `use_outside_data`, named so because it does not reproduce Surfer) solves on a lattice extended to every datum and crops it. Sector ties (V-F3): no change. | Surfer parity is the default nowhere: for RBF and natural neighbour Gridding Studio's results are mathematically sound (plain interpolant, plain Sibson inside the hull) and existing records keep their meaning (a missing option resolves to false); for minimum curvature the option is only a partial match. Reproduced to ~1e-9 of the z-range: all 10 stored RBF cases (5 kernels, anisotropy, automatic R²) and the blank masks of 5 natural-neighbour cases. Still open (docs/validation/findings.md): natural-neighbour values near the hull (V-F9), the minimum-curvature solver itself (V-F5: 6.45 from Surfer even with every datum on a node), sector-boundary ties (V-F3: no deterministic rule reproduces Surfer, best 116/121). New Surfer cases: tools/validation/surfer_cases/gsdiff.json; fixtures tests/parity/surfer/data_methods; tests test_parity_surfer_methods, test_gw_engines_gs (test_gs_surfer_compat.cpp). |
| D49 | **GSLIB outputs outside GeoEAS are imported only where their layout is fully determined** (E18 leftovers of D38): additive output keys `headerless` (grid file with no header: nx·ny·nz values in GSLIB order), `stratigraphic_z` (realizations with x/y from the grid binding and Z = nz layers of 1/nz, a relative stratigraphic position in [0, 1)) and `snapshots` (`{interval, iterations}`: a realization that ran K iterations has (K−1)/interval + 1 snapshots, K counted from the console; only the last one, the final image, is imported), plus `unimported[] = {field, when?, note}` for files that stay in the run directory. dual3d koption 0 becomes a Grid (`estimate`), fluvsim a facies GridStack with the stratigraphic Z said in the run notes and the object name, anneal a GridStack of final images on the input stack's geometry. | The dual3d jackknife output (rows tied to the plain file `jackfl`) and the fluvsim geometry, proportion and well files are not imported; the toolbox names them in amber above the form and in RunRecord::notes. An anneal run whose console does not give the snapshot counts (more than one realization, reportInterval < maxIterations) keeps its file, with a note. A fluvsim GridStack's Z does not match physical-Z objects (no elevation datum). C5 grammar change is additive; `docs/schema-grammar.md` §5.2 and §5.4; tests `test_gslib_e18.cpp`, `test_gslib_e18_live.cpp`. |

## Still open

- Visual Studio version on CI runners (VS 2022 is fine if GitHub doesn't offer VS 2026). Parked with CI (D25).
