# Integration review: service and engine interfaces

Scope: `ServiceRegistry`, every registered service, the GSLIB path (Binder, RunOrchestrator, importers), and the callers in `gw_ui`, `gw_app` and `gwb`. State reviewed: local `main` at tag `m7`.

Design intent checked against: "both engines and both fitters behind one API", native and GSLIB interchangeable where they overlap, and results coming back as the same `gw_model` types with `RunRecord` provenance (plan §2.1 principle 5, §2.4, §2.5; decisions D7/D8, D16, Links).

How findings were verified:

- **run** = reproduced with the built binaries (`gwb.exe` of the `decisions` build, packaged copy with bundled GSLIB) on throwaway projects in the scratchpad. Nothing in the repository was changed.
- **code** = read in the source; not executed.

Registered services at `m7` (`gwb services`): `gs.polar_grid`, `vw.directional`*, `native.gridded`, `gslib.gamv` (experimental); `gs.polar_grid.map`*, `gslib.varmap` (map); `gs.powell`*, `vw.lm` (fitter); `vw.declus.cell`*, `vw.declus.polygon`; `vw.nscore`*; `gs.kriging2d`, `native.krige3d`*; `native.sgsim`*, `native.sisim`. No service of kind `operation`.

| Severity | Count |
|---|---|
| High | 4 |
| Medium | 10 |
| Low | 5 |

What is consistent (checked, no finding): GUI and `gwb` use the same registration (`gw::app::register_all_services`); declustering, normal score, back-transform and cross-validation share `gw_app/native_ops` between GUI and CLI; Toolbox and `gwb gslib run` share Binder + RunOrchestrator; no GUI or CLI code calls `gs::gridding`, `vw::variogram` or `vw::model` directly; `LagBin::pairs` is distinct pairs for `gamv` imports; the LM and Powell objectives are both the pair-weighted sum of squares; the GSLIB folder setting is resolved lazily, so the `gslib.*` services follow it.

---

# High

## H1. A GSLIB `gam` run is imported with the `gamv` importer: directions lost, pair counts halved, wrong lag spacing

Verified: **run**.

- `schemas/gslib/gam.json` declares `outputs: [{field: outfile, kind: experimental}]`; its direction items are `ixd, iyd, izd` and it has no `xlag`/`xltol`.
- `libs/gw_gslib/src/orchestrator.cpp:620-631` sends every `experimental` output to `importers::gamv_setup` + `importers::gamv`.
- `libs/gw_gslib/src/importers.cpp:185-206` reads `azm/atol/dip/dtol/xlag` with defaults, so a `gam` run gets azimuth 0, tolerance 90 for every direction and `xlag = 1`.
- `importers.cpp:264-270` halves the pair counts of "omnidirectional" curves; `importers.cpp:277-278` sets `lag_center = (il - 1) * xlag`.
- `libs/gw_model/include/gw/model/experimental.hpp:73` has `Engine::GslibGam`; nothing ever produces it.

Reproduced: `gwb gslib run gam` on a 20 x 20 grid with directions (1,0,0) and (0,1,0), 2 m cells. `gam.out` has 380, 360, ... pairs at 2, 4, ... m per direction. The imported object has `engine: gslib_gamv`, `lag_spacing: 1`, both curves `azimuth 0, az_tol 90`, pairs 190, 180, ..., `lag_center` 0, 1, 2, ...

Failure scenario: a user runs `gam` on a realization to compare with `native.gridded` (plan §2.5 names `gam` as "the external alternative"). Both curves show as "Omnidirectional" in the Studio, so anisotropy cannot be fitted; pair-weighted fits use half the true counts; the reproduction panel's `drop_zero_lags` (`libs/gw_ui/src/checks/reproduction_panel.cpp:59-65`) deletes the first real lag because its `lag_center` is 0. Nothing warns.

Related gap: `gam` has no `realizations` input binding (only `postsim` has, `libs/gw_gslib/src/binder.cpp:720-722`), so `gam` cannot run on a project `GridStack`; the user must export a file and pin `datafl`.

Fix: add a `gam` importer (`gam_setup`: direction = grid step from `ixd/iyd/izd` and the bound grid's cell sizes via `gridded::step_direction`, `lag_spacing = |step|`, `lag_center = il * |step|`, no halving, `engine = GslibGam`), dispatch on the program or add an `experimental_gridded` output kind (contract C5), and give `gam` the `realizations` input binding that `postsim` has.

**Resolution (fix/a-gslib-exchange):** fixed. New output kind `experimental_gridded` for gam with `importers::gam_setup/gam`: one curve per grid step (`gridded::step_direction` from `ixd, iyd, izd` and the cell sizes), lag k at k·|step| (`BinLayout::GridSteps`), pairs not halved, `engine = GslibGam`, `isill` recorded. gam got a `realizations` binding (the newest GridStack is written as `datafl` and its geometry fills the grid fields). Tests: `test_gslib_exchange.cpp` (H1 importer, H1 binder), live `test_gslib_exchange_live.cpp` (gam on a GridStack equals `native.gridded`: directions, pairs 380/360/…, lag centres, values).

## H2. kt3d cross-validation comes back as seven dataset columns, not a `CrossValidation`, and makes every result stale

Verified: **run**.

- `schemas/gslib/kt3d.json`: `{field: outfile, kind: points, when: "koption>0"}`.
- `libs/gw_gslib/src/orchestrator.cpp:646-670` turns a `points` output into dataset columns; names get a `"kt3d: "` prefix when the file does not start with the exported columns (`:666`). `:735-760` appends them with role `Variable` and replaces the dataset.
- Native: `libs/gw_app/src/native_ops.cpp:459-503` (`prepare_cross_validation`) adds a `CrossValidation` object and leaves the dataset alone.

Reproduced on the sample project: after `gwb gslib run kt3d --set koption=1` the dataset is at revision 2 with new columns `kt3d: X`, `kt3d: Y`, `kt3d: Z`, `kt3d: True`, `kt3d: Estimate`, `kt3d: EstimationVariance`, `kt3d: Error: est-true`, all with role `variable`. `gwb project stale` then lists every earlier grid (native, `gs.kriging2d`, and kt3d's own grid) and the native cross-validation as stale. The native cross-validation of the same data changed nothing.

Failure scenario: a user validates a model with kt3d after kriging. All kriged grids, variograms and models now show "stale" although no input value changed; copies of X/Y/Z appear in every variable list; the result cannot be opened in the cross-validation view, and it has no ME/MSE/MSSE summary. The user guide mentions the columns (kriging.md) but not the stale cascade. The import fails when kt3d writes fewer rows than the dataset has (`importers.cpp:378-379`).

Fix: add an output kind `cross_validation` (or special-case kt3d/ik3d `koption = 1` as `postsim` is special-cased): map rows back by coordinates, fill `CrossValidation` (rows, true, estimate, variance) and compute the summary with the code the native estimators share; do not touch the dataset. `koption = 2` (jackknife on another file) can stay `points`.

**Resolution (fix/a-gslib-exchange):** fixed. New output kind `cross_validation` (kt3d `koption==1`; `koption==2` stays `points`): `importers::cross_validation` maps the rows in file order (`****` and -999 → NaN, true values taken exactly from the dataset, rows without a datum skipped) and fills the summary with the new shared `gw::summarize(CrossValidation&)`, now also used by `native.krige3d` and `gs.kriging2d`. The dataset is not touched, so nothing goes stale; the run notes carry the ME/MSE/MSSE line and the variance convention. ik3d `koption>0` writes ccdf columns, not an estimate/variance pair, and stays `points`. Tests: unit (oracle `kt3d_2d_xval`, overflow/-999 text) and live (dataset revision and columns unchanged, earlier kt3d grid not stale, 140 rows).

## H3. Kriging and simulation have no GSLIB services; the dialogs hand-wire kt3d/sgsim/sisim and drop most of the request

Verified: **code**; CLI part **run**.

- `IEstimator` implementations: `gs.kriging2d`, `native.krige3d`. `ISimulator`: `native.sgsim`, `native.sisim`. `gw_gslib/src/services.cpp:197-212` registers only `gslib.gamv` and `gslib.varmap`.
- The dialogs use fixed enums, not the registry: `KrigeEngine { Native3D, Gs2D, GslibKt3d }` (`libs/gw_ui/src/krige/krige_dialog.hpp:55`), `SimEngine { NativeSgsim, NativeSisim, GslibSgsim, GslibSisim }` (`libs/gw_ui/src/sim/simulate_dialog.hpp:45`).
- `KrigeDialog::runGslib` (`krige_dialog.cpp:468-497`) writes only `ktype, skmean, ndmin, ndmax, noct, nxdis, nydis, nzdis` into the Toolbox form. `SimulateDialog::runGslib` (`simulate_dialog.cpp:465-503`) writes `nsim, ndmax, nodmax, noct, sstrat, mults/nmult, seed, ktype` (+ `ndmin` for sgsim, `ivtype` for sisim).
- Not transferred, although the controls stay enabled: search radii (`radius_spin_`; the binder always takes the model's longest structure, `binder.cpp:644-660`), "Report standard deviation" (kt3d always writes variance), `min_data` for sisim, SK mean for sisim, "Back-transform normal scores" (decided by the binder's `itrans`), and the tails/zmin/zmax of `SimParams`.
- `gwb krige --service gslib.kt3d` fails with "estimator gslib.kt3d is not available (gw.engines.unknown_service)"; there is no CLI switch between engines for one request.

Failure scenario: in the Krige dialog a user sets search radii 500/500/50 and "Report standard deviation", runs `native.krige3d`, then switches Method to "GSLIB kt3d" to cross-check. kt3d runs with the model's ranges as search radii and returns a variance band. The two grids differ and the dialog gives no hint that half the form was ignored. The same happens for sgsim/sisim radii.

Fix: implement `gslib.kt3d` as `IEstimator` and `gslib.sgsim` / `gslib.sisim` as `ISimulator` in `gw_gslib` (as `GslibGamvEngine` does for gamv): map every `KrigeParams` / `SimParams` field to form values, refuse what GSLIB cannot do with `gw.not_implemented`, convert variance to std-dev when asked, return `Grid` with bands `estimate`/`variance` and a `GridStack`, and expose `run_notes()`. Let the dialogs enumerate the registry. Until then: disable the controls that the GSLIB path ignores, as is already done for the std-dev convention box, and write the radii and angles into the form.

**Resolution (fix round B):** Fixed. `gslib.kt3d` (`IEstimator`), `gslib.sgsim` and `gslib.sisim` (`ISimulator`) in `libs/gw_gslib/src/engine_services.cpp`, registered by `register_gslib_services`; they run the request through a scratch project + Binder (`session_search` = the request's search) + RunOrchestrator, map every `KrigeParams`/`SimParams` field or refuse (`gw.not_implemented`) / note it, return `estimate`/`variance`/`stddev` bands and a `GridStack`, and expose `run_notes()` and `backend_run()` (par text, values). Both dialogs list the registry's services and run every engine through the same runner; `gwb krige --service gslib.kt3d` and the new `gwb simulate --service gslib.sgsim|gslib.sisim` work. Tests: `test_fix_b_requests` (kt3d radii/refusal, sgsim policy), `test_link4…:kt3dThroughToolbox`, `test_gui_simulate:gslibSgsimHonoursRadiiAndSillPolicy`, `test_links_w4:gwb_fix_b_settings_and_simulate`.

## H4. Variogram Studio results (experimental, fit, map) have no `RunRecord`; the same `gamv` has one from the Toolbox

Verified: **code**.

- `libs/gw_ui/src/vario/experimental_tab.cpp:329-360`: `engine->compute` then `addObject` / `replace_object` with one dependency on the dataset. No `begin_run`.
- `libs/gw_ui/src/vario/model_tab.cpp:462-498`: `fitter->fit` then `replace_object`. Fitter id, `FitSpec`, objective, iterations and `FitResult::notes` go to the status line only.
- `libs/gw_ui/src/vario/variogram_map_tab.cpp:123-146`: the same for maps.
- `libs/gw_gslib/include/gw/gslib/services.hpp:5-9` states that `gslib.gamv` runs "no project, no RunRecord"; `libs/gw_app/include/gw/app/rerun.hpp:29-31` states Studio results cannot be re-run.
- Not recorded anywhere: weight set, `tmin/tmax`, the engine id beyond the `engine` enum, bandwidths are in the curves but the fit options are not in the model.

Failure scenario: a dataset gets a new declustering weight set. Every experimental variogram and model turns stale, but `gwb project stale` / `rerun-stale` skip them ("not produced by a recorded run"), so the kriged grids are re-run on the old model. Later, nobody can tell whether a model was fitted with `gs.powell` or `vw.lm`, with which weighting, or whether a variogram used weights. A `gamv` curve computed in the Studio and one from the Toolbox are the same type but only the second has parameters, par text and console in the run log.

This contradicts plan §2.1 principle 5 ("Native and external runs both write a RunRecord"). It is documented, so it is a known gap, not a surprise.

Fix: add `prepare_experimental`, `prepare_fit` and `prepare_variogram_map` to `gw_app/native_ops` (parameters = `ExpVarParams` / `FitSpec` as JSON, bindings = dataset / experimental / start model, notes = fitter notes) and commit through `commit_native`; add the three operations to `rerun.cpp`. For `gslib.gamv` route the Studio through `RunOrchestrator` when a project is present, so the record has the par text.

---

**Resolution (fix/c-project-integrity):** Fixed with UI H4/M2: Studio experimental, map and fit results have RunRecords through `gw_app/vario_ops`, and re-run-stale repeats them.

**Resolution (m8 merge):** the Studio run records also carry fix round A's result layout: `bin_layout` and `standardized` for experimental variograms, `standardized` for maps, `experimental_bin_layout` for fits (`gw::bin_layout_name`). Test: `test_m8_interactions` ("C x A").

# Medium

## M1. `gamv` imports carry `lag_center` one lag too far; `vw.directional` does not

Verified: **run**.

- GSLIB `gamv.f:544-546`: lag `il` (2..nlag+2) has nominal distance `xlag * (il - 2)`.
- `libs/gw_gslib/src/importers.cpp:277-278`: `lag_center = (il - 1) * xlag`.
- `libs/gw_engines/src/vw/directional_engine.cpp:67,141`: bin `k` (= `il - 2`) gets `lag_center = k * lag_spacing`.

Reproduced: `gwb gslib run gamv` with `xlag = 10`: the bin with mean distance 3.5 has `lag_center` 10, the bin at 49.97 has `lag_center` 60.

Failure scenario: `drop_zero_lags` (`reproduction_panel.cpp:59-65`) removes the first bin (0 < h < xltol) of a `vw.directional` data variogram but keeps it for a `gamv` one, so the same data give different reproduction envelopes depending on the engine. Lag tables show a nominal lag that is one step off. Fitters and charts use `mean_distance`, so fits are not affected.

Fix: `lag_center = (il - 2) * xlag` in `gamv_text`; add a parity test that compares `lag_center` of `gslib.gamv` and `vw.directional` bin by bin.

**Resolution (fix/a-gslib-exchange):** fixed in `gamv_text`: `lag_center = max(0, il − 2)·xlag`. `ExperimentalVariogram::bin_layout` (+ `gw::is_zero_lag`, `default_bin_layout`) is set by every engine and stored in `.gwproj`; `drop_zero_lags` and the link-2 test use `is_zero_lag`. Tests: unit (oracle gamv_2d: zero bin at 0, next at 2.5), live parity of `gslib.gamv` and `vw.directional` bin by bin (lag centre, pairs, zero-lag flag).

## M2. Standardised sills: Toolbox `gamv`/`gam`/`varmap` default to `isill = 1`, every service defaults to off, and the result types cannot tell

Verified: **run** (schema defaults and the console echo "flag to standardize sills = 1").

- `schemas/gslib/gamv.json`, `gam.json`, `varmap.json`: `isill` default 1.
- `ExpVarParams::standardize_sill = false` (`libs/gw_engines/include/gw/engines/services.hpp:63`); the Studio never sets it; `GslibGamvEngine` writes `isill = 0` (`gw_gslib/src/services.cpp:96`).
- `ExperimentalVariogram` and `VariogramMap` have no field for it; the curve keeps `Estimator::Semivariogram` in both cases.
- Also `varmap`: `minnp` is 1 in `GslibVarmapEngine` (`services.cpp:167`) and 5 in the form.

Failure scenario: link 2 says a Toolbox `gamv` result "can be shown and fitted like native ones". With the form defaults its values are divided by the data variance (0.91 in the test run), so a model fitted to it has a total sill near 1. Used for kriging raw data, the estimates are unchanged but every variance and standard deviation is scaled by 1/variance. Overlaid on a `vw.directional` curve of the same data the two do not match and nothing says why.

Fix: add `bool standardized` to `ExperimentalVariogram` and `VariogramMap` (C2, additive; set by the importers from `isill` and by the engines), show it in the Studio and refuse or rescale in the fitters and the reproduction check when curves disagree. Consider `isill = 0` as the Workbench default of the three schemas.

**Resolution (fix/a-gslib-exchange):** fixed both ways: `ExperimentalVariogram::standardized` and `VariogramMap::standardized` (stored in `.gwproj`) are set by the gamv/gam/varmap importers from `isill` (plus a run note) and by `vw.directional` / `native.gridded`; `gs.polar_grid` reports false (it ignores the flag). The `isill` default is 0 in gamv, gam and varmap (newvarmap already was), matching every service. Showing the flag in the Studio and refusing mixed fits are Studio/fitter work (agent C). `minnp` left as is: the engine uses 1 like the native map engines, the form keeps GSLIB's 5. Tests: unit (importer flags, schema defaults), engine tests (directional, gridded), codec round trip.

## M3. `vw.lm` and `gs.powell` do not accept the same input or return the same kind of model

Verified: **code**.

| Aspect | `gs.powell` (`powell_fitter.cpp`) | `vw.lm` (`lm_fitter.cpp`) |
|---|---|---|
| Start model with `nugget_error > 0` | fitted, error nugget held (`:207`) | refused: `to_variowin(start, vstart, false)` (`:99`), `gw.convert.error_nugget` |
| Structure types | all 12 | 5; others refused. Linear comes back as **Power with a fitted exponent** (`convert_variowin.cpp:172-178`), although `FitSpec::fix_types` promises types never change |
| `vertical_defined`, other model fields | kept (`out.model = start`, `:193`) | rebuilt by `from_variowin`: `vertical_defined = true` always (`convert_variowin.cpp:53`), so the 2D-source warning of `native.krige3d` (`krige3d.cpp:435`) is lost |
| Two directions (major/minor) | joint fit, anisotropy ratio fitted | fits **one** curve (most pairs) isotropically and keeps the start anisotropy (`:160-187`) |
| 3D with fewer than 3 directions | fitted | error "needs at least 3 directions" (`:133-134`) |
| `weighting`, `fix_nugget`, `fix_anisotropy_ratios` | honoured | ignored, with a note (`:109-113`) |
| `fix_angles` (default true) with 3+ directions in 2D | honoured | angle fitted anyway, "warning" note (`:155-157`) |
| `tolerance` | honoured | ignored without a note |
| A covariance or correlogram curve in the selection | whole fit fails `gw.not_implemented` (`:96`) | curve skipped with a note, the rest fitted (`:88-92`) |
| Cancellation | polled during the search (`:190`) | checked before and after only (`:77`, `:193`) |

Failure scenario: a user fits with Powell (error nugget 0.2, Fix nugget on, omni + two directions), then selects "Levenberg-Marquardt" to compare. The fit is refused because of the error nugget. After zeroing it, LM fits the nugget despite "Fix nugget", rotates the anisotropy despite "Fix angles", and returns a model flagged as having a vertical definition. The notes appear once in the status line and are not stored (see H4).

Fix: make the adapter honour the shared contract or refuse: hold `nugget_error` aside and add it back (as Powell does), copy `vertical_defined`/`notes`/type of Linear from the start model, map `fix_nugget`/`fix_angles` to bounds or return `gw.not_implemented`, pick the same curve policy as Powell for 2 directions (or refuse), and treat unsupported curve estimators the same way in both. Add one conformance test that runs both fitters over the same matrix of `FitSpec` options.

**Resolution (fix/c-project-integrity):** Fixed. `vw.lm` holds the error nugget, returns the start model with fitted parameters (Linear stays Linear, notes and `vertical_defined` kept), treats omnidirectional curves as isotropic, and refuses options it cannot honour (weighting other than pairs, fix-nugget, free angles/ratios in 3D, ...) with `gw.not_implemented` through the common API. Tests: `test_vw_lm_fitter.cpp` FitSpec conformance matrix for both fitters.

## M4. Variogram maps: `gslib.varmap` cannot be selected, the default engine fails with weights or 3D data, and the two engines return different layouts

Verified: **code**.

- `libs/gw_ui/src/vario/variogram_map_tab.cpp:123` uses `create_default<IVariogramMapEngine>()`; there is no engine combo or setting. `gslib.varmap` is registered and never created by any caller (GUI or `gwb`).
- The tab passes `params.weight_set = studio_->weightSet()` (`:121`). `gs.polar_grid.map` forwards it to `gs.polar_grid`, which returns `gw.not_implemented` for any weight set (`polar_grid_engine.cpp:39`). 3D datasets are refused in `gs_bridge.cpp:28-30`.
- Layout for the same `ExpVarParams`: `rasterize_sector_curves` gives `(4n+1)²` cells of half a lag (`variogram_map.cpp:14-24`), every raster cell of a sector/lag bin repeating that bin's pair count; `importers::varmap` gives `(2n+1)²` cells of one lag with per-cell pairs (`importers.cpp:324-333`).
- The tab assumes the polar layout when it loads any map: lag spacing `= 2 * xsiz`, lags `= (nx - 1) / 4` (`variogram_map_tab.cpp:179-180`).

Failure scenario: the user selects weight set "declus" in the Studio bar (needed for weighted directional variograms). The Variogram Map tab now fails with "not implemented: declustering weights in the polar-grid engine" until the weights are set back to "(none)". For a 3D dataset the tab never works, although `gslib.varmap` would give a map. Opening a Toolbox `varmap` result in the tab shows twice the lag spacing and half the lag count.

Fix: add an engine combo to the tab (as the Variogram tab has), drop the weight set for engines without weights with a visible note instead of failing, store the nominal lag spacing and lag count in `VariogramMap` (or derive them from the map without assuming a layout), and make `pairs` mean the same in both engines.

**Resolution (fix/a-gslib-exchange):** partly fixed (data-type part): `VariogramMap` records the nominal `lag_spacing` and `nlags` (set by `rasterize_sector_curves` and the varmap importer, stored in `.gwproj`), and the map tab reads them instead of assuming the polar raster (fallback for old objects); a 3D varmap shows the layer of vertical lag 0. The engine combo, the weight-set handling and the per-cell `pairs` meaning are Studio UI work, not changed here. Tests: codec round trip, `rasterize_sector_curves` and varmap importer checks.

**Resolution (fix/leftovers):** Fixed. See data D-06: map engine combo from the registry, refused weight sets dropped with a note, same-engine replacement; both map engines report the meaning of `pairs` as a run note (polar map: the bin count repeated over its cells, D33). Test `test_gw_ui_vario_jobs`.

## M5. `gslib.gamv` from the Studio pumps a nested event loop on the UI thread; native engines block; neither can be cancelled

Verified: **code**.

- `ExperimentalTab::compute` calls `engine->compute` synchronously with a local `JobContext` that nothing can cancel (`experimental_tab.cpp:336-337`).
- For `gslib.gamv` this reaches `run_process`, which runs `QEventLoop loop; ... loop.exec()` (`libs/gw_gslib/src/orchestrator.cpp:256-300`) on the calling thread. The Toolbox runs the same function on a `QThread` (`gslib_toolbox_services.cpp:153`).
- `GslibGamvEngine::compute` checks only `outcome.cancelled` (`services.cpp:118`); a start failure or timeout falls through to the importer and is reported as a missing or malformed `gamv.out`.

Failure scenario: with "GSLIB gamv" selected the window stays live while the wait cursor shows. The user clicks Compute again, switches the dataset, or opens another project; the second action runs inside the first `compute()`, which later commits its result with ids captured before (`dsId`, `target`). Native engines cannot be re-entered this way, but freeze the window for large data. In both cases there is no Cancel.

Fix: run Studio computations through a small runner (thread + `JobContext` + cancel button), as `NativeKrigeRunner` does; until then disable the Studio controls during `compute()` and pass `QEventLoop::ExcludeUserInputEvents` when `run_process` is called on the GUI thread. Return `outcome.start_error` / timeout as errors in the two `gslib.*` engines.

**Resolution (fix/a-gslib-exchange):** partly fixed: `gslib.gamv` and `gslib.varmap` now return a start failure (`gw.gslib.start_failed`), a timeout (`gw.gslib.timeout`) or a cancellation as errors instead of falling through to the importer. The Studio runner / nested event loop part is UI work and not changed. Test: live, a 1 ms timeout on a 20000-point gamv gives `gw.gslib.timeout`.

**Resolution (fix/leftovers):** Fixed. Studio computations (Variogram and Map Compute, Auto-fit) run on a worker thread (`libs/gw_ui/src/vario/vario_runner.*`) with a busy bar and Cancel; `gslib.gamv`/`gslib.varmap` run their process loop on the worker and Cancel kills the process; the result is committed on the UI thread as one undo entry; replacing the project or closing the Studio cancels and waits. An engine that does not check the cancel flag finishes and its result is discarded (D33). The reproduction panel's data variogram runs on its worker as well. Tests `test_gw_ui_vario_jobs`, `test_vario_jobs`.

## M6. "Search from the model" is implemented four times and the copies disagree

Verified: **run** for the CLI; **code** for the rest.

- Binder: longest non-power GSLIB structure, radii and angles always together (`libs/gw_gslib/src/binder.cpp:644-660`).
- `app::fill_search_from_model` (`libs/gw_app/src/native_ops.cpp:375-393`): the model's angles are used only when no radius was given.
- `KrigeDialog::request` (`krige_dialog.cpp:372-387`) and `search_from_model` in `simulate_dialog.cpp:48-59, 411-416`: the model's angles always.
- `gwb krige` has no angle option; `--radii 100` sets all three radii to 100, while the dialog fills the two empty radii from the model.
- The three native copies pick the longest structure with `practical_range(i) > practical_range(longest)`. `practical_range` is NaN for unbounded types, so a model whose first structure is Linear/Power/Logarithmic never selects a later bounded structure and the search becomes unlimited; the binder skips the power structure and uses the bounded one.

Reproduced: sample model with azimuth 30. `gwb krige` records `search.angles [30,0,0]`, radii `[45,27,13.5]`; `gwb krige --radii 20,10,5` records `angles [0,0,0]`. The dialog with the same radii uses `[30,0,0]`.

Failure scenario: a GUI kriging run with typed radii and its `gwb krige --radii ...` repeat use search ellipsoids rotated 30° apart and give different grids at the edges of the data. A kt3d run of a "power + spherical" model searches within the spherical range; the native run of the same model searches everything.

Fix: one function in `gw_app` (or `gw_engines`) used by the binder, both dialogs and `gwb`; decide the angle rule once (recommended: model angles unless the caller gives angles); skip unbounded structures; add `--search-angles` to `gwb krige`.

**Resolution (fix round B):** Fixed. One implementation, `engines::search_from_models` / `fill_search_from_models` (`libs/gw_engines/include/gw/engines/search.hpp`): longest bounded structure (unbounded and NaN skipped; over every indicator model for SISIM), given radii kept, model angles unless the caller gives angles. Used by the binder, both dialogs, `app::fill_search_from_model` and `gwb`; `gwb krige` gained `--search-angles` and partial `--radii`. Test: `test_fix_b_requests` "search from model".

## M7. GUI kriging and simulation do not use the `gw_app` code that `gwb` and re-run use

Verified: **code**.

- GUI kriging: `NativeKrigeRunner` (`libs/gw_ui/src/krige/krige_runner.cpp:32-51, 82-209`) builds its own parameter JSON, bindings, object name and run completion. `gwb krige` and `app::rerun` use `app::prepare_krige` + `commit_native` (`native_ops.cpp:396-457`). Cross-validation is the exception: the dialog calls `app::prepare_cross_validation` (`krige_dialog.cpp:451`), on the UI thread and without cancel.
- Differences already present: kriging type spelled `"universal drift"` (GUI, `krige_runner.cpp:27`) and `"universal"` (app, `native_ops.cpp:74`); GUI records have no `"service"` key; the GUI begins the run before computing (cancelled runs are recorded), the app path computes first and begins the run afterwards.
- Simulation: GUI `NativeSimRunner` (`sim_runner.cpp:29-58, 117-200`) and `app::rerun` (`rerun.cpp:164-170, 466-512`) each build bindings, dependencies and storage paths. `gwb` cannot simulate at all, except by re-running a GUI-made run.
- Neither parameter JSON records `drift_terms`, `external_drift_variable` or the drift grid, so `krige_job_from_run` must refuse those types (`rerun.cpp:244-247`), yet it accepts `"non-stationary simple"`, which then fails for lack of the drift grid.

Failure scenario: a new `KrigeParams` field (as `block_rule` was) must be added to two JSON writers and one reader; missing one makes a GUI-made run re-run with a default from `gwb project rerun-stale`. This already needed care for `block_rule` (`rerun.cpp:250-254`).

Fix: split `prepare_krige` into snapshot / compute / commit steps (the `IPreparedRun` shape that `services.hpp:298-306` already defines) and let the GUI runners call them from their thread; add `prepare_simulation` and `prepare_postsim` to `gw_app` and a `gwb simulate` command on top; one `to_json` / `from_json` pair per parameter struct.

**Resolution (fix round B):** Partly fixed. The GUI runners now write the `gw_app` parameter JSON (`krige_parameters_json`, `sim_parameters_json`, `sim_bindings_json`, `sim_dependencies`), so GUI and `gwb` records are identical (`"service"` key, `"universal"`, `drift_terms`); `gwb simulate` and `app::run_simulation` (used by re-run) exist. Not done: splitting `prepare_krige` into snapshot/compute/commit steps for the GUI thread (the GUI still begins the run before computing).

**Resolution (fix/leftovers):** Fixed for kriging: `app::snapshot_krige` (UI thread) / `compute_krige` (any thread) / `commit_krige` (UI thread), used by the GUI runner, `gwb krige` and re-run; the run is recorded only after the compute, so a failed or cancelled compute is one finished record and a project replacement records nothing. The simulation runner still begins its run first because realizations are written under `runs/<run id>/` while computing (kept). Tests `test_leftovers_app`, `test_gui_krige_steps`.

**Resolution (fix/leftovers, round 2):** Fixed for simulation (D41): `app::snapshot_simulation` / `compute_simulation` / `commit_simulation`, shared by the GUI runner, `gwb simulate` and re-run. Realizations are written to `runs/.staging/<uuid>/`; on success `Project::begin_staged_run` renames the folder to `runs/<id>/` and the GridStack is added and the run finished in one step. Failed or cancelled simulations (native.* and gslib.*) leave no record and no folder; leftover staging folders are removed on open/save; undo removes the GridStack (the run log stays outside undo). Toolbox GSLIB program runs still record failures (their record keeps the .par and console output). Tests: `test_sim_record`, `test_gui_simulate::cancelledSimulationLeavesNoRecord`.

## M8. Same `KrigeParams` field, different meaning in `gs.kriging2d` and `native.krige3d`

Verified: **code**.

- `search.max_per_octant`: `native.krige3d` uses GSLIB octants, which for 2D data (dz = 0) are 4 quadrants, at most `4 * n` data (`libs/gw_estim/include/gw/estim/search.hpp:13-15`, `src/search.cpp:22, 235-238`). `gs.kriging2d` uses 8 angular sectors, at most `8 * n` (`gs_kriging_adapter.cpp:107-110`).
- `block_discretization`: `native.krige3d` uses `nx * ny * nz` points; `gs.kriging2d` only tests "above 1" and always uses 3 x 3 Gauss-Legendre nodes, with no run note about the ignored counts (`gs_kriging_adapter.cpp:82-89`). The user guide documents this.
- `search.min_data`: 0 is allowed by `native.krige3d` (`krige3d.cpp:398`), clamped to 1 by `gs.kriging2d` (`:105`).
- `ExternalDrift`: `gs.kriging2d` needs a drift grid and samples it at the data; with only `external_drift_variable` it returns `gw.not_implemented`, with both it ignores the column without a note (`:61-78`). `native.krige3d` uses the data column when given (`krige3d.hpp:13-17`).
- Cross-validation with blocks: `native.krige3d` notes that blocks are ignored (`krige3d.cpp:520-523`); `gs.kriging2d` switches to points silently (`:177`).
- Negative variance with `report_stddev`: clamped to 0 in `native.krige3d` (`krige3d.cpp:500`), NaN in `gs.kriging2d` (`:158`).

Failure scenario: "max per octant = 2" on a 2D dataset gives at most 8 neighbours with `native.krige3d` and 16 with `gs.kriging2d`; a user comparing the two methods in the Krige dialog sees differences that come from the neighbourhood, not from the estimator.

Fix: document the 2D octant rule in `KrigeParams` and add run notes in `gs.kriging2d` for every field it reinterprets or ignores (block counts, octants as sectors, min 1, drift column); or map `max_per_octant` in 2D to 4 sectors of `2 * n`.

**Resolution (fix round B):** Partly fixed: the `max_per_octant` rule is documented (`SearchParams` comment, conventions.md §4.1, dialog tooltips; data D-08). The other `gs.kriging2d` reinterpretations (block counts, min 1, drift column, NaN variance) are engine-internal notes outside this round's request/dialog scope; not changed.

**Resolution (fix/leftovers):** Fixed. `gs.kriging2d` writes run notes for min data 0 used as 1, block counts other than 3x3 being unused, a drift column ignored when a drift grid is given, blocks dropped in cross-validation, and the number of nodes with NaN variance. Test `test_gw_engines_gs` (M8 notes).

## M9. GSLIB grids do not look like native grids: band names and convention notes differ

Verified: **run**.

- `importers::grid` keeps the GeoEAS column names (`libs/gw_gslib/src/importers.cpp:137-148`, `gw_model/src/geoeas.cpp:305`). A kt3d grid has bands `Estimate`, `EstimationVariance`; native grids have `estimate`, `variance` (`services.hpp:247`). Only postsim is renamed (`orchestrator.cpp:586-590`). kb2d, ik3d and cokb3d are in the same position.
- The kt3d `RunRecord` has `notes: []`; native runs always start with the std-dev convention note (`native_ops.cpp:440, 488`). kt3d is always noise-free, which is exactly what a reader of the record needs to know.

Failure scenario: `Grid::band("variance")` is null for a kt3d grid. Today that only disables the "variance is not a normal score" note of the back-transform (`native_ops.cpp:320`); any later tool that selects bands by name (difference grid, export of the estimate, std-dev display) will work on native grids and not on GSLIB ones, which is the opposite of link 4 ("the same types that native kriging produces").

Fix: per-program band names in the schema output declaration (`"bands": ["estimate", "variance"]`) applied at import, as for postsim; add the convention note ("kt3d: noise-free variance, no error nugget") in `RunOrchestrator::complete` for kriging programs.

**Resolution (fix/a-gslib-exchange):** fixed: output declarations take `"bands"` (grid only; roles, bindings.schema.json, schema-grammar.md); kt3d, kb2d, cokb3d and newcokb3d grids are imported with `estimate`, `variance` when the column count matches, and the run gets the note "std-dev convention: <program> writes the kriging variance (not a standard deviation) of a noise-free surface …". Tests: unit (schemas, parse/encode, bad values), live (kt3d grid band names and note).

**Resolution (fix round B):** Fixed for the service path: `gslib.kt3d` returns bands `estimate`/`variance` (or `stddev`) and a convention note ("point/block kriging variance from kt3d (noise-free…)"). Toolbox kt3d runs still import the GeoEAS column names (importer, owned by the data/importer agent).

## M10. Implemented capabilities that no caller can reach, and the native-operation path that was never built

Verified: **code**. Mostly documented in the user and developer guides.

- `KrigeParams::Type::UniversalDrift`, `ExternalDrift`, `NonStationarySimple`, `drift_terms`, `drift_grid`: implemented in `native.krige3d` (and partly `gs.kriging2d`), set by no GUI or CLI code (grep over `gw_ui`, `gw_app`, `apps`: only name tables). Reachable only through kt3d's `ktype` in the Toolbox.
- `ServiceKind::Operation` / `IOperation` / `IPreparedRun` (`services.hpp:298-320`): no implementation, no `schemas/native/`. Plan §2.4 ("native operations use the same path", one form widget for everything) is therefore not met; this is the root of H3, H4 and M7: each native tool has its own dialog, JSON and runner.
- Trimming limits `tmin/tmax` of every native params struct: no caller sets them.
- `ExpVarParams::standardize_sill`, bandwidths, indicator cutoff, cross variograms: no Studio control; the Studio always sends cutoff 0 and the measure list has no Indicator (`vario_common.hpp:42-48`).
- Gridding Studio's other 2D methods: plan §2.5 link 4 says they "are available on 2D data through the same adapter"; none is registered (kriging.md says so).
- `BindingContext::session_search` (`binder.hpp:97`) is never set.

Failure scenario: a user needs kriging with a trend on 3D data with an error nugget. `native.krige3d` can do it, kt3d refuses the error nugget, and there is no way to ask the native estimator for it.

Fix: decide per item: wire (drift types into the dialog and `gwb krige --type kt|ked|lvm`, record them in the run parameters) or remove from the contract. For `IOperation`: either implement it for the native tools (which would also close H4/M7) or delete the kind and the plan text.

**Resolution (fix round B):** Partly fixed: `BindingContext::session_search` is now set (by the GSLIB services from the request) and wins over `search.from`. Universal drift is recorded (`drift_terms`) and mapped to kt3d `idrif`. The other unreachable items (dialog drift types, `IOperation`, trimming limits, Studio options) were not in scope.

**Resolution (fix/leftovers):** Partly fixed further: universal kriging (linear/quadratic drift) and trimming limits in the Krige dialog; `gwb krige --type kt --drift`, `--tmin/--tmax`; all recorded and re-run. `IOperation` / schemas/native are replaced by the gw_app job path (D28). Still open: external drift / locally varying mean (need a drift-grid binding in the request and the run record) and Studio options. Tests `test_gui_krige_steps:dialogTrimmingLimits`, `test_links_leftovers_app`.

**Resolution (fix/leftovers, round 2):** Fixed. External drift and locally varying mean through the kriging request (D40): the drift source (Grid band or node Dataset column, binding `drift`; data column `external_drift_variable`) is recorded, makes results stale and is re-read on re-run; `native.krige3d` (KED, LVM), `gs.kriging2d` (KED only), `gslib.kt3d` (ktype 3/2, `extfl` via the grid_inputs role, D38; kt3d.f GW-ADAPT restores ktype 2/3); Krige dialog "Drift / local mean" and `gwb krige --type ked|lvm --drift-grid|--drift-dataset`. Native vs kt3d: max difference 5.0e-4 (kt3d print precision) for KED, KED with trend, LVM and KED cross-validation; analytic cases to 1e-8. The Variogram Studio exposes standardize_sill, horizontal/vertical bandwidths and the Indicator measure with its cutoff, recorded, restored and re-run; `gslib.gamv` computes indicators (ivtype 9), `gs.polar_grid` refuses what it cannot apply, `native.gridded` notes unused bandwidths; vw.directional vs gamv rel 1e-4. Cross variograms: Coregionalization tab (UI M6). `IOperation`: D28 unchanged. Tests `test_drift_krige`, `test_parity_kriging` [drift], `test_gui_krige_steps::dialogExternalDriftAndLvm`, `test_links_leftovers_app`, `test_gw_ui_vario_jobs::indicatorStandardizedAndBandwidths`.

---

# Low

## L1. Experimental engines honour `ExpVarParams` differently and have no channel to say so

Verified: **code**.

- `gs.polar_grid` ignores `lag_tol`, `bandh`, `bandv` and `standardize_sill` without error (`polar_grid_engine.cpp:36-60`); its bins are `[k*lag, (k+1)*lag)` (nlags bins, centres at half lags) while `vw.directional` and `gamv` use `nlags + 1` bins centred on multiples of the lag.
- `native.gridded` ignores `lag_tol` and the angular tolerances.
- Empty `directions`: `gs.polar_grid`, `vw.directional` and `native.gridded` add one omnidirectional direction; `gslib.gamv` writes `ndir = 0` and fails in the importer (`gw_gslib/src/services.cpp:90-95`).
- Capabilities by engine: weights only `vw.directional`; cross variograms only `gs.polar_grid`; indicator only `vw.directional`; general/pairwise relative and logarithmic only `gslib.gamv`. The gamv limits are documented (WS8-12).
- `IExperimentalEngine` and `IVariogramMapEngine` have no `run_notes()`, unlike estimators and simulators, so "options ignored go into run notes" (extending.md) cannot be followed.

Fix: add `std::vector<std::string> notes` to `ExperimentalVariogram`/`VariogramMap` or `run_notes()` to the two interfaces; refuse bandwidths and `standardize_sill` in `gs.polar_grid`; default to one omnidirectional direction in `gslib.gamv`.

**Resolution (fix/a-gslib-exchange):** partly fixed: `gslib.gamv` computes one omnidirectional direction when `directions` is empty (D-18). Notes channels for experimental/map engines and refusals in `gs.polar_grid` are engine-interface work and not changed. Test: live, empty directions give one omni curve.

**Resolution (fix/leftovers):** Fixed. `IExperimentalEngine` and `IVariogramMapEngine` gained `run_notes()` (default empty, additive like `IEstimator::run_notes`); `gs.polar_grid` refuses `standardize_sill` and a finite bandwidth and notes its fixed lag bins; notes reach the Studio status and the RunRecord. Test `test_gw_ui_vario_jobs`, engine tests.

## L2. The same failure has a different detail code in each engine

Verified: **code**.

- Cancellation: `gw.cancelled` (`vw_common.cpp:16`), no detail code (`gs_kriging_adapter.cpp:187`, `polar_grid_engine.cpp:83`, `powell_fitter.cpp:191`, `gw_estim/src/parallel.hpp:72`, sgsim/sisim/postsim), `gw.gslib.cancelled` (`gw_gslib/src/services.cpp:118`). All use `ErrorCode::Cancelled`, which is what callers test, so behaviour is correct today.
- Unknown column: `kUnknownColumn` (vw), `kMissingColumn` (gs), `gw.estim.missing_column`, `gw.engines.bad_params` (gslib), `kBadValues` (gridded).
- GSLIB runs through the orchestrator never return an error for a failed or cancelled process: they return `RunResult{state}` with a `RunRecord`; native paths return `Error` and the caller writes the record.

Fix: shared constants in `services.hpp` (`gw.cancelled`, `gw.engines.unknown_column`, `gw.engines.bad_params`) and one `cancelled_error()` helper used by every engine.

**Resolution (fix round B):** Partly fixed: the new GSLIB estimator/simulator services return cancellation as `ErrorCode::Cancelled` with `gw.cancelled` and failures as `Error` (`gw.gslib.run_failed`), like the native engines, so GUI and `gwb` handle both alike. The shared constant/helper for the remaining engines was not added.

**Resolution (fix/leftovers):** Fixed. `gw::kCancelled`, `cancelled_error()`, `with_cancel_code()`, `kUnknownColumn` and `kBadParams` (gw/model/ids.hpp) are used by every engine; `gw.engines.gs.missing_column` and `gw.estim.missing_column` became `gw.engines.unknown_column`; gslib.* services do not start a program for a cancelled job. A test checks that every registered service, the interpolators included, reports cancellation with `gw.cancelled` (`test_leftovers_app`).

## L3. Run operations that are not services, and duplicated native transforms

Verified: **code**.

- `RunRecord::operation` values `native.postsim` (`rerun.cpp:23`), `vw.nscore.back` (`data_dialogs.cpp:777`) and `native.griddef` (`native_ops.hpp:11`) are not registry ids; `gwb services` does not list them and `rerun.cpp` matches them as strings.
- `estim::postsim` and `engines::reproduction::build_check` are called directly (`sim_runner.cpp:249`, `rerun.cpp:530`, `reproduction_panel.cpp:408`); there is no service kind for them. The native postsim counts `z > cutoff`, GSLIB `z >= cutoff` (noted at import, `orchestrator.cpp:599`).
- Normal scores exist twice in native code: `vw.nscore` (`gw_engines/src/vw/normal_score.cpp`, `back_transform.cpp`) behind `ITransform`, and `estim::normal_score_table` / `forward_transform` / `back_transform` (`gw_estim/src/sim/sim_common.cpp:67, 118, 157`) used inside `native.sgsim`. Tie handling agrees; they differ on zero weights (dropped vs accepted) and on a table whose `zmin` exceeds its first value (error vs clamp).

Fix: constants for the three operation ids next to `engines::ids`; let `native.sgsim` take an `ITransform` or share one implementation.

## L4. Hard-coded engine choices in callers

Verified: **code**.

- The reproduction panel always computes the data variogram with `vw.directional` (`reproduction_panel.cpp:322-323`), not the user's default engine.
- `ExperimentalTab::loadObject` sets the engine combo only for `PolarGrid` and `Directional` results (`experimental_tab.cpp:393-394`), so a loaded `gamv` or gridded result shows whatever engine was selected before, and Compute then replaces it with that engine's result.
- Dialog method lists are fixed enums (extending.md says so); `ServiceInfo::is_default` of estimators and simulators is read by nobody.

Fix: map all five `Engine` values in `loadObject`; use the settings' default engine in the reproduction panel or state the engine in the check's notes.

**Resolution (fix round B):** Partly fixed: the Krige and Simulate method lists come from the registry (with availability per service). Reproduction panel and `ExperimentalTab::loadObject` (Variogram Studio, other agents' scope) not changed.

**Resolution (fix/leftovers):** Fixed. `ExperimentalTab::loadObject` and the map tab take the engine from the object's run or its recorded engine; the reproduction panel uses the Settings default engine, or the registry default when that engine's lags would not line up with the grid steps, and names the engine in its status. Test `test_gw_ui_vario_jobs`.

## L5. Documentation out of step with the code

Verified: **run** / **code**.

- `docs/user/kriging.md:93`: "Neither is marked as the default estimator"; `gwb services` marks `native.krige3d` (E-G-1).
- `docs/user/variogram-studio.md:73`: "No dialog for native declustering or normal scores"; `docs/user/data.md` describes both dialogs.
- `docs/dev/README.md:3` and `architecture.md`: "State: tag `i3`".
- `docs/plan.md:444`: the 13 other Gridding Studio methods "are available ... through the same adapter".
- The lists of fields that the Krige and Simulate dialogs write into the GSLIB forms (kriging.md, simulation.md) are accurate but do not say which dialog controls are ignored (H3).

Fix: correct the four statements; add an "ignored for GSLIB" column to the two dialog tables until H3 is fixed.

**Resolution (fix round B):** Fixed for kriging/simulation: kriging.md (default estimator, `gslib.kt3d` mapping table), simulation.md (GSLIB services, sill policy, seed mode), cli.md (`gwb simulate`, `gwb project settings`, `--search-angles`). The other three statements (variogram-studio.md, dev README, plan.md) were not touched.
