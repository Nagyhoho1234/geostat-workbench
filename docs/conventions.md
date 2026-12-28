# Conventions

Binding for all new Workbench code (`libs/gw_*`, apps, schemas). Source: `docs/plan.md` §3 and `docs/decisions.md`. Code-level contract: `gw/model/variogram.hpp`, `gw/model/convention/convert.hpp`, `gw/engines/services.hpp`.

## 1. Coordinates and units

- Coordinates are Cartesian, `x` east, `y` north, `z` up, in the units of the data. The Workbench never converts length units. CRS handling (`gs_crs`) is for 2D import/export only.
- Points are always 3D-capable. A dataset without a `Z` column role is 2D.
- Missing values are NaN in memory and in project files. GSLIB trimming limits (`tmin`, `tmax`) and UNEST values (−999, −99, …) become NaN on import. Gridding Studio's blank value `1.70141e38` becomes NaN at the adapter boundary.
- GeoEAS exports for GSLIB subtract `Dataset::origin_shift` from coordinates (GSLIB reads float32 in places), and imports add it back.

## 2. Angles

All angles are in **degrees**.

| Where | Convention |
|---|---|
| Unified model (`Anisotropy3`) | GSLIB `setrot.f`: `azimuth` = ang1, clockwise from north (+Y); `dip` = ang2, positive tilts the major axis **upward** (`setrot` uses β = −ang2); `plunge` = ang3, rotation about the tilted major axis |
| Experimental directions (`Direction3`) | GSLIB `gamv`: azimuth clockwise from north, dip positive up: the direction (azimuth α, dip δ) is the unit vector (sin α cos δ, cos α cos δ, sin δ) with z up (`gamv.f` uses declination 90° − dip). **Confirmed by the oracle case `gamv_dipsign`** (`tests/oracle/v1`): on data constant along (0, cos 30°, +sin 30°), azimuth 0 / dip +30 gives γ = 0 at every lag and dip −30 gives γ > 0. `vmodel` builds its lag vectors the same way |
| Search ellipsoid (`SearchParams::angles`) | Same as the model (`sang1..3`) |

Conversions at the adapter boundary:

| Source | Rule |
|---|---|
| VarioWin model `angleDeg` (CCW from +X) | `azimuth = 90° − angleDeg`; `ang2`, `ang3` as GSLIB |
| VarioWin experimental `directionDeg` (CCW from +X) | `azimuth = 90° − directionDeg` |
| Gridding Studio 2D θ (CCW from +X), polar grid angle | `azimuth = 90° − θ`; dip = plunge = 0 |

Azimuths are reduced to `[0°, 360°)`. Equivalent rotations are not normalised further; tests compare γ values, not parameters.

## 3. Variogram model

### 3.1 Lengths follow Gridding Studio

`Structure::length` is the length parameter **A as used in the formula**, not the practical range. This keeps 2D kriging bit-identical with the Surfer-validated `gs_gridding` code.

| Type | Formula (h = reduced distance / A) | GSLIB / VarioWin `a` → A |
|---|---|---|
| Spherical | `C(1.5h − 0.5h³)`, h < 1 | A = a |
| Exponential | `C(1 − e^−h)` | A = a / 3 |
| Gaussian | `C(1 − e^−h²)` | A = a / √3 |
| Power | `C·h^p`, 0 < p < 2 | A = 1, p = GSLIB `aa` (VarioWin `rangeMajor`) |
| Hole effect (GSLIB it=5) | `C(1 − cos πh)` | type `HoleEffectCos`, A = a |
| Linear (GS) | `C·h` (slope C/A) | GSLIB/VarioWin: Power with p = 1, `cc = C/A` |

The UI shows practical ranges (`VariogramModel::practical_range`: 3A exponential, √3·A Gaussian, A for compact types, none for unbounded types) and either angle convention through a units toggle.

### 3.2 Anisotropy

`anis1 = a_hmin / a_hmax`, `anis2 = a_vert / a_hmax` (GSLIB). Reduced distance for structure i:

`h_i = ‖ diag(1, 1/anis1, 1/anis2) · R(az, dip, plunge) · d ‖ / A_i`

where R is `setrot.f`'s rotation without the anisotropy factors. Values of `anis1 > 1` are allowed (axes swap).

### 3.3 Nuggets

| Field | Meaning | Maps to |
|---|---|---|
| `nugget_micro` | Micro-scale variance. Kriging stays **exact** at data points | GSLIB `c0`; VarioWin nugget; GS C_micro |
| `nugget_error` | Measurement-error variance. Kriging **smooths** at data points | GS C_err; no GSLIB/VarioWin equivalent |

γ(0) = 0; for d ≠ 0, γ(d) = `nugget_error + nugget_micro + Σ f_i(h_i)`.

Converting a model with `nugget_error > 0` to GSLIB or VarioWin is **refused** (`gw.convert.error_nugget`) unless the caller asks to fold it into `c0`; the fold is recorded as an approximation, because the estimate at data points changes.

### 3.4 Kriging variance and standard deviation (decision "Std-dev")

**Default: the Surfer convention.** The reported kriging variance / standard deviation **includes the error nugget**: for point kriging `σ²_reported = σ²_noise-free + nugget_error`. `KrigeParams::variance_includes_error_nugget = true` by default; `false` selects the noise-free-surface convention (Gridding Studio's current output). The adjustment is made in the Workbench adapter; the copied `gs_gridding` is not modified. Block kriging: nothing is added for blocks, which is Surfer's convention too (validation finding V-F8); the run carries a note. Surfer's block weights differ from Gridding Studio's (corner weight 25/384 instead of 25/324); `KrigeParams::block_rule = Surfer` selects them in `gs.kriging2d`.

### 3.5 Refusals

A conversion that cannot be exact returns an error, never a silent approximation. Detail codes (`gw::detail_code(error)`):

| Code | When |
|---|---|
| `gw.convert.unsupported_type` | Target has no such type (GSLIB/VarioWin: Logarithmic, Quadratic, RationalQuadratic, Wave, Cubic, Pentaspherical; GS: HoleEffectCos) |
| `gw.convert.error_nugget` | `nugget_error > 0` and no fold requested |
| `gw.convert.too_many_structures` | More than 4 structures for GSLIB (`MAXNST`) |
| `gw.convert.not_2d` | kb2d target with dip/plunge ≠ 0 |
| `gw.convert.sill_not_normalized` | `ToGslibOptions::require_unit_sill` and total sill ≠ 1 (tolerance 1e-6), or a unit sill requested (`require_unit_sill` / `rescale_to_unit_sill`) for an unbounded model or a zero total sill |
| `gw.convert.invalid_model` | Parameters out of range |
| `gw.convert.lmc_not_psd` | Coregionalization model not positive semi-definite (reported, never auto-fixed) |

Unit sill (contracts-v2): `require_unit_sill` refuses a model whose total sill is not 1; `rescale_to_unit_sill` divides `c0` and every `cc` by the total sill and records an approximation note. The contracts-v1 option `normalize_sill_to_one` is a deprecated alias of `rescale_to_unit_sill`.

Unified → GS 2D uses the horizontal section of each structure's ellipsoid, which is exact for every separation with dz = 0, dipping and plunging models included.

### 3.6 Coregionalization (LMC) layout

`CoregionalizationModel::models` has one row per entry of `variables`, in the same order. Either the full n × n matrix (only `i ≤ j` is read; `models[j][i]` is ignored) or the packed upper triangle (row `i` holds `n − i` models; `models[i][k]` is the pair `(i, i + k)`, `models[i][0]` the direct model of variable `i`). Cross members may have negative sills and nuggets. Positive semi-definiteness is checked per basic structure (same type, length and anisotropy) and for both nugget matrices; it is reported, never auto-fixed.

### 3.7 GSLIB variogram blocks in `.par` files

`gw/model/convention/par_variogram.hpp` (public since contracts-v2) reads and writes the four block shapes `gslib3d-2line`, `gslib2d-1line`, `indicator-nested` and `coreg-fixed`, as form values or as text lines.

## 4. Grids

- `GridDef` is GSLIB-compatible: `(xmn, ymn, zmn)` is the **centre of the first cell**; `xsiz/ysiz/zsiz` are cell sizes.
- Linear order: x fastest, then y, then z, then realization: `index = ix + nx·(iy + ny·iz)`, zero-based. This is GeoEAS grid order.
- A 2D grid has `nz = 1`. `GridDef::to_gs2d()` maps cell centres to Gridding Studio nodes one to one (`cols = nx`, `rows = ny`, `xmax = xmn + (nx−1)·xsiz`).
- `azimuth` (rotated grids) is reserved and must be 0 in v1.
- Bands are float64 in memory and in `.gwgrid`; realization stacks are float32.
- **2D data on a grid (I3; settles E-WS11-6 / E-WS12-6).** Data without a Z column lie on the grid's **first layer**, `z = zmn`, for every method that pairs data with grid nodes:
  - `native.krige3d` (estimation; cross-validation uses the `grid` argument's `zmn`, else 0 — all data share one z, so leave-one-out results do not depend on it) and the simulators `native.sgsim` / `native.sisim` place such data at `zmn` (run note in krige3d when `zmn ≠ 0`);
  - the GSLIB binder: when a program has a data Z column field and a grid Z axis (kt3d, sgsim, sisim, ik3d, cokb3d, …), the dataset has no Z column and the active grid's exported `zmn` (after the origin shift) is not 0, the exported GeoEAS file gets an extra column `z (grid zmn)` holding `zmn`, and the Z column field is bound to it (binding note). With `zmn = 0` nothing changes (GSLIB reads absent Z as 0).
  - `gs.kriging2d` and the other Gridding Studio engines are 2D only: they **refuse** a dataset with a Z column (decision E27, `gw.engines.not_2d`); the Krige dialog disables them for such datasets and for 3D grids. Data that do have a Z column keep their coordinates in the 3D methods.

### 4.1 Search neighbourhood (`SearchParams`, fix round B)

- **Search from the model** has one implementation, `engines::fill_search_from_models` (`gw/engines/search.hpp`), used by `gwb krige` / `gwb simulate`, both dialogs and the GSLIB binder: the radii that are not given (0) come from the practical ranges of the **longest bounded structure** (over every indicator model for SISIM); unbounded structures (power, linear, logarithmic) are skipped, and a model without a bounded structure leaves the search unlimited with a note. The model's angles are used unless the caller gives angles (`gwb krige --search-angles`).
- A request's search ellipsoid reaches the GSLIB programs too: the GSLIB services pass it as `BindingContext::session_search`, which wins over the schema's `search.from` rule.
- **`max_per_octant` (decision E-V-5).** One number, two sector rules:
  - `native.krige3d`, `native.sgsim` / `native.sisim` and the GSLIB programs (kt3d `noct`, sgsim/sisim `noct`) use **GSLIB octants**: the eight sign combinations of (dx, dy, dz) in the unrotated frame. Data on a plane (2D, dz = 0) fall into **4** of them, so at most `4 · n` data are used.
  - `gs.kriging2d` uses **eight 45° sectors** of the search ellipse, at most `8 · n` data.
  - To compare `gs.kriging2d` with the other estimators on 2D data, give the GSLIB-octant engines twice the value. The Krige and Simulate dialogs say the same in the tooltip of "per octant". 0 = no octant search everywhere.

## 5. Data columns in GSLIB forms

GSLIB column numbers are **1-based**, 0 = not used. The binder writes column indices of the GeoEAS file it exports, never indices of the in-memory dataset.

## 6. Weights, transforms, seeds

- Declustering weights are normalised to mean 1 (GSLIB convention) and live on the dataset as a `WeightSet`. A row without a weight is NaN in every `WeightSet`, whichever engine made it (GSLIB declus writes -999 for trimmed rows; the import maps it to NaN).
- **Indicator coding (D-05).** A continuous indicator at cutoff c is the cdf indicator of ik3d, sisim and postik: i(z; c) = 1 if z <= c, else 0 (`gw::indicator_code`). A value equal to the cutoff counts as below. `vw.directional`, `native.gridded`, `native.sisim` and the reproduction check use it. GSLIB gamv/gam code ivtype 9 as the complement with ties above (0 if z < c, else 1); the variogram is the same unless data sit exactly at the cutoff, and the head/tail means are 1 − F instead of F. `DirectionalCurve::categorical` marks a categorical indicator (ivtype 10).
- **Missing values sent to GSLIB (D-01, amends WS8-2).** One export rule for every path (`gw/gslib/exchange.hpp`): NaN in point data is written as 1e30 and the binder binds `tmin = -1e21`, `tmax = 1e21`; a GridStack written as GSLIB input has NaN as -1e30. The sentinel lies outside the limits, so `v >= tmax`, `v > tmax` and `v < tmin` all trim it. Importers read values >= 1e21 or < -1e21 as NaN.
- **Text precision (D-17).** GeoEAS and `.trn` files are written with the shortest text that reads back as the same double.
- A `TransformTable` is the content of a GSLIB `.trn` file: `(z, y)` pairs sorted by z, plus tail options (`ltail/ltpar/utail/utpar`) and `zmin/zmax`.
- Random seeds come from `Project::draw_seed()`: the project's fixed seed when one is set (`ModellingSettings::fixed_seed`), else `Project::next_seed()` (odd, distinct per call). Every seed used is recorded in the RunRecord.

## 6.1 Modelling settings (`Project::settings()`, fix round B)

One value per project, saved in `project.json` (`"settings"`, see gwproj-v1.md §2), reset to the defaults by a new project, read by every window, the GSLIB binder (`BindingContext::from_active`), `gwb` (`gwb project settings`) and re-run:

| Setting | Default | Used by |
|---|---|---|
| `sill_policy` (`require` / `rescale` / `as-is`) | `require` | normal-score SGSIM: `native.sgsim`, `gslib.sgsim`, the sgsim Toolbox form. Require refuses a total sill ≠ 1 (`gw.convert.sill_not_normalized`), Rescale divides the nuggets and bounded sills by the total (an `approximation:` note), As-is keeps them (a `warning:` note). |
| `fold_error_nugget` | off | GSLIB programs and native SGSIM: an error nugget is refused unless folded into the nugget effect (`approximation:` note). |
| `fixed_seed` | none (seed sequence) | every simulation (`Project::draw_seed`). |
| `variance_includes_error_nugget` | on (Surfer) | the std-dev convention of point kriging (§3.4): every estimator and the Krige dialog. |
| `azimuth_angles` | off (VarioWin angles) | angle display of the Variogram Studio (§2). |

## 6a. Experimental variograms and declustering parameters (contracts-v2)

- `LagBin::pairs` is the number of **distinct** data pairs in the bin for every engine: an unordered pair counts once, also for omnidirectional curves. GSLIB `gamv` counts each omni pair twice; the `gamv` importer (WS8, not written yet) must halve those counts. The VarioWin directional engine and the Gridding Studio polar grid already count distinct pairs. In a `VariogramMap`, a pair is counted in the cells of both h and −h.
- **Bin layout (D-04).** `ExperimentalVariogram::bin_layout` says how the lags are laid out; every engine sets it and `.gwproj` stores it (older files: the engine's layout). `centred_on_multiples`: bin k = 0 … nlags centred on k·lag_spacing ± lag_tol, bin 0 holds the pairs closer than lag_tol (`vw.directional`, `gslib.gamv`, GSLIB gamv lag il ↔ k = il − 2). `half_open_from_zero`: [k·lag, (k+1)·lag), centre (k + ½)·lag (`gs.polar_grid`). `grid_steps`: lag k = 1 … nlags is k grid steps, centre k·|step| (`native.gridded`, GSLIB gam). `gw::is_zero_lag(bin)` finds bin 0 of the first layout; the other layouts have none.
- **Standardised sills (M2).** `ExperimentalVariogram::standardized` / `VariogramMap::standardized` are true when the values were divided by the data variance (GSLIB `isill = 1`, `ExpVarParams::standardize_sill`). Every engine and schema defaults to unstandardised.
- **Standardised semivariogram estimator (N-34).** `Estimator::StandardizedSemivariogram` is γ(h) / (σ_head(h)·σ_tail(h)) with the head and tail standard deviations of the pairs in each lag, in every engine (`vw.directional`, `gs.polar_grid`, `native.gridded`). It is not the same as `standardize_sill`, which divides a semivariogram by the global variance; the reproduction check copies the data curve's `standardized` flag to the realization curves (N-35).
- `DeclusParams::minimize_mean` maps to GSLIB `iminmax`: `true` ↔ 0 (look for the minimum declustered mean), `false` ↔ 1 (maximum), as in GSLIB's `declus.par`.

## 6b. Runs, services and curves (contracts-v3, I2)

All changes are additive; contracts-v2 code compiles unchanged.

- **Event order (C2).** `Project::execute/undo/redo` update the undo and redo stacks *before* delivering the batch, so a listener reads `can_undo()`, `undo_label()` of the new state. The GUI's queued undo-state refresh (E-WS9-7) is gone.
- **Run completion (C2).** `Project::finish_run(ObjectId, RunCompletion)` sets the state, outputs and console tail as before and also records the process exit code (`RunRecord::exit_code`, informative only) and run notes, which are appended to `RunRecord::notes` after the binding notes. The old overload remains. The GSLIB `RunOrchestrator` always passes the exit code.
- **Estimator notes channel (C4).** `IEstimator::run_notes()` returns the notes of the last `run()`/`cross_validate()` on that instance (default: none); callers copy them into `RunCompletion::notes`. `native.krige3d` and `gs.kriging2d` report conventions such as "block kriging: the error nugget is not added".
- **Cross-validation grid (C4).** `IEstimator::cross_validate(..., const GridDef* grid = nullptr)`: the target grid of the estimation the cross-validation accompanies. `native.krige3d` uses it as kt3d's super-block grid when the GSLIB tie order is requested; `gs.kriging2d` ignores it.
- **Variogram maps (C4).** `ServiceKind::VariogramMapEngine` / `IVariogramMapEngine::compute(Dataset, ExpVarParams, JobContext) → VariogramMap`. It uses `variables[0]`, `lag_spacing`, `nlags` (cells per half axis), `weight_set`, trimming, `standardize_sill` and `polar_angle_sectors`; `directions` are ignored. Services: `gs.polar_grid.map` (default; polar-grid sectors rasterised by `rasterize_sector_curves`, the Variogram Studio map; N-32: two angular bins per sector so each pair falls in exactly one sector, and the raster looks lag bins up by `lag_center`, N-4) and `gslib.varmap` (GSLIB varmap on points, 2D, unweighted).
- **Model curves (C2/C3 helper).** Model curves are not project objects. `gw/model/model_curve.hpp`: `model_curve(model, direction, lag, nlags)` gives γ at k·lag (k = 1..nlags) along a direction, the layout of GSLIB `vmodel` output; `model_curves_like(model, ev)` follows an experimental variogram's directions. A GSLIB run with a `model_curve` output validates the file and adds a run note.
- **Registration (application level).** `gw::app::register_all_services(registry, options)` in the new library `libs/gw_app` (it may depend on gw_engines, gw_estim and gw_gslib) registers `gs.*`, `vw.*`, `native.krige3d` and `gslib.gamv`/`gslib.varmap`. The GUI session and `gwb` (`gwb services`) use it.
- **Phased GSLIB runs (C5 library, not a header contract).** `RunOrchestrator::prepare` (UI thread: stage, begin_run) → `execute` (any QThread, no project; stdout and stderr merged) → `complete` (UI thread: check, import, finish_run). `run()` is the three in sequence.

## 6c. Simulation options and reproduction checks (contracts-v4, I3)

All changes are additive; contracts-v3 code compiles unchanged.

- **Simulator notes channel (C4).** `ISimulator::run_notes()` (virtual, default none) returns the notes of the last `run()` on that instance, like `IEstimator::run_notes()`. `native.sgsim` and `native.sisim` override it; the GUI copies them into `RunCompletion::notes`.
- **SimParams (C4).** New fields, defaults = contracts-v3 behaviour: `max_previous_nodes` (GSLIB nodmax; < 0 = `search.max_data`), `categorical` (SISIM), `global_distribution` (SISIM global cdf/pdf at the cutoffs, empty = from the data), `zmin`/`zmax`, `lower_tail`/`middle_tail`/`upper_tail` (`TransformTable::Tail`: 1 linear, 2 power, 3 tabulated, 4 hyperbolic upper; SGSIM uses lower/upper for the normal-score table it builds itself), `weight_set` (SGSIM's own normal-score table, SISIM's global cdf and tabulated tails). `estim::effective_options(SgsimOptions|SisimOptions, SimParams)` applies them: a SimParams field that differs from its default replaces the option. The free functions `estim::sgsim/sisim` and the registered services both call it, so `SimParams` alone configures a run made through the registry.
- **Reproduction checks (C2).** `ReproductionCheck::realizations`: the 0-based stack realizations used, in the order of `realization_variograms`. `.gwproj`: `reproduction_check` payload schema version 2 (key `realizations`); version-1 payloads are migrated on reading to `0 … n-1` (WS12 always used every realization in order).
- `normalize_sill_to_one` (deprecated since contracts-v2, E40) is still kept: removing it is not additive (E46).

## 7. Errors and identifiers

- Errors are `gs::core::Error`. Workbench codes are dotted, lower-case strings at the start of `Error::detail` (`"gw.convert.error_nugget"` or `"gw.convert.error_nugget: <text>"`). Unimplemented paths return `gw.not_implemented`.
- Object ids are random RFC 4122 version-4 UUIDs, written as lower-case `8-4-4-4-12` hex.
