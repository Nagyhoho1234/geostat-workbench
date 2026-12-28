# Decisions to settle at the end (after all waves)

The user said "implement all waves automatically" (2026-12-28). Items below were decided
provisionally by the lead (the default is marked) and need the user's confirmation before release.
Agents append new items here; the lead keeps this list current.

| # | Item | Provisional choice | Raised by |
|---|------|--------------------|-----------|
| E1 | Contract deviations C2 (closed variant object store, caller-chosen ids, dependencies stored once per object in Project, results.hpp) | accepted as drafted | contracts |
| E2 | C3: GS/VarioWin converters implemented in gw_engines, not gw_model; refusal codes in conventions.md §3.5 | accepted as drafted | contracts |
| E3 | C4: three-phase operations (prepare/compute/commit); block kriging adds no error nugget, records a note | accepted as drafted | contracts |
| E4 | C5: new binding keys (per_cutoff, secondary_*/residual_*, cutoffs.count), `when` grammar, strict schema | accepted as drafted | contracts |
| E5 | gamv dip sign | settle with an oracle case (WS2) | plan |
| E6 | sisim_lm upstream defects (allocatable primn, REAL index) | fix as GW-ADAPT | WS2 |
| E7 | FLUVSIM licence (no notice, published separately) | flagged in NOTICE; legal review | WS2 |
| E8 | Qt Charts licence (GPL/commercial) | keep for now | decisions |
| E9 | CI: macOS minutes (10x billing), 10 GB cache limit, push/run CI at all | parked until all waves done | WS1 |
| E10 | VS 2026 integration of ifx 2025.3 on CI runners | unverified | WS1 |
| E11 | Block kriging difference vs Surfer (up to 0.13), minimum curvature, RBF, natural-neighbour hull edges | Surfer QA phases B-F | Surfer QA |
| E12 | Merge PR #1 and push quick-wins PR #2 of gridding-software | waiting for the user | gridding |
| E13 | gamv dip sign: positive dip = up (+z) along azimuth (settled by oracle) | settled; confirm | WS2 |
| E14 | GSLIB cova3 power model γ = cmax − cc·h^aa (omits nugget/other sills, can go negative) — kept in fixtures; native code follows the method, not this quirk | keep fixture as-is, document | WS2 |
| E15 | sisim_lm and macOS gfortran build untested (no gfortran here) | test on CI at the end | WS2 |
| E16 | Oracle fixture tolerance: 1 unit in last printed digit, 1e-4 rel for summaries | accepted | WS2 |
| E17 | GSLIB Toolbox config at <GenericConfigLocation>/GeostatWorkbench/gslib-toolbox.json; empty path = bundled <app>/gslib | accepted | WS3 |
| E18 | Unbound outputs: dual3d (no header), fluvsim (Z axis), nx/ny/nz-only grids; iksim binds lower limit only | accepted | WS3 |
| E19 | Process-tree cancel on Linux/macOS untested | test on CI at the end | WS3 |
| E20 | test_golden_par_roundtrip needs proprietary Statios/ tree — skipped | keep skipped | WS3 |
| E21 | C3 CCRs from WS5: promote par_variogram.hpp to public include; split normalize_sill_to_one into require_unit_sill / rescale_to_unit_sill; document LMC layout | applied in contracts-v2 (I1); normalize_sill_to_one kept as deprecated alias of rescale_to_unit_sill until contracts-v3; require_unit_sill tolerance 1e-6 | WS5 |
| E22 | VarioWin: anisotropic Power/Linear refused; VarioWin Nugget-type structure dropped with warning | accepted | WS5 |
| E23 | GS Nugget component → nugget_micro; kb2d refuses HoleEffectCos | accepted | WS5 |
| E24 | Practical range: RationalQuadratic √19·A (95%), Wave/HoleEffectCos = A; GS angles reduced to [0,180) | accepted | WS5 |
| E25 | Parity skipped for models with >1 power structure (GSLIB quirk) | accepted | WS5 |
| E26 | New bounded Powell fitter (GS Powell not separable from its objective); Powell keeps nugget_error fixed | accepted | WS7a |
| E27 | Polar grid: fixed bins [k·lag,(k+1)·lag), lag_tol ignored; 3D datasets and weights refused | accepted | WS7a |
| E28 | Kriging adapter: max_data ≥ n → global solve; block kriging = GS 3×3 rule; error nugget only for point kriging | accepted | WS7a |
| E29 | vcpkg GDAL features png, expat, netcdf, openjpeg (4 gs_io tests fail without them) | added at I1 together with gif, hdf5, jpeg: with only the four, 3 gs_io tests still failed (JPEG/GIF export, HDF5 round-trip); all build in vcpkg | WS7a |
| E30 | Rename emits Modified without bumping revision; revisions never reused after undo; saves keep removed realization files for undo | accepted | WS6 |
| E31 | .vwproj import: vector datasets skipped; settings stored as ParameterSets, not recomputed | accepted | WS6 |
| E32 | C2 CCRs from WS6: public gw/model/geoeas.hpp; BecameStale → StalenessChanged (or add BecameFresh); document rename/revision rule; unsaved-project runs directory | applied in contracts-v2 (I1): StalenessChanged (both directions, same enumerator slot); Project::runs_root() = <temp>/geostat-workbench/unsaved-<session uuid>/runs until the first save_as moves it into the project; begin_run of an unsaved project still writes no run.json (written at save) | WS6 |
| E33 | Linux/macOS mmap code of GridStack never compiled here | test on CI at the end | WS6 |
| E34 | Directional engine: nlags+1 bins, zero-distance pairs dropped, distinct-pair counts (GSLIB doubles omni); exact normal CDF instead of GSLIB approximation; single-precision direction cosines to match gamv | accepted | WS4 |
| E35 | vw.lm in 2D fits angle even with fix_angles (note added); cell declus + nscore registered as defaults; polygon declus 2D only; indicator value < cutoff → 0 | accepted | WS4 |
| E36 | C4 CCRs from WS4: DeclusParams iminmax comment reversed vs GSLIB; define LagBin.pairs counting for omni curves | applied in contracts-v2 (I1): comment fixed (adapter already followed GSLIB, minimize_mean ↔ iminmax 0); LagBin.pairs = distinct pairs for every engine; gamv importer (WS8, not written yet) must halve omni counts | WS4 |

| E37 | I1: GSLIB Fortran ExternalProject glue third_party/gslib/gw_external.cmake (ifx/gfortran, used only without GW_GSLIB_BIN_DIR; ignored by check_provenance as Workbench glue); local runs use the prebuilt C:/gw/build/i1-gslib/bin | accepted | lead (I1) |
| E38 | I1: tests/links/test_links_i1 covers declus → nscore → directional vario → fit (default fitter gs.powell) → save/load; converters-vs-vmodel and 2D krige = GS stay in test_variogram_vmodel / test_gw_engines_gs | accepted | lead (I1) |
| E-WS7b-1 | native.krige3d neighbour order among equal search distances: (distance, data index). GSLIB's own orders (kt3d super-block + sortem, kb2d insertion, single precision) are reproduced only on request (Krige3DOptions::tie_order, used by the parity tests; translated code with Stanford notice in libs/gw_estim/src/gslib_order.cpp). With the native order 66/625 nodes of kt3d_2d_ok differ, every one at a tie on the max_data boundary | accepted | WS7b |
| E-WS7b-2 | Block kriging in native.krige3d follows kt3d: nxdis·nydis·nzdis points, both nuggets excluded from block-to-block covariance and from data coinciding with a discretisation point; no error nugget added (run note). Differs from gs.kriging2d blocks (3x3 Gauss-Legendre, micro nugget kept on the quadrature diagonal) | accepted | WS7b |
| E-WS7b-3 | native.krige3d: Ordinary ignores drift_terms (note); SK with one datum is proper SK (kt3d returns the datum); unbounded models use K − γ for OK/KT and refuse SK; singular systems (LU rcond <= 1e-13) leave the node NaN; drift grids are sampled at the containing cell | accepted | WS7b |
| E-WS7b-4 | native.krige3d cross-validation is always point kriging and leaves out every datum within 1e-9 × data extent (L1) of the validated point (kt3d: all coincident data) | accepted | WS7b |
| E-WS7b-5 | native.krige3d registered as non-default estimator by estim::register_estim_services (gw_engines' register_engine_services cannot call it: dependency order); applications call both | accepted | WS7b |
| E-WS9-1 | VarioWin tab widgets (and VarioWin's Project) stay verbatim and unbuilt in libs/imported/vw_gui as reference; their session-aware rework lives in libs/gw_ui/src/vario (no imported file edited); LineChartWidget and PixelMapWidget are built verbatim as vw_gui | accepted | WS9 |
| E-WS9-2 | Studio computations (engines, fitters) run synchronously on the UI thread with a wait cursor, as in VarioWin; worker-thread jobs later (IOperation prepare/compute/commit) | accepted | WS9 |
| E-WS9-3 | every Studio edit is a one-entry macro command (no merging of consecutive model edits); spin boxes commit on finished entry (keyboard tracking off); auto-fit replaces the model and sets its dependencies to the fitted variogram | accepted | WS9 |
| E-WS9-4 | Model tab shows practical ranges (A × practical_range factor; A for unbounded types), minor/vertical ranges as absolute values (VarioWin semantics; editing the major range keeps them), angles in VarioWin (CCW from east) or GSLIB azimuth convention via a Studio toggle (setting vario/azimuthAngles, default VarioWin) | accepted | WS9 |
| E-WS9-5 | Variogram map = gs.polar_grid over N sectors rasterised on half-lag cells ((4·nlags+1)² VariogramMap); no dedicated varmap engine in C4 yet | accepted | WS9 |
| E-WS9-6 | .gwproj opened/saved as a directory (Open = folder dialog, Save As appends .gwproj); .gwpz not exposed in the GUI yet; unsaved-changes prompt on New/Open/Close | accepted | WS9 |
| E-WS9-7 | ProjectEvents emits synchronously inside Project delivery (slots must not write); Session queues an undo-state refresh because Project reports events before pushing the command | accepted | WS9 |
| WS10-1 | Toolbox UI codes against its own IBinder/IRunner (libs/gw_ui/src/toolbox/toolbox_services.hpp); adapter at I2. BoundParameters gains `refusals` (message + blocked fields) — WS8 returns them in BoundParameters::refusals; the I2 adapter (GslibBinder) maps them to "<detail code>: <message>" | accepted; adapter done at I2 (E41) | WS10 |
| WS10-2 | Field states: linked / overridden (kept value differs from the fresh binding) / pinned (kept value equals it: frozen, "Pin current value"). Both are ParameterSet::overrides entries; the form binds twice (without overrides for display, with them for Run) | accepted provisionally | WS10 |
| WS10-3 | First override and relink of a field are one undoable set_binding_override each; later edits of an already overridden value are written with the ParameterSet on Run (replace_object), not per keystroke | accepted provisionally | WS10 |
| WS10-4 | A refusal stops blocking Run when every field it names is overridden; a count field (nst) follows the state of its repeat group | accepted provisionally | WS10 |
| WS10-5 | ToolboxPanel writes ParameterSet values/overrides before start and sets last_run after start (merged replace); the orchestrator only reads the parameter set id | accepted provisionally | WS10 |
| WS10-6 | wg_gui GW-ADAPTs: ParameterFormWidget::valuesEdited(), VariogramChartView::setVariogramSeries(), PixelMapChartView paints NaN light pink; WinGslib MainWindow/SettingsDialog tests moved to tests/imported/wingslib/gui/ but not built (reference/ only) | accepted provisionally | WS10 |
| WS10-7 | Chart defaults: dataset charts take columns from roles (Variable, X/Y); variogram plots overlay the active model along each curve direction; Grid band histogram/probability plots drop NaN | accepted provisionally | WS10 |
| WS8-1 | gw_gslib writes .par files with its own writer (same walk as WinGslib's writeParFile, Float values with 9 significant digits for a float32 round trip) instead of writeParFile's 6 digits | accepted provisionally | WS8 |
| WS8-2 | Missing values (NaN) are exported to GSLIB as 1e21 and trimmed by binding tmax = 1e21 | accepted provisionally | WS8 |
| WS8-3 | Automatic origin shift for GSLIB exports when any |coordinate| > 1e5: multiples of 1000 below the data minimum (Dataset::origin_shift wins when set); added back on import | accepted provisionally | WS8 |
| WS8-4 | Normal-score programs (variogram.normalize_sill: sgsim, sgsim_fc, …) refuse a model whose total sill is not 1 by default (SillPolicy::Require); Rescale (recorded approximation) and AsIs are opt-in | accepted provisionally | WS8 |
| WS8-5 | indicator-nested forms without an IndicatorModelSet: the active model is copied to every cutoff, with a warning | accepted provisionally | WS8 |
| WS8-6 | cokb3d (coreg-fixed, Markov model MM2): secondary block = direct model of the secondary variable, residual block = direct model of the primary variable of the CoregionalizationModel (PSD checked); without one, the active model fills both blocks; recorded as an approximation note | accepted provisionally | WS8 |
| WS8-7 | search radii and angles bound from the model's longest structure (practical ranges along major/minor/vertical, its angles) unless the session search ellipsoid is chosen | accepted provisionally | WS8 |
| WS8-8 | gamv importer: the h = 0 lag GSLIB prints is dropped; omnidirectional pair counts halved for every variogram type except the cross semivariogram (E36) | accepted provisionally | WS8 |
| WS8-9 | Model curves (vmodel output) are validated but not stored: no object kind (contracts-v3 adds gw::model_curve to recompute them; a run note says so) | accepted provisionally; helper added at I2 | WS8 |
| WS8-10 | A GSLIB run that adds columns/weights/tables to a dataset is two undo entries (dataset update + "Import <op> results" macro); the run itself is not undoable | accepted provisionally | WS8 |
| WS8-11 | Runs are staged in a short temporary directory (<temp>/gwr/<8 hex>, bare names ≤ 40 characters for GSLIB's character*40 reads) and copied to runs/<id>/ afterwards; the stage is removed unless keep_stage | accepted provisionally | WS8 |
| WS8-12 | gamv schema limitation: one variable per run (direct variograms only), no indicator cutoff field, no declustering weights; gslib.gamv returns gw.not_implemented for those requests (varmap: same, plus no weights in the program) | accepted provisionally; schema extension later (WS3) | WS8 |
| E39 | contracts-v3 (I2): Project delivers events after the undo/redo stacks are updated; finish_run(RunCompletion) records exit code + run notes; IEstimator::run_notes() notes channel; cross_validate(..., const GridDef* grid = nullptr) (a pointer default argument, overriders repeat it); IVariogramMapEngine with gs.polar_grid.map (default, WS9's sector rasterisation moved to gw_engines) and gslib.varmap; model curves stay unstored, gw::model_curve helper instead of a new object kind; new library libs/gw_app with register_all_services (GUI Session, gwb services) | accepted | lead (I2) |
| E40 | normalize_sill_to_one kept as deprecated alias in contracts-v3 as well (removing it is breaking; only its own unit test still uses it) — remove at contracts-v4 | accepted provisionally | lead (I2) |
| E41 | I2 toolbox adapter (libs/gw_ui/src/toolbox/gslib_toolbox_services.*): BindingContext = BindingContext::from_active(project) plus an optional hook (no UI yet for SillPolicy / fold_error_nugget / seed: normal-score forms stay blocked on a non-unit sill until the user overrides); at Run the form values are re-bound with the overridden fields pinned, then RunOrchestrator::prepare (UI thread) → execute on a QThread → complete (UI thread); console lines stream live (stdout+stderr merged), finished(run, state) only after import + finish_run, never followed by a line; one GslibRunner per program (each panel's console shows its own runs; different programs may run concurrently) | accepted provisionally | lead (I2) |
| E42 | I2 shell: GSLIB Toolbox page (MainWindow::addPage; programs = schemas/gslib); panels attach the program's latest ParameterSet; Session::projectAboutToBeReplaced (new signal) cancels/completes runs and drops panels and chart views (they hold Project&); chart views open as closable tabs from the tree (double-click when the Studio has no view, context menu "Open chart view") and from toolbox results; ~MainWindow drops them before the Session | accepted provisionally | lead (I2) |
| E43 | I2 GUI tests (tests/unit/gw_ui/i2, labels links;ui;gslib_live): the Studio fit helper starts from range = 3 lags, nugget 20 % of the mean experimental value; Primary on cluster.dat still fits to a near-pure nugget (range ≈ 0.04), so link1 edits the model range to 15 before running kt3d (also exercises re-binding); the cluster.dat workflow kriges the normal scores (declus → weighted nscore → Studio variogram/fit → kt3d) | accepted provisionally | lead (I2) |
| E44 | Native estimator runs (native.krige3d / gs.kriging2d) have no GUI operation yet, so their run notes reach RunRecords only once a native IOperation UI exists (WS11/WS12); the notes channel and finish_run(RunCompletion) are in place | open | lead (I2) |
| E45 | MSVC lib/link: intermittent LNK1235 "corrupt or invalid COFF symbol table" on gw_engines.lib under -j16; a rebuild links (the library is valid: lib /list and a manual link succeed) — watch on CI | open | lead (I2) |
