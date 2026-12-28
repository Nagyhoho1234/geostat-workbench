I've launched six parallel code-review tracks covering `gw_model`, `gw_estim`, `gw_engines` (+ `gs_*`/`vw_*` glue), `gw_gslib` (+ `wg_*`/GSLIB glue), `gw_app` + `apps/*`, and `gw_ui`. I'll verify every candidate finding directly in the code before compiling the final report.
`gw_app` and `apps/*` review completed; waiting on the remaining five tracks (`gw_model`, `gw_estim`, `gw_engines`, `gw_gslib`, `gw_ui`).
`gw_ui` review completed as well; waiting on the remaining four tracks (`gw_model`, `gw_estim`, `gw_engines`, `gw_gslib`).
`gw_engines` review completed; waiting on `gw_model`, `gw_estim`, and `gw_gslib`.
`gw_model` review completed; waiting on `gw_estim` and `gw_gslib`.
`gw_estim` review completed; waiting on `gw_gslib`. Once all tracks report in, I'll directly verify every finding in the source files and assemble the final report.
All six review tracks have finished. I'm now directly reading the relevant code across each library to verify every candidate bug and exact line number before compiling the final report.
Below is the complete list of verified bugs found in the read-only review of Geostatistics Workbench (`libs/gw_*`, `apps/*`, and their glue with `libs/imported/*`, `schemas/gslib/*`, and `third_party/gslib/*`).

---

## High Severity

### N-1 — Unsigned underflow and out-of-bounds crash in `sim::draw_path`
- **Severity:** high
- **Location:** [libs/gw_estim/src/sim/sim_common.cpp:413-423](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sim_common.cpp#L413-L423)
- **Defect:** When `levels[0]` is empty (`b == 0` and `path.size() == 0` after `path.insert`), `path.size() - 1` underflows `std::size_t` to `SIZE_MAX`, causing `i > b` to evaluate true and executing `std::swap(path[SIZE_MAX], path[j])` on an empty vector.
- **Concrete failing scenario:** Run `sgsim` or `sisim` with `assign_data_to_nodes = true` and `multiple_grid_levels = 3` (`s = 8`) on a `5×5×1` grid with a datum at `(0, 0)` (or any grid where all coarse-level nodes or all grid cells have assigned data): `levels[0]` is empty and `draw_path()` crashes with an out-of-bounds write.
- **Suggested fix:** Skip shuffling when `lv.size() <= 1` (`if (lv.size() <= 1) continue;` before the Fisher–Yates loop).

### N-2 — Double-to-`int64_t` overflow UB in `NeighborSearch::gather_bins` drops all bins except bin 0
- **Severity:** high
- **Location:** [libs/gw_estim/src/search.cpp:84-90](file:///C:/gw/wt/neon-review/libs/gw_estim/src/search.cpp#L84-L90), [libs/gw_estim/src/search.cpp:159](file:///C:/gw/wt/neon-review/libs/gw_estim/src/search.cpp#L159), [libs/gw_estim/src/search.cpp:190-195](file:///C:/gw/wt/neon-review/libs/gw_estim/src/search.cpp#L190-L195)
- **Defect:** When `radii[0] < 1e20` and `x.size() > 64` (spatial bins enabled), an unlimited minor/vertical radius (`>= 1e20`) or `TieOrder::GslibKb2d` sets `half_extent_[a]` to `1e30`, making `hi = (c[a] + half_extent_[a] - bmin_[a]) / bsiz_[a]` exceed `INT64_MAX`. Casting `std::floor(hi)` to `std::int64_t` before clamping is undefined behavior; on x86-64 `cvttsd2si` produces `INT64_MIN`, which `std::clamp` maps to `b1[a] = 0`, silently skipping all data in bins `1..nb_[a]-1`.
- **Concrete failing scenario:** 3D dataset with 100 samples spanning `z ∈ [0, 100]` (`nb_[2] > 1`) searched with cylindrical radii `{50.0, 50.0, 1e21}` (or `TieOrder::GslibKb2d` with `radii[0] = 50.0`): `b1[2]` clamps to `0`, omitting every sample outside the bottom Z bin.
- **Suggested fix:** Clamp `lo` and `hi` in `double` against `[0.0, static_cast<double>(nb_[a] - 1)]` before casting to `std::int64_t`.

### N-3 — Off-diagonal covariance in `krige3d.cpp` omits `coincident()` and `nugget_error`
- **Severity:** high
- **Location:** [libs/gw_estim/src/krige3d.cpp:250-259](file:///C:/gw/wt/neon-review/libs/gw_estim/src/krige3d.cpp#L250-L259), [libs/gw_estim/src/krige3d.cpp:355-360](file:///C:/gw/wt/neon-review/libs/gw_estim/src/krige3d.cpp#L355-L360)
- **Defect:** For off-diagonal matrix entries (`i != j`), `Engine::solve` calls `cov_.cov()` directly instead of using `coincident()` and excluding `nugget_error`. Near-duplicate points (`0 < d <= zero_tol`) with `nugget_micro > 0` are treated as non-coincident on the LHS (`c0 - nugget_micro`) but coincident on the RHS (`c0`), violating positive semi-definiteness and producing negative kriging variances; exact replicate points under `nugget_error > 0` receive `c0` off-diagonal instead of `c0 - nugget_error`, making the matrix singular (`NaN`).
- **Concrete failing scenario:** (1) Model with `nugget_micro = 1.0`, Spherical(`sill = 1, length = 10`), samples at `(0,0,0, v=10)`, `(1e-9,0,0, v=10)`, `(100,0,0, v=10)`: point SK at `(0,0,0)` yields `var ≈ -0.667` and `est ≈ 13.333`. (2) Model with `nugget_error = 0.5` and two replicate assays at `(0,0,0)`: every node including both replicates returns `NaN`.
- **Suggested fix:** For `i != j`, evaluate `coincident(dx, dy, dz) ? c0 - cov_.nugget_error() : cov_.cov(dx, dy, dz)`.

### N-4 — `rasterize_sector_curves` indexes sparse `PolarGridEngine` lags by dense radial bin index
- **Severity:** high
- **Location:** [libs/gw_engines/src/variogram_map.cpp:45-54](file:///C:/gw/wt/neon-review/libs/gw_engines/src/variogram_map.cpp#L45-L54) (glue with [libs/gw_engines/src/gs/polar_grid_engine.cpp:97-111](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/polar_grid_engine.cpp#L97-L111) and [libs/imported/gs_gridding/src/variogram_exp.cpp:1049-1051](file:///C:/gw/wt/neon-review/libs/imported/gs_gridding/src/variogram_exp.cpp#L1049-L1051))
- **Defect:** `PolarVariogramGrid::slice_cone` skips empty radial bins, so `ev.curves[k].lags` is sparse. `rasterize_sector_curves` indexes `c.lags[bin]` assuming a dense array, shifting all lags after any empty inner bin inward toward the origin and leaving outer bins `NaN`.
- **Concrete failing scenario:** `lag_spacing = 1.0`, `nlags = 5`, minimum sample spacing `>= 2.0`: sector `k` has 0 pairs in `[0,1)` and `[1,2)` and 10 pairs in `[2,3)` (`value = 4.2`), so `c.lags.size() == 1`. Pixels at `h = 0.5` (`bin = 0`) display `4.2`, while pixels at `h = 2.5` (`bin = 2`) display `NaN`.
- **Suggested fix:** Bucket each sector's `c.lags` into a dense array of size `nlags` indexed by `static_cast<std::size_t>(std::floor(b.lag_center / lag))` before rasterizing.

### N-5 — `PolarGridEngine` silently computes pseudo-cross-variogram when head/tail have different missing rows
- **Severity:** high
- **Location:** [libs/gw_engines/src/gs/polar_grid_engine.cpp:73-82](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/polar_grid_engine.cpp#L73-L82) (glue with [libs/imported/gs_gridding/src/variogram_exp.cpp:880-917](file:///C:/gw/wt/neon-review/libs/imported/gs_gridding/src/variogram_exp.cpp#L880-L917))
- **Defect:** `head` and `tail` samples are extracted independently from `data`, so any row missing or trimmed in only one variable produces mismatched sample vectors. `PolarVariogramGrid::compute_cross` then marks the data non-collocated and silently computes the non-negative pseudo-cross-variogram $\frac{1}{2N}\sum (z_{1i}-z_{2j})^2$ instead of the classical cross-semivariogram.
- **Concrete failing scenario:** 2D dataset where `Z2 = -Z1` and 1 row has `Z2 = NaN`: requesting `Estimator::CrossSemivariogram` returns strictly positive values instead of negative cross-semivariogram values.
- **Suggested fix:** For `Estimator::CrossSemivariogram`, extract only jointly valid rows where X, Y, `vp.head`, and `vp.tail` are all finite and within `[tmin, tmax)`.

### N-6 — `gs_kriging_adapter.cpp` silently downgrades x-only or y-only `UniversalDrift` to `Ordinary` kriging
- **Severity:** high
- **Location:** [libs/gw_engines/src/gs/gs_kriging_adapter.cpp:50-56](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/gs_kriging_adapter.cpp#L50-L56)
- **Defect:** `const bool lin = t[0] && t[1];` is followed by `else if (!lin && !t[3] && !t[4] && !t[6]) cfg.drift = D::Ordinary;`. Because `!lin` is true when exactly one of `t[0]` or `t[1]` is set, partial linear drift silently runs Ordinary Kriging instead of returning `not_implemented`.
- **Concrete failing scenario:** Run `gs.kriging2d` with `type = UniversalDrift` and `drift_terms = {true, false, false, ...}` (x-only drift): succeeds silently as Ordinary Kriging with the X drift dropped.
- **Suggested fix:** Change `!lin` in the `Ordinary` branch to `!t[0] && !t[1]`.

### N-7 — `LmFitter` drops vertical 3D curves (`az_tol >= 90, dip = ±90`) as omnidirectional
- **Severity:** high
- **Location:** [libs/gw_engines/src/vw/lm_fitter.cpp:113-120](file:///C:/gw/wt/neon-review/libs/gw_engines/src/vw/lm_fitter.cpp#L113-L120)
- **Defect:** `is_omni` checks only `c->dir.az_tol >= 90.0` without checking `dip_tol >= 90.0`. Standard 3D vertical curves (`dip = ±90°, dip_tol = 15..22.5°, az_tol = 90°`) set `mode3d = true` and are immediately discarded from `directional`.
- **Concrete failing scenario:** Fit a 3D experimental variogram containing North (`az=0, az_tol=22.5, dip=0`), East (`az=90, az_tol=22.5, dip=0`), and Vertical (`az=0, az_tol=90, dip=90, dip_tol=22.5`) curves with `vw.lm`: the vertical curve is dropped, leaving `usable = 2 < 3` and failing with `not_implemented` (or with 3+ horizontal curves, leaving `rangeVert` completely unconstrained).
- **Suggested fix:** Treat a curve as omnidirectional only when `c->dir.az_tol >= 90.0 && (c->dir.dip_tol >= 90.0 || c->dir.dip == 0.0)`.

### N-8 — `PowellFitter` freezes `anis1` and `azimuth` on all 3D fits and skips `start.validate()`
- **Severity:** high
- **Location:** [libs/gw_engines/src/gs/powell_fitter.cpp:90-95](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/powell_fitter.cpp#L90-L95), [libs/gw_engines/src/gs/powell_fitter.cpp:121-135](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/powell_fitter.cpp#L121-L135), [libs/gw_engines/src/gs/powell_fitter.cpp:140-145](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/powell_fitter.cpp#L140-L145)
- **Defect:** `horizontal` is `false` whenever any dipping/vertical curve is present, which disables both `fit_anis1` and `fit_az` even when `>= 2` horizontal azimuths are provided and `fix_anisotropy_ratios`/`fix_angles` are `false`. Furthermore, `start.validate()` is only checked via `to_gs_model(start)` in the `horizontal` branch, leaving invalid 3D start models unvalidated.
- **Concrete failing scenario:** Fit a 3D anisotropic variogram with North, East, and Vertical curves via `gs.powell` with `fix_anisotropy_ratios = false`: `anis2` is fitted, but `anis1` remains frozen at `1.0`.
- **Suggested fix:** Call `start.validate()` unconditionally at the start of `fit()`, collect horizontal azimuths from flat directional curves, and remove `&& horizontal` from `fit_anis1` and `fit_az`.

### N-9 — `reproduction.cpp` corrupts omnidirectional realization variograms on anisotropic grids
- **Severity:** high
- **Location:** [libs/gw_engines/src/gridded/reproduction.cpp:50-72](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/reproduction.cpp#L50-L72), [libs/gw_engines/src/gridded/reproduction.cpp:172-176](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/reproduction.cpp#L172-L176), [libs/gw_engines/src/gridded/reproduction.cpp:204-217](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/reproduction.cpp#L204-L217)
- **Defect:** `pool()` combines X, Y, and Z axis curves by step index `l` instead of lag distance. When cell sizes differ (`xsiz != ysiz` or `xsiz != zsiz`), each bin averages incompatible distances and `mean_distance` jumps backwards once the coarser axes run out of pairs, breaking `interpolate()`'s monotonicity assumption and `h > pts.back().first` cutoff.
- **Concrete failing scenario:** 3D grid `10×10×20` with `xsiz = 10, ysiz = 10, zsiz = 1` and an omnidirectional data variogram up to `hmax = 80`: at `l = 9` X/Y have 0 pairs so `mean_distance` drops from `~30.6` back to `10.0`, ending at `19.0`, and `interpolate()` returns `NaN` for all data lags `h > 19`.
- **Suggested fix:** Either scale axis steps to a common lag spacing (as in `gridded_engine.cpp:60-65`) or interpolate each axis curve at the requested data lag distances before pair-weighted pooling.

### N-10 — Categorical indicator PDF bound as cumulative CDF in `gw_gslib` (`sisim`, `ik3d`, etc.)
- **Severity:** high
- **Location:** [libs/gw_gslib/src/binder.cpp:354-358](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/binder.cpp#L354-L358), [libs/gw_gslib/src/engine_services.cpp:419-442](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/engine_services.cpp#L419-L442)
- **Defect:** When `ivtype == 0` (categorical indicators), GSLIB (`sisim.f`, `ik3d.f`, `beyond.f:53-62`, `ordrel.f:64-72`) expects `cdf`/`gcdf` to contain category proportions summing to 1 (a PDF), not cumulative probabilities. `bind_cutoffs()` unconditionally computes cumulative `cdf_at(s, c)`, affecting both Toolbox runs and `gslib.sisim` when `p.categorical == true` and `p.global_distribution` is empty.
- **Concrete failing scenario:** 3-facies dataset `{1, 2, 3}` with proportions `[0.3, 0.4, 0.3]` run through `gslib.sisim` (`categorical = true`, empty `global_distribution`) or Toolbox `sisim`/`ik3d` with `ivtype = 0`: the binder writes `[0.3, 0.7, 1.0]`, causing facies 3 to have zero unconditional probability and distorting SK proportions to `[0.15, 0.35, 0.50]`.
- **Suggested fix:** When the schema has `ivtype` and `number_value(values_, "ivtype") == 0.0`, compute category probabilities $P(\lfloor z + 0.5 \rfloor = \lfloor c + 0.5 \rfloor)$ instead of cumulative `cdf_at(s, c)`.

### N-11 — Re-running `postsim`, `postsim2`, or `gam` always fails because `rerun_binding()` omits `GridStack`
- **Severity:** high
- **Location:** [libs/gw_gslib/src/rerun.cpp:56-63](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/rerun.cpp#L56-L63)
- **Defect:** The `ObjectKind` switch in `rerun_binding()` has no case for `ObjectKind::GridStack`, so `c.realizations_input` is never restored when preparing a GSLIB re-run.
- **Concrete failing scenario:** Run `postsim`, `postsim2`, or `gam` on a `GridStack`, then invoke `prepare_rerun()` on the resulting `RunRecord`: `"realiz.dat"` is never exported to the staging directory and GSLIB fails with `ERROR datafl does not exist!`.
- **Suggested fix:** Add `case ObjectKind::GridStack: c.realizations_input = Ref<GridStack>{*id}; break;` to the switch in `rerun.cpp`.

### N-12 — Default `SearchParams::radii` (`1e21`) overflows float32 `radsqd` in `gslib.kt3d`, breaking Universal Kriging
- **Severity:** high
- **Location:** [libs/gw_gslib/src/engine_services.cpp:170-175](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/engine_services.cpp#L170-L175) (interacting with [third_party/gslib/kt3d/kt3d.f:486-496](file:///C:/gw/wt/neon-review/third_party/gslib/kt3d/kt3d.f#L486-L496), [third_party/gslib/kt3d/kt3d.f:832](file:///C:/gw/wt/neon-review/third_party/gslib/kt3d/kt3d.f#L832), [third_party/gslib/kt3d/kt3d.f:1187](file:///C:/gw/wt/neon-review/third_party/gslib/kt3d/kt3d.f#L1187))
- **Defect:** `session_of()` forwards `SearchParams::radii` (`{1e21, 1e21, 1e21}` by default) verbatim into GSLIB `.par` files. In 32-bit Fortran `REAL`, `radsqd = radius * radius` overflows $(10^{21})^2$ to `+Inf`, causing `resc = 1.0 / ((4.0 * radsqd) / covmax)` in `kt3d.f:488-496` to underflow to `0.0` and zeroing every polynomial drift column in the kriging matrix.
- **Concrete failing scenario:** Call `GslibKt3dEstimator::run()` with default `KrigeParams::search` and `type = KrigeParams::Type::UniversalDrift` (e.g., linear X/Y drift): every kriging system is singular and every grid node is returned as `NaN`.
- **Suggested fix:** Clamp unlimited/huge search radii (`>= 1e18`) in `engine_services.cpp` to a finite float32-safe radius (e.g., a multiple of the combined data+grid bounding-box diagonal, capped well below `1e18`).

### N-13 — Data race on process-global `OMP_NUM_THREADS` in `run_process()`
- **Severity:** high
- **Location:** [libs/gw_gslib/src/orchestrator.cpp:295-305](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/orchestrator.cpp#L295-L305)
- **Defect:** `run_process()` mutates the process-global environment via `qputenv`/`qunsetenv` without synchronization even though GSLIB runs execute on worker threads. Concurrent runs or concurrent `std::getenv()` calls (`default_schemas_dir()`, `default_gslib_bin_dir()`) trigger a data race (UB on POSIX) and can permanently overwrite or leak `OMP_NUM_THREADS`.
- **Concrete failing scenario:** Run two GSLIB operations concurrently on worker threads (e.g., `GslibGamvEngine` with `omp_threads = 4` and `RunOrchestrator` with `omp_threads = 1`): thread B captures thread A's temporary value in `prev` and restores it after thread A unsets it, or races inside `getenv`/`setenv`.
- **Suggested fix:** Pass `QProcessEnvironment` directly to `ProcessRunner` (`m_process.setProcessEnvironment(...)`) instead of mutating the parent process's global environment.

### N-14 — Six GSLIB plotting schemas omit `"invocation": "stdin"`, causing indefinite hangs
- **Severity:** high
- **Location:** [schemas/gslib/locmap.json:1-4](file:///C:/gw/wt/neon-review/schemas/gslib/locmap.json#L1-L4) (also `pixelplt.json`, `probplt.json`, `qpplt.json`, `scatplt.json`, `bivplt.json`; glued via [libs/imported/wg_core/src/ProgramSchema.cpp:15-18](file:///C:/gw/wt/neon-review/libs/imported/wg_core/src/ProgramSchema.cpp#L15-L18) and [third_party/gslib/locmap/locmap.f:86-87](file:///C:/gw/wt/neon-review/third_party/gslib/locmap/locmap.f#L86-L87))
- **Defect:** These six Fortran executables do not call `getarg`; they unconditionally prompt and read the `.par` filename from stdin (`read(*,'(a20)') str(1:20)`). Because their JSON schemas omit `"invocation": "stdin"`, `loadProgramSchema()` defaults to `InvocationMode::Argv`, leaving stdin open and empty so the child process blocks forever.
- **Concrete failing scenario:** Execute `locmap`, `pixelplt`, `probplt`, `qpplt`, `scatplt`, or `bivplt` via `RunOrchestrator` with default `timeout == 0`: the child prints `Which parameter file do you want to use?` and hangs indefinitely.
- **Suggested fix:** Add `"invocation": "stdin"` to all six schemas (and handle `vargplt`'s interactive stdin prompt separately).

### N-15 — Stack buffer overflow on startup in `sgsim.f`, `newcokb3d.f`, and `histplt.f`
- **Severity:** high
- **Location:** [third_party/gslib/sgsim/sgsim.f:77-78](file:///C:/gw/wt/neon-review/third_party/gslib/sgsim/sgsim.f#L77-L78), [third_party/gslib/sgsim/sgsim.f:91-93](file:///C:/gw/wt/neon-review/third_party/gslib/sgsim/sgsim.f#L91-L93), [third_party/gslib/newcokb3d/newcokb3d.f:64](file:///C:/gw/wt/neon-review/third_party/gslib/newcokb3d/newcokb3d.f#L64), [third_party/gslib/newcokb3d/newcokb3d.f:87-89](file:///C:/gw/wt/neon-review/third_party/gslib/newcokb3d/newcokb3d.f#L87-L89), [third_party/gslib/histplt/histplt.f:65](file:///C:/gw/wt/neon-review/third_party/gslib/histplt/histplt.f#L65), [third_party/gslib/histplt/histplt.f:90-92](file:///C:/gw/wt/neon-review/third_party/gslib/histplt/histplt.f#L90-L92)
- **Defect:** All three Fortran programs declare `str` as `character str*40` (or `str*80` in `histplt.f`) and immediately execute `do i=1,512; str(i:i) = ' '; end do`, writing 432–472 bytes past the end of `str` into adjacent local memory.
- **Concrete failing scenario:** Any invocation of `sgsim`, `newcokb3d`, or `histplt` corrupts stack/local memory on startup and immediately aborts in Debug builds with bounds checking (`-fcheck=bounds` / `/check:bounds`).
- **Suggested fix:** Widen `str` to `str*512` (matching `sgsim_fc.f`/`nscore.f`) or loop `do i=1,len(str)`.

### N-16 — Dataset sidecar crash recovery retains stale `part_revisions`
- **Severity:** high
- **Location:** [libs/gw_model/src/persistence.cpp:235-241](file:///C:/gw/wt/neon-review/libs/gw_model/src/persistence.cpp#L235-L241), [libs/gw_model/src/project_io.cpp:81-83](file:///C:/gw/wt/neon-review/libs/gw_model/src/project_io.cpp#L81-L83), [libs/gw_model/src/project_io.cpp:188](file:///C:/gw/wt/neon-review/libs/gw_model/src/project_io.cpp#L188)
- **Defect:** When recovering from a crash between renaming `data/<id>.gwcol` and `objects/<id>.json`, `decode_object` adopts the sidecar's newer `ds` and `srev` but leaves `info.part_revisions` populated from the stale `objects/<id>.json`, which `Project::open()` then keeps verbatim.
- **Concrete failing scenario:** Dataset `D` (rev 1, columns `X, Y, Au`) has dependent `V` on `"column:Au"` at rev 1. Modify `Au`, add column `Ag` (rev 2), and crash after writing `.gwcol` before renaming `objects/<id>.json`. On reopen, `is_stale(V)` falsely returns `false` (`part_revs["column:Au"] == 1`) and `"column:Ag"` is missing from `part_revs`, making new dependents on `Ag` permanently stale.
- **Suggested fix:** Persist `"part_revisions"` in `.gwcol`'s header extra JSON (and restore it on recovery), or clear `info.part_revisions` when the sidecar wins so `Project::open()` rebuilds them at `e.rev`.

### N-17 — Crash during save after `undo()` corrupts or refuses to open Dataset/Grid projects
- **Severity:** high
- **Location:** [libs/gw_model/src/persistence.cpp:235-250](file:///C:/gw/wt/neon-review/libs/gw_model/src/persistence.cpp#L235-L250)
- **Defect:** Sidecar crash recovery only triggers when `srev > info.rev`. After `undo()`, a Dataset or Grid has a lower revision than the previously saved `objects/<id>.json`; if a crash occurs after writing the rolled-back sidecar and before renaming `objects/<id>.json`, `srev > info.rev` is false and `decode_object` pairs rev-1 column/grid data with rev-2 object metadata.
- **Concrete failing scenario:** Save a 3-column dataset (rev 1), replace with a 4-column dataset whose `Variable` role is column index 3 (rev 2) and save, call `undo()` (back to rev 1, 3 columns), and crash during `save()` after `.gwcol` is renamed. `Project::open()` fails with `gw.persist.corrupt` because role index `3 >= 3`.
- **Suggested fix:** Since sidecars are always written before `objects/<id>.json`, trigger sidecar recovery whenever `srev != 0 && srev != info.rev` (and update/clear `info.part_revisions`).

### N-18 — Locale-dependent `std::snprintf` corrupts GSLIB `.par` and GeoEAS output under comma-decimal locales
- **Severity:** high
- **Location:** [libs/gw_model/src/convention/par_variogram.cpp:22-26](file:///C:/gw/wt/neon-review/libs/gw_model/src/convention/par_variogram.cpp#L22-L26), [libs/gw_model/src/geoeas.cpp:158-167](file:///C:/gw/wt/neon-review/libs/gw_model/src/geoeas.cpp#L158-L167)
- **Defect:** Both files format doubles using `std::snprintf`, which obeys `LC_NUMERIC` (initialized to the system locale by `QCoreApplication`). Under European locales (`de_DE`, `fr_FR`, `hu_HU`), `snprintf` emits decimal commas (`0,2`), which Fortran list-directed `read(*)` and `geoeas::parse()` treat as field separators.
- **Concrete failing scenario:** Under a comma-decimal locale: `par::write_lines()` writes `"1  0,2"`, which Fortran parses as `nst = 1, c0 = 0` and misaligns subsequent fields; `geoeas::format()` with `precision > 0` writes `"1,5 2,5"`, failing `geoeas::parse()`.
- **Suggested fix:** Replace `std::snprintf` with locale-independent `std::to_chars(..., std::chars_format::general, prec)`.

### N-19 — `csv::sniff_delimiter` picks Comma over Tab/Semicolon on headerless European CSV files
- **Severity:** high
- **Location:** [libs/gw_model/src/csv.cpp:62-76](file:///C:/gw/wt/neon-review/libs/gw_model/src/csv.cpp#L62-L76)
- **Defect:** `sniff_delimiter` chooses the consistent delimiter with the largest per-line count (`first > best_count`) instead of stopping at the highest-priority consistent delimiter (`Tab` > `Semicolon` > `Comma`). On any headerless N-column file with decimal commas, every row has N commas vs N-1 semicolons/tabs, so Comma wins and corrupts every field.
- **Concrete failing scenario:** `csv::parse("1,5;2,5;3,5\n4,5;5,5;6,5\n")` picks `Delimiter::Comma`, splits each row into 4 fields (`"1"`, `"5;2"`, `"5;3"`, `"5"`), drops the middle columns as text, and returns corrupted numeric data `[1, 4]` and `[5, 5]`.
- **Suggested fix:** Return the first delimiter in `order` (`Tab`, `Semicolon`, `Comma`) that has `first > 0 && consistent`.

### N-20 — `csv::find_column` throws uncaught `std::out_of_range` on long numeric keys
- **Severity:** high
- **Location:** [libs/gw_model/src/csv.cpp:421-431](file:///C:/gw/wt/neon-review/libs/gw_model/src/csv.cpp#L421-L431)
- **Defect:** `csv::find_column` calls `std::stoul(k)` without catching exceptions whenever `key` consists solely of ASCII digits. On Windows (32-bit `unsigned long`), any numeric key `> 4294967295` throws an uncaught `std::out_of_range` and terminates the process.
- **Concrete failing scenario:** `csv::find_column({"x", "y", "grade"}, "5000000000")` on Windows (or `"99999999999999999999"` on any 64-bit platform) crashes instead of returning `std::nullopt`.
- **Suggested fix:** Parse with `std::from_chars` into `std::size_t` and return `std::nullopt` on error.

### N-21 — Integer overflow in `GridDef::cell_count` and `GridStack` byte-size calculations
- **Severity:** high
- **Location:** [libs/gw_model/include/gw/model/grid.hpp:32](file:///C:/gw/wt/neon-review/libs/gw_model/include/gw/model/grid.hpp#L32), [libs/gw_model/src/grid.cpp:16-27](file:///C:/gw/wt/neon-review/libs/gw_model/src/grid.cpp#L16-L27), [libs/gw_model/src/grid.cpp:130-132](file:///C:/gw/wt/neon-review/libs/gw_model/src/grid.cpp#L130-L132), [libs/gw_model/src/grid.cpp:161-162](file:///C:/gw/wt/neon-review/libs/gw_model/src/grid.cpp#L161-L162)
- **Defect:** Neither `GridDef::validate()` nor `codec::decode_griddef()` checks `nx * ny * nz` for signed `int64_t` overflow (UB), and `read_stack_layout()` / `GridStack::create()` compute `cells * nreal * 4u` in `uint64_t` without overflow checks.
- **Concrete failing scenario:** Opening a crafted `.gwgrid` stack with `nx = ny = nz = 1, nreal = 4611686018427387904` ($2^{62}$) and 0 bytes of payload wraps `need` to `0` (mod $2^{64}$), bypassing the size check in `GridStack::open()`; `nx = 2097152, ny = 2097152, nz = 4194304` overflows `cell_count()` to `0`, sizing a 0-byte stack file in `GridStack::create()`.
- **Suggested fix:** Validate `nx * ny * nz <= INT64_MAX` (and `SIZE_MAX`) using division-based overflow checks in `GridDef::validate()` and `decode_griddef()`, and check `cells * nreal * 4u` against `UINT64_MAX` in `read_stack_layout()` and `GridStack::create()`.

### N-22 — Variogram Studio runs of `gslib.gamv`/`gslib.varmap` misclassified as Toolbox runs on re-run
- **Severity:** high
- **Location:** [libs/gw_app/src/rerun.cpp:100-118](file:///C:/gw/wt/neon-review/libs/gw_app/src/rerun.cpp#L100-L118), [libs/gw_app/src/native_ops.cpp:550-553](file:///C:/gw/wt/neon-review/libs/gw_app/src/native_ops.cpp#L550-L553), [libs/gw_app/src/vario_ops.cpp:181-185](file:///C:/gw/wt/neon-review/libs/gw_app/src/vario_ops.cpp#L181-L185)
- **Defect:** `commit_native()` records `Backend::Gslib` for `gslib.gamv` and `gslib.varmap` runs created by Variogram Studio. Because `is_request_record()` only checks for `"variable"` + `"search"`, `kind_of_run()` returns `RerunKind::Gslib` before checking `is_experimental_operation`/`is_variogram_map_operation`, and `same_experimental_inputs()` skips those records because it requires `Backend::Native`.
- **Concrete failing scenario:** Compute a variogram with `gslib.gamv` in Variogram Studio, edit the dataset to make it stale, and run `gwb project rerun-stale` or GUI `RerunTools`: it dispatches to `gslib::prepare_rerun`, feeding Variogram Studio JSON into the GSLIB schema binder and failing or silently discarding recorded lags/directions.
- **Suggested fix:** Add `is_vario_request_record(rec)` (checking `"variables"` and `"lag_spacing"` in `rec.parameters`) and route matching `gslib.gamv`/`gslib.varmap` runs to `RerunKind::NativeOperation` before the `Backend::Gslib` check; use the same predicate in `same_experimental_inputs()`.

### N-23 — Null-pointer dereference crash in `gwb grid create` (and wrong-kind UUID acceptance across `gwb`)
- **Severity:** high
- **Location:** [apps/gwb/src/native_command.cpp:71-78](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L71-L78), [apps/gwb/src/native_command.cpp:205-213](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L205-L213), [apps/gwb/src/gslib_command.cpp:167-174](file:///C:/gw/wt/neon-review/apps/gwb/src/gslib_command.cpp#L167-L174)
- **Defect:** When `key` parses as a UUID, `resolve()` only checks `p.contains(*id)` and ignores `ObjectKind`. In `grid_main()`, passing any non-`Dataset` UUID causes `p->get(Ref<Dataset>{*ds_id})` to return `nullptr`, which is immediately dereferenced as `*ds`.
- **Concrete failing scenario:** `gwb grid create --project proj.gwproj --dataset <UUID-of-a-GridDef> --cell-size 10` crashes with a null-pointer dereference at `native_command.cpp:212`.
- **Suggested fix:** Verify `auto info = p.info(*id); if (info && info->kind == kind) return id;` inside both `resolve()` implementations, and guard `if (!ds)` in `grid_main()`.

### N-24 — Uncaught exception crash and negative wraparound on `--skip` in `gwb data import-csv`
- **Severity:** high
- **Location:** [apps/gwb/src/data_command.cpp:110](file:///C:/gw/wt/neon-review/apps/gwb/src/data_command.cpp#L110)
- **Defect:** `std::stoul(it->second)` is called without exception handling and without rejecting negative inputs or trailing characters, crashing the CLI on malformed/huge input and silently wrapping negative numbers to `ULONG_MAX`.
- **Concrete failing scenario:** `gwb data import-csv --project P --file a.csv --skip abc` aborts with uncaught `std::invalid_argument`; `--skip -1` wraps to `4294967295` and skips the entire file.
- **Suggested fix:** Parse `--skip` using `std::from_chars` into `std::size_t` (requiring full string consumption and no sign) and return `kUsage` on error.

### N-25 — Use-after-free when closing a chart tab before project replacement or `MainWindow` destruction
- **Severity:** high
- **Location:** [libs/gw_ui/src/shell/main_window.cpp:51-57](file:///C:/gw/wt/neon-review/libs/gw_ui/src/shell/main_window.cpp#L51-L57), [libs/gw_ui/src/shell/main_window.cpp:82-88](file:///C:/gw/wt/neon-review/libs/gw_ui/src/shell/main_window.cpp#L82-L88), [libs/gw_ui/src/shell/main_window.cpp:99-105](file:///C:/gw/wt/neon-review/libs/gw_ui/src/shell/main_window.cpp#L99-L105)
- **Defect:** `tabCloseRequested` removes chart view `w` from `charts_` and defers deletion via `w->deleteLater()`, leaving `w` parented to `pages_` with a raw `Project&` subscription. If the project is replaced or `MainWindow` is destroyed before `DeferredDelete` executes, `~MainWindow()` and `projectAboutToBeReplaced` skip `w`; `Session` destroys `Project` first, and `~SessionChartView()` / `~CrossValidationView()` then dereferences the freed `Project&` in `project_.unsubscribe()`.
- **Concrete failing scenario:** Close a `Dataset` or `CrossValidation` chart tab via `tabCloseRequested`, then immediately call `newProject()`/`openProject()` or destroy `MainWindow` before the event loop drains -> use-after-free in `Project::unsubscribe()`.
- **Suggested fix:** Delete `w` synchronously in `tabCloseRequested` after `pages_->removeTab(index)` (or track pending-delete views and delete them in `projectAboutToBeReplaced` and `~MainWindow()`).

### N-26 — Use-after-free in `~RerunTools()` when `MainWindow` is destroyed during an active GSLIB re-run
- **Severity:** high
- **Location:** [libs/gw_ui/src/rerun/rerun_tools.cpp:69-71](file:///C:/gw/wt/neon-review/libs/gw_ui/src/rerun/rerun_tools.cpp#L69-L71), [libs/gw_ui/src/rerun/rerun_tools.cpp:244-253](file:///C:/gw/wt/neon-review/libs/gw_ui/src/rerun/rerun_tools.cpp#L244-L253), [libs/gw_ui/src/shell/main_window.cpp:99-105](file:///C:/gw/wt/neon-review/libs/gw_ui/src/shell/main_window.cpp#L99-L105)
- **Defect:** `RerunTools` is created as a child of `MainWindow` after `session_` and `toolbox_`. On destruction, `~MainWindow()` deletes `toolbox_` (destroying `tb->binder()`) and `~QObject()` deletes `session_` (destroying `Project`) *before* `~RerunTools()` calls `gslib_->abortAndWait()`, which invokes `onProcessDone()` on the freed `Project` and fires `finished`, whose lambda accesses the freed `Session`.
- **Concrete failing scenario:** Start a GSLIB re-run via `RerunTools::rerunObject()` and destroy `MainWindow` while the process is still running -> use-after-free crash in `GslibRunner::onProcessDone()` / `RerunTools`'s `finished` slot.
- **Suggested fix:** Connect `window_->toolbox()`'s `QObject::destroyed` signal to abort and destroy `gslib_` before `ToolboxPage` and `Session` are destroyed, and clear `current_` before `abortAndWait()`.

---

## Medium Severity

### N-27 — `back_transform` and `sgsim` omit guards on hyperbolic upper tail (`zhi <= 0`) and non-positive tail parameters
- **Severity:** medium
- **Location:** [libs/gw_estim/src/sim/sim_common.cpp:122-141](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sim_common.cpp#L122-L141), [libs/gw_estim/src/sim/sgsim.cpp:46-66](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sgsim.cpp#L46-L66)
- **Defect:** Neither `sgsim()` nor `back_transform()` validates `zhi > 0` for hyperbolic upper tail (`option == 4`) or `param > 0` for power/hyperbolic tails (`option == 2, 4`). When `zhi <= 0` with non-integer `w`, `std::pow(zhi, w)` yields `NaN` (preserved by `std::clamp`), silently corrupting realizations.
- **Concrete failing scenario:** Run `sgsim` on negative data (`[-10, -5, -1]`) with `upper_tail = {4, 1.5}`: every node with `y >= yhi` back-transforms to `NaN`.
- **Suggested fix:** Validate `param > 0.0` (finite) and `zhi > 0.0` for hyperbolic upper tails in `sgsim.cpp`, and guard `param > 0.0` and `zhi > 0.0` inside `back_transform()`.

### N-28 — `GslibOrder::select_kb2d` ignores `exclude_tol`, breaking cross-validation under `TieOrder::GslibKb2d`
- **Severity:** medium
- **Location:** [libs/gw_estim/src/gslib_order.cpp:260-262](file:///C:/gw/wt/neon-review/libs/gw_estim/src/gslib_order.cpp#L260-L262), [libs/gw_estim/src/gslib_order.cpp:334-365](file:///C:/gw/wt/neon-review/libs/gw_estim/src/gslib_order.cpp#L334-L365), [libs/gw_estim/src/search.cpp:213](file:///C:/gw/wt/neon-review/libs/gw_estim/src/search.cpp#L213)
- **Defect:** `NeighborSearch::find` disables exclusion during gathering whenever `gslib_` is set, expecting `GslibOrder::select` to apply `exclude_tol`. `select_kb2d` neither accepts nor checks `exclude_tol`, so coincident points are never excluded.
- **Concrete failing scenario:** Run `krige3d_cross_validate` with `Krige3DOptions{.tie_order = TieOrder::GslibKb2d}`: every datum retains itself as a neighbor at distance 0, yielding `estimate == true_value` and zero cross-validation error.
- **Suggested fix:** Pass `exclude_tol` into `select_kb2d` and skip candidates with `|xf_[id] - xloc| + |yf_[id] - yloc| <= exclude_tol` when `exclude_tol >= 0.0`.

### N-29 — `sisim.cpp` tabulated lower-tail interpolation excludes all data equal to `zmin`
- **Severity:** medium
- **Location:** [libs/gw_estim/src/sim/sisim.cpp:35-40](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sisim.cpp#L35-L40), [libs/gw_estim/src/sim/sisim.cpp:308-309](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sisim.cpp#L308-L309)
- **Defect:** `class_value()` uses `std::upper_bound(tab.z.begin(), tab.z.end(), lo)`, strictly excluding values equal to `lo`. For the lowest class (`cls == 0`) where `zmin` defaults to the data minimum, this drops all samples equal to `zmin`.
- **Concrete failing scenario:** Continuous `sisim` with `lower_tail = {3, 1.0}` (tabulated), default `zmin`, and zero-inflated data (50% zeros, `cut[0] = 0.5`): all `0.0` samples are skipped by `upper_bound`, erasing the zero spike.
- **Suggested fix:** Pass `bool lower_class` to `class_value()` and use `std::lower_bound` for `lo` when `lower_class == true`.

### N-30 — `sim::krige` uses unscaled OK Lagrange border and unscaled residual check
- **Severity:** medium
- **Location:** [libs/gw_estim/src/sim/sim_common.cpp:527-548](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sim_common.cpp#L527-L548)
- **Defect:** `sim::krige` puts unscaled `1.0` in the OK unbiasedness row/column (inflating condition number by `1 / c0` for small sills) and checks `maxCoeff() <= 1e-6 * std::max(1.0, cov.c0())` without checking `lu.rcond()`, so when `c0 <= 1e-6` the residual tolerance exceeds the entire covariance matrix.
- **Concrete failing scenario:** Raw-value `sgsim` (`back_transform = false`, `Ordinary` kriging) on trace data with `c0 = 1e-10`: the OK matrix has `cond >= 1e10`, and grossly inaccurate or singular LU solutions pass the `1e-6` residual threshold.
- **Suggested fix:** Scale the OK row/column and `wk.r(n)` by `scale = cov.c0() > 0.0 ? cov.c0() : 1.0` (with `v -= scale * wk.w(n)`), check `lu.rcond() > 1e-12`, and compare residuals against `1e-6 * scale`.

### N-31 — `Neighbourhood::gather` can return `2 * max_data` samples and does not sort before `pop_back()`
- **Severity:** medium
- **Location:** [libs/gw_estim/src/sim/sim_common.cpp:425-454](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sim_common.cpp#L425-L454), [libs/gw_estim/src/sim/sgsim.cpp:191](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sgsim.cpp#L191), [libs/gw_estim/src/sim/sisim.cpp:255](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sisim.cpp#L255)
- **Defect:** When both free (outside-grid) and assigned conditioning data exist, `ndat` starts at `0` independently of `nfree`, permitting up to `2 * max_data` original data. Moreover, `out` appends template nodes after `free_data` without sorting by distance, so `nb.pop_back()` on singular retries drops nearby simulated nodes before farther free data.
- **Concrete failing scenario:** Sub-grid simulation (`assign_data_to_nodes = true`, `max_data = 8`) with 10 samples inside and 10 samples just outside the grid returns 16 conditioning data instead of 8.
- **Suggested fix:** Merge free and assigned original data by search distance capped at `c_.max_data`, and order `out` by search distance so `pop_back()` drops the farthest neighbor.

### N-32 — `PolarGridMapEngine` doubles sector width and double-counts every pair for even `nsectors`
- **Severity:** medium
- **Location:** [libs/gw_engines/src/gs/polar_grid_map_engine.cpp:16-28](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/polar_grid_map_engine.cpp#L16-L28) (glue with [libs/imported/gs_gridding/src/variogram_exp.cpp:1075-1085](file:///C:/gw/wt/neon-review/libs/imported/gs_gridding/src/variogram_exp.cpp#L1075-L1085))
- **Defect:** Setting `p.polar_angle_sectors = nsectors` (default `18`) places angular bin centres at `5°, 15°, ..., 175°`, so each requested sector centre `k * 10°` with `half = 5°` lies equidistant from two adjacent bins. `slice_cone`'s `diff <= half_width_deg + 1e-12` selects both bins, doubling sector angular width to `20°` and double-counting every pair across adjacent sectors.
- **Concrete failing scenario:** Default call to `gs.polar_grid.map` (`nsectors = 18`): sector `k = 0` (`gs_angle = 90°, half = 5°`) selects both the `85°` and `95°` bins; sector `k = 1` (`80°`) selects `75°` and `85°` again.
- **Suggested fix:** Do not set `p.polar_angle_sectors = nsectors`; use a finer angular grid (e.g., an odd multiple of `nsectors` such as `nsectors * 11`) so bin centres never sit on sector boundaries.

### N-33 — `gs_kriging_adapter.cpp` search radius mapping divides by zero, swaps unlimited minor radius, and ignores minor-only radius
- **Severity:** medium
- **Location:** [libs/gw_engines/src/gs/gs_kriging_adapter.cpp:89-98](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/gs_kriging_adapter.cpp#L89-L98)
- **Defect:** (1) `rmin <= 0` satisfies `rmaj < kUnlimited`, dividing `rmaj / 0.0` (`+Inf`/`NaN`). (2) `if (rmin > rmaj)` runs *before* checking `rmin < kUnlimited`, swapping an unlimited `rmin = 1e21` into `cfg.search_radius`. (3) When `rmaj >= kUnlimited` and `rmin < kUnlimited`, `rmin` is silently ignored.
- **Concrete failing scenario:** `s.radii = {100.0, 0.0, 0.0}` fails validation with `Inf` anisotropy ratio; `s.radii = {100.0, 1e21, 1e21}` sets `search_radius = 1e21, radius_minor = 100.0, ratio = 1e19`.
- **Suggested fix:** Check `has_maj = rmaj > 0.0 && rmaj < kUnlimited` and `has_min = rmin > 0.0 && rmin < kUnlimited`; if either holds, default the unset radius to the set one before swapping if `rmin > rmaj`.

### N-34 — `gridded_variogram.cpp` computes the wrong estimator for `Estimator::StandardizedSemivariogram`
- **Severity:** medium
- **Location:** [libs/gw_engines/src/gridded/gridded_variogram.cpp:72](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/gridded_variogram.cpp#L72), [libs/gw_engines/src/gridded/gridded_variogram.cpp:125-136](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/gridded_variogram.cpp#L125-L136)
- **Defect:** `StandardizedSemivariogram` is defined in `gw_model`, `gs.polar_grid`, and `vw.directional` as lag-wise $\gamma(h) / \sqrt{\sigma_h^2 \sigma_t^2}$, but `gridded_variogram.cpp` divides by the global variance, conflating it with `standardize_sill`.
- **Concrete failing scenario:** Computing `Estimator::StandardizedSemivariogram` via `native.gridded` on a grid with a trend or edge variance difference disagrees with `gs.polar_grid` and `vw.directional`.
- **Suggested fix:** Handle `case Estimator::StandardizedSemivariogram:` by dividing `a.sd2 / (2.0 * N)` by `std::sqrt(b.head_var * b.tail_var)` (`kNaN` if `<= 0`), and apply `p.standardize_sill` only to `Semivariogram` and `Indicator`.

### N-35 — `reproduction.cpp` does not propagate `data_variogram->standardized` to realization variograms
- **Severity:** medium
- **Location:** [libs/gw_engines/src/gridded/reproduction.cpp:209-214](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/reproduction.cpp#L209-L214)
- **Defect:** When `in.data_variogram` has `standardized == true`, `build_check()` leaves `p.standardize_sill` at `false`, comparing standardized data curves (sill `~1`) against unstandardized realization envelopes (sill = data variance).
- **Concrete failing scenario:** Data with variance 100 and a `standardize_sill = true` data variogram passed to `reproduction::build_check` (or `ReproductionPanel`): realization envelopes sit near 100 while data sits near 1, yielding `inside_fraction = 0`.
- **Suggested fix:** Set `p.standardize_sill = in.data_variogram->standardized;` inside `if (in.data_variogram)` and set `ev.standardized = in.data_variogram->standardized;`.

### N-36 — `vw.declus.cell` does not validate `anis_y > 0` / `anis_z > 0`, returning all-zero weights
- **Severity:** medium
- **Location:** [libs/gw_engines/src/vw/declusterers.cpp:74-119](file:///C:/gw/wt/neon-review/libs/gw_engines/src/vw/declusterers.cpp#L74-L119) (glue with [libs/imported/vw_core/vw_geometry/src/cell_declustering.cpp:195-219](file:///C:/gw/wt/neon-review/libs/imported/vw_core/vw_geometry/src/cell_declustering.cpp#L195-L219))
- **Defect:** Passing `anis_y <= 0` (or `anis_z <= 0` in 3D) causes `declusterCell` to return all-zero weights and `declusteredMean = 0.0`, which `declusterers.cpp` accepts as an improvement over any positive `naive_mean`, returning an invalid all-zero `WeightSet` and fake `0.0` mean.
- **Concrete failing scenario:** Call `vw.declus.cell` on positive data with `anis_y = 0.0`: succeeds with `weights.w = {0, 0, ...}` and `declustered_mean = 0.0`.
- **Suggested fix:** Validate `std::isfinite(p.anis_y) && p.anis_y > 0.0` and `std::isfinite(p.anis_z) && p.anis_z > 0.0` (and finiteness of cell sizes) before calling `declusterCell`.

### N-37 — `PowellFitter` caps `Linear`/`Power` sill at `10 * gmax` with fixed `length`, blocking convergence when `dmax < length / 10`
- **Severity:** medium
- **Location:** [libs/gw_engines/src/gs/powell_fitter.cpp:124-127](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gs/powell_fitter.cpp#L124-L127)
- **Defect:** For `Linear` and `Power` structures, `length` ($A$) is held fixed while `sill` ($C$) is box-bounded by `10 * gmax` regardless of `A / dmax`. Whenever `dmax << A`, the true optimal `C ≈ gmax * (A / dmax)^p` lies outside the upper bound.
- **Concrete failing scenario:** Variogram with `dmax = 0.05`, `gamma(0.05) = 1.0`, start model `Linear{sill = 1.0, length = 1.0}`: true optimal `sill` is `20.0`, but Powell hits the `10.0` box ceiling and returns `converged = true` with 50% error.
- **Suggested fix:** Scale the upper bound of `Slot::Sill` for `Linear` by `std::max(1.0, length / dmax)` and for `Power` by `std::max(1.0, std::pow(length / dmax, 2.0))`.

### N-38 — `addcoord2` always fails in `RunOrchestrator::complete()`
- **Severity:** medium
- **Location:** [schemas/gslib/addcoord2.json:31-35](file:///C:/gw/wt/neon-review/schemas/gslib/addcoord2.json#L31-L35), [libs/gw_gslib/src/orchestrator.cpp:700-701](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/orchestrator.cpp#L700-L701)
- **Defect:** `addcoord2` has no `data` binding (its input is a gridded file), so `ds == nullptr` in `RunOrchestrator::complete()`, yet its schema declares `"kind": "points"`, which `complete()` unconditionally rejects when `!ds`.
- **Concrete failing scenario:** Any run of `addcoord2` via `RunOrchestrator` fails with `"points output without a bound dataset"` even though `addcoord2.exe` succeeded.
- **Suggested fix:** Support importing `OutputKind::Points` as a new `Dataset` when `!ds` (via `geoeas::read_points()`), or remove the `points` output binding from `addcoord2.json`.

### N-39 — `kt3d` jackknife (`koption == 2`) fails on row-count mismatch or corrupts conditioning dataset
- **Severity:** medium
- **Location:** [schemas/gslib/kt3d.json:118-119](file:///C:/gw/wt/neon-review/schemas/gslib/kt3d.json#L118-L119), [libs/gw_gslib/src/orchestrator.cpp:700-721](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/orchestrator.cpp#L700-L721)
- **Defect:** `kt3d` jackknife (`koption == 2`) writes estimates for the rows of `jackfl` (not `datafl`) with `-999.0` for unestimated nodes. `kt3d.json` binds it as `OutputKind::Points` without `"unest": -999.0`, so `orchestrator.cpp` requires `jackfl` to match `ds->row_count()` and appends jackknife columns onto `ds` with raw `-999.0` values.
- **Concrete failing scenario:** Run `kt3d` with `koption = 2` and a 25-row `jackfl` against a 140-row `ds`: import fails with `"25 rows, the dataset has 140"`. If `jackfl` also has 140 rows at different locations, its columns are silently attached to `ds`'s rows.
- **Suggested fix:** Do not bind `koption == 2` as `ds`-appending `OutputKind::Points`; import it as a standalone `Dataset`/`CrossValidation` object with `unest = -999.0` (or omit automatic `ds` appending).

### N-40 — `bigaus.json` binds data-unit thresholds to a CDF-probability field
- **Severity:** medium
- **Location:** [schemas/gslib/bigaus.json:17](file:///C:/gw/wt/neon-review/schemas/gslib/bigaus.json#L17), [schemas/gslib/bigaus.json:43](file:///C:/gw/wt/neon-review/schemas/gslib/bigaus.json#L43) (with [libs/gw_gslib/src/binder.cpp:349-353](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/binder.cpp#L349-L353) and `third_party/gslib/bigaus/bigaus.f:171-174`)
- **Defect:** `bigaus.f` expects cumulative probability cutoffs in `(0, 1)` and passes them directly to `gauinv()`, whereas `bigaus.json` binds `"cutoffs": {"count": "ncut", "thresholds": "cutoffs"}`, writing raw data-unit thresholds.
- **Concrete failing scenario:** Bind `bigaus` with an `IndicatorModelSet` having cutoffs `[1.5, 5.0, 12.0]`: `gauinv()` clamps values `>= 1.0` to `1e10`, overflowing the header format to `********` and producing degenerate zero variograms.
- **Suggested fix:** Bind `cutoffs` to `cutoffs.cdf` instead of `cutoffs.thresholds` (or remove the `cutoffs` binding when no dataset is bound).

### N-41 — `ParameterFormWidget` silently clamps `±1e21`, seeds `> 1,000,000`, and small floats `< 5e-7`
- **Severity:** medium
- **Location:** [libs/imported/wg_gui/src/ParameterFormWidget.cpp:43-56](file:///C:/gw/wt/neon-review/libs/imported/wg_gui/src/ParameterFormWidget.cpp#L43-L56)
- **Defect:** `ParameterFormWidget` restricts `QSpinBox` to `[-1e6, 1e6]` and `QDoubleSpinBox` to `[-1e9, 1e9]` with 6 decimals, silently clamping unbound `±1e21` trimming/bandwidth fields, ACORN seeds `> 1,000,000`, grid sizes `nxyz > 1,000,000`, and rounding values `< 5e-7` to `0`.
- **Concrete failing scenario:** Open `postsim` or `gam` in the Toolbox (`tmin = -1e21` is unbound) -> clamped to `-1e9`; pin an odd ACORN seed `1234567` in `sgsim` -> silently clamped to `1000000` (even, invalid for ACORN).
- **Suggested fix:** Widen `QSpinBox` to `[INT_MIN, INT_MAX]` and replace `QDoubleSpinBox` (or use a scientific-notation `QLineEdit` + `QDoubleValidator`) so `±1e21` and tiny floats round-trip accurately.

### N-42 — `GslibGamvEngine` and `GslibVarmapEngine` do not clamp `tmin`/`tmax` below the `1e30` missing sentinel
- **Severity:** medium
- **Location:** [libs/gw_gslib/src/services.cpp:85-86](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/services.cpp#L85-L86), [libs/gw_gslib/src/services.cpp:155-156](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/services.cpp#L155-L156)
- **Defect:** `data_file()` exports `NaN` values as `1e30`, which relies on `tmax <= 1e21` so GSLIB trims them out. Unlike `engine_services.cpp::trim_values()`, `services.cpp` writes `p.tmin`/`p.tmax` unclamped; if `p.tmax >= 1e30`, `1e30` is included as a real datum.
- **Concrete failing scenario:** Call `GslibGamvEngine::compute()` or `GslibVarmapEngine::compute()` on a dataset containing `NaN` with `p.tmax = 1e35` (or `DBL_MAX`): `1e30` is not trimmed, producing garbage variograms or Fortran `****` overflow.
- **Suggested fix:** Clamp `tmin` and `tmax` to `[-exchange::kTrimLimit, exchange::kTrimLimit]`.

### N-43 — `srchsupr.f` Manhattan pre-filter falsely rejects valid points when `anis1 > 1` or `anis2 > 1`
- **Severity:** medium
- **Location:** [third_party/gslib/gslib/srchsupr.f:86](file:///C:/gw/wt/neon-review/third_party/gslib/gslib/srchsupr.f#L86), [third_party/gslib/gslib/srchsupr.f:129-133](file:///C:/gw/wt/neon-review/third_party/gslib/gslib/srchsupr.f#L129-L133)
- **Defect:** `srchsupr.f` rejects any point with `|dx| > sqrt(radsqd)`, `|dy| > sqrt(radsqd)`, or `|dz| > sqrt(radsqd)`. When `radius1 > radius` (`anis1 > 1`) or `radius2 > radius` (`anis2 > 1`) — explicitly allowed by `gw::Anisotropy3` — points inside the search ellipsoid with coordinate offsets between `radius` and `max(radius1, radius2)` are falsely discarded before `sqdist` is evaluated.
- **Concrete failing scenario:** Run `gslib.kt3d` or `gslib.sgsim` with `radius = 10, radius1 = 20, sang1 = 0`: a datum at `(xloc + 15, yloc, zloc)` has reduced distance `0.75 <= 1.0`, yet `ddx = 15 > rad = 10` discards it.
- **Suggested fix:** Scale `rad` by `max(1.0, sanis1, sanis2)` (or derive the conservative bound from `rotmat`), or remove the isotropic Manhattan pre-filter.

### N-44 — `convention::to_gslib()` emits `nst = 0` for pure-nugget models
- **Severity:** medium
- **Location:** [libs/gw_model/src/convention/convert.cpp:100-217](file:///C:/gw/wt/neon-review/libs/gw_model/src/convention/convert.cpp#L100-L217)
- **Defect:** A valid pure-nugget `VariogramModel` (`nugget_micro > 0`, `structures.empty()`) converts to `GslibModel` with 0 structures (`nst = 0`). GSLIB programs abort on `nst <= 0` (`kt3d`, `sgsim`, `vmodel`, `bigaus`, etc.), divide by zero (`kb2d`), or read uninitialized `rotmat` (`ik3d`/`sisim`).
- **Concrete failing scenario:** Bind a pure-nugget model (`nugget_micro = 1.0, structures = {}`) to `kt3d`, `sgsim`, or `kb2d`: `to_gslib()` succeeds with `nst = 0`, and GSLIB immediately stops with `nst must be at least 1` (or outputs `NaN` in `kb2d`).
- **Suggested fix:** When `m.structures.empty()`, emit a single zero-sill dummy spherical structure `{it = 1, cc = 0.0, aa_hmax = 1.0, aa_hmin = 1.0, aa_vert = 1.0}` with an `Info` note.

### N-45 — `par::read_lines()` fails on Windows CRLF (`\r\n`) lines without trailing comments
- **Severity:** medium
- **Location:** [libs/gw_model/src/convention/par_variogram.cpp:88-111](file:///C:/gw/wt/neon-review/libs/gw_model/src/convention/par_variogram.cpp#L88-L111)
- **Defect:** `numbers()` normalizes `','` and `'\t'` to `' '` but not `'\r'`, so a trailing `'\r'` remains attached to the last token and causes `std::from_chars` to fail (`r.ptr != e`).
- **Concrete failing scenario:** `par::read_lines({"1 0.2\r", "1 0.8 0 0 0\r", "10 10 10\r"}, pos, Shape::Gslib3d2Line)` fails with `gw.convert.invalid_model`.
- **Suggested fix:** Normalize `'\r'`, `'\v'`, and `'\f'` to `' '` alongside `','` and `'\t'`.

### N-46 — `model_curves_like()` ignores per-curve step lengths for `BinLayout::GridSteps`
- **Severity:** medium
- **Location:** [libs/gw_model/src/model_curve.cpp:31-42](file:///C:/gw/wt/neon-review/libs/gw_model/src/model_curve.cpp#L31-L42)
- **Defect:** For `BinLayout::GridSteps`, `ev.lag_spacing` is only the first curve's step length, while vertical and diagonal curves have different step lengths. `model_curves_like()` evaluates every curve at `ev.lag_spacing`.
- **Concrete failing scenario:** Gridded variogram on a `xsiz = 10, ysiz = 10, zsiz = 2` grid with X (`lag_center = 10, 20, ...`) and Z (`lag_center = 2, 4, ...`) curves: `model_curves_like()` evaluates the Z model curve at `10, 20, ...` (5× too far).
- **Suggested fix:** Under `BinLayout::GridSteps`, use each curve's own `src.lags[k].lag_center` (or `src.lags.front().lag_center`) instead of `ev.lag_spacing`.

### N-47 — `persistence::decode_object` permits absolute paths and `..` traversal in sidecar filenames
- **Severity:** medium
- **Location:** [libs/gw_model/src/persistence.cpp:217-221](file:///C:/gw/wt/neon-review/libs/gw_model/src/persistence.cpp#L217-L221)
- **Defect:** Sidecar paths (`"columns_file"`, `"file"`) read from `objects/<uuid>.json` are joined via `layout.root / path` without rejecting absolute paths or `..` components, allowing reads and `GridStack::write()` mutations outside the `.gwproj` directory.
- **Concrete failing scenario:** Opening a `.gwproj` whose `objects/<id>.json` specifies `"file": "../../outside.gwgrid"` or `"file": "C:/temp/other.gwgrid"` opens the external file instead of returning `gw.persist.corrupt`.
- **Suggested fix:** Reject `rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()` or any `".."` component (matching `gwpz.cpp:223-226`).

### N-48 — `unpack_gwpz()` ignores `std::ofstream` write/close failures
- **Severity:** medium
- **Location:** [libs/gw_model/src/gwpz.cpp:241-251](file:///C:/gw/wt/neon-review/libs/gw_model/src/gwpz.cpp#L241-L251)
- **Defect:** `out.write()` and `out.close()` are never checked for stream errors, so a write failure (e.g., disk full) still passes the input CRC check and returns success while leaving truncated files on disk.
- **Concrete failing scenario:** Unpack a `.gwpz` archive onto a full volume: `unpack_gwpz()` returns success with truncated sidecars, causing subsequent `Project::open()` to fail.
- **Suggested fix:** Check `if (!out) return pd::io_error(dest, "write failed");` after each `out.write()` and after `out.close()`.

### N-49 — `ProjectSaver::save_to()` uses lossy `path::string()`, throwing on non-ANSI Windows paths
- **Severity:** medium
- **Location:** [libs/gw_model/src/project_io.cpp:47](file:///C:/gw/wt/neon-review/libs/gw_model/src/project_io.cpp#L47), [libs/gw_model/src/project_io.cpp:134](file:///C:/gw/wt/neon-review/libs/gw_model/src/project_io.cpp#L134)
- **Defect:** On Windows, `std::filesystem::path::string()` transcodes UTF-16 to `CP_ACP` and throws an uncaught `std::system_error` if any character cannot be represented in the active code page.
- **Concrete failing scenario:** Call `project.save_as(u8"C:/temp/αβγ_study.gwproj")` on an English (CP1252) Windows machine: `layout.project_json().string()` throws an uncaught `std::system_error` right after writing `project.json`.
- **Suggested fix:** Use `auto tmp = layout.project_json(); tmp += ".tmp";` at line 134 and `u8string()` in `sweep()` at line 47.

### N-50 — `csv::parse()` widens headerless tables on extra fields and overcounts `missing_cells` for dropped text columns
- **Severity:** medium
- **Location:** [libs/gw_model/src/csv.cpp:315-359](file:///C:/gw/wt/neon-review/libs/gw_model/src/csv.cpp#L315-L359)
- **Defect:** When `out.header == false`, `ncol` is initialized to the maximum row length across all rows rather than `rows.front().size()`, preventing the `row.size() > ncol` check from ever triggering and silently padding earlier rows with `NaN`. Additionally, `out.missing_cells` is incremented before text columns are dropped, inflating the count.
- **Concrete failing scenario:** `csv::parse("1,2,3\n4,5,6,7\n")` succeeds with 4 columns instead of returning `gw.csv.parse`; `csv::parse("id,x,y\nA,1,2\n,3,4\n")` drops `"id"` as text yet reports `missing_cells == 1` despite 0 missing numeric values.
- **Suggested fix:** Set `ncol = rows.front().size()` when `!out.header`, and tally missing cells per column before summing only non-text columns into `out.missing_cells`.

### N-51 — `GridDef::to_gs2d()` does not validate geometry or rotation
- **Severity:** medium
- **Location:** [libs/gw_model/src/grid.cpp:53-63](file:///C:/gw/wt/neon-review/libs/gw_model/src/grid.cpp#L53-L63)
- **Defect:** `to_gs2d()` checks only `is2d()` and skips `validate()`, so negative counts wrap to huge `uint64_t` values, negative cell sizes invert bounds, and non-zero `azimuth` is silently dropped.
- **Concrete failing scenario:** `GridDef{.nx = -1, .ny = 5, .nz = 1}.to_gs2d()` succeeds with `cols == UINT64_MAX`; `GridDef{.nx = 5, .ny = 5, .nz = 1, .azimuth = 45.0}.to_gs2d()` silently discards the 45° rotation.
- **Suggested fix:** Call `if (auto v = validate(); !v) return v.error();` in `to_gs2d()` (keeping `gw.grid.not_2d` for `nz > 1`).

### N-52 — `export_format_available(EsriAscii)` falsely returns `true` when built without GDAL
- **Severity:** medium
- **Location:** [libs/gw_app/src/grid_export.cpp:29-39](file:///C:/gw/wt/neon-review/libs/gw_app/src/grid_export.cpp#L29-L39) (contract: `libs/imported/gs_io/src/gdal_grids.cpp:3565-3568`)
- **Defect:** When `GW_APP_HAVE_GS_IO` is defined without `GW_APP_HAVE_GDAL`, `export_format_available()` excludes only `GeoTiff`, even though `gs::io::save_grid()` implements `EsriAscii` exclusively via GDAL (`AAIGrid`) and unconditionally returns `UnsupportedFormat` without GDAL.
- **Concrete failing scenario:** In a non-GDAL build, `export_format_available(GridExportFormat::EsriAscii)` returns `true`, then `export_grid(grid, "out.asc")` always fails with `"GDAL support was not compiled in"`.
- **Suggested fix:** Return `f != GridExportFormat::GeoTiff && f != GridExportFormat::EsriAscii;` in the `#else` branch.

### N-53 — Surfer `.grd` export passes ANSI `path.string()` to UTF-8 `save_surfer_grd()`
- **Severity:** medium
- **Location:** [libs/gw_app/src/grid_export.cpp:66-67](file:///C:/gw/wt/neon-review/libs/gw_app/src/grid_export.cpp#L66-L67) (contract: `libs/imported/gs_io/src/surfer_grd.cpp:80-83`)
- **Defect:** `gs::io::save_surfer_grd()` decodes its `std::string_view` parameter as UTF-8, whereas `path.string()` on Windows uses the ANSI code page (`CP_ACP`), mangling non-ASCII Latin paths and throwing `std::system_error` for non-`CP_ACP` characters.
- **Concrete failing scenario:** Exporting a grid to `C:\Users\Müller\out.grd` or `C:\tmp\网格.grd` on CP1252 Windows corrupts the filename or throws `std::system_error`.
- **Suggested fix:** Convert `path.u8string()` to a UTF-8 `std::string` before passing it to `save_surfer_grd()`.

### N-54 — Double-to-`int64_t` overflow UB in `grid_from_extent()` silently returns a 1-cell grid
- **Severity:** medium
- **Location:** [libs/gw_app/src/grid_builder.cpp:54-65](file:///C:/gw/wt/neon-review/libs/gw_app/src/grid_builder.cpp#L54-L65)
- **Defect:** `cells = width / size` is cast to `std::int64_t` without checking finiteness or range. When `cells > INT64_MAX`, the cast is UB and yields `INT64_MIN` on x86-64, which `std::max<std::int64_t>(1, k)` silently turns into `k = 1`.
- **Concrete failing scenario:** `Extent3` spanning `[0, 100]` with `Mode::CellSize` and `cell_size = {1e-20, 1.0, 1.0}` silently produces a valid `GridDef` with `nx = 1, xsiz = 1e-20` instead of returning `gw.app.bad_grid_spec`.
- **Suggested fix:** Verify `std::isfinite(cells)` and bound `cells` below a safe maximum before casting to `std::int64_t`.

### N-55 — `krige_job_from_run()` falsely accepts `NonStationarySimple` despite missing drift bindings
- **Severity:** medium
- **Location:** [libs/gw_app/src/rerun.cpp:298-308](file:///C:/gw/wt/neon-review/libs/gw_app/src/rerun.cpp#L298-L308)
- **Defect:** `native.krige3d` requires `drift_grid` or `external_drift_variable` for `NonStationarySimple`, neither of which is stored in `RunRecord`. Yet `krige_job_from_run()` accepts `"non-stationary simple"`, so `plan_rerun()` falsely reports `supported = true` and every re-run fails with `kMissingDrift`.
- **Concrete failing scenario:** Run `prepare_krige` with `Type::NonStationarySimple` and a `drift_grid`, make the output stale, then call `plan_rerun()` (returns `supported = true`) and `rerun()` (fails with `"external drift / local mean needs a data column or a drift grid"`).
- **Suggested fix:** Refuse `"non-stationary simple"` alongside `"external drift"` in `krige_job_from_run()` until drift grid/column bindings are persisted and restored.

### N-56 — `gwb project rerun-stale` ignores `--gslib-bin` and `--schemas` for GSLIB service runs
- **Severity:** medium
- **Location:** [apps/gwb/src/native_command.cpp:135-143](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L135-L143), [apps/gwb/src/native_command.cpp:824](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L824), [apps/gwb/src/native_command.cpp:869-871](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L869-L871), [apps/gwb/src/native_command.cpp:897](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L897)
- **Defect:** `registry()` registers `gslib.kt3d`, `gslib.sgsim`, `gslib.sisim`, `gslib.gamv`, and `gslib.varmap` with empty default `ServiceOptions`. Because `app::rerun()` only applies `RerunOptions` to `RerunKind::Gslib` (Toolbox runs), `--gslib-bin` and `--schemas` are ignored when re-running any GSLIB-backed service.
- **Concrete failing scenario:** `gwb project rerun-stale --project P --gslib-bin /custom/bin --schemas /custom/schemas` fails with executable/schema not found when re-running a stale `gslib.kt3d` or `gslib.sgsim` result.
- **Suggested fix:** Construct a local `engines::ServiceRegistry` in `project_main()` registered with `{opt.gslib_bin_dir, opt.schemas_dir}` parsed from `--gslib-bin` and `--schemas`.

### N-57 — `gwb krige --xvalid --grid <invalid>` silently ignores invalid `--grid`
- **Severity:** medium
- **Location:** [apps/gwb/src/native_command.cpp:337-346](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L337-L346)
- **Defect:** When both `--xvalid` and an explicit `--grid <bad>` are given, `pick()` fails and sets `err`, returning `std::nullopt`, but line 343 checks `(!xvalid && !g)`, which is `false` when `xvalid == true`, silently discarding the error.
- **Concrete failing scenario:** `gwb krige --project P --xvalid --grid nonexistent_grid` exits `0` without a grid instead of failing with exit code 3.
- **Suggested fix:** Check `const bool need_grid = !xvalid || a->values.contains("--grid"); if (!ds || !m || (need_grid && !g))`.

### N-58 — `numbers()` in `native_command.cpp` allows `nan`/`inf`/overflowing doubles to be cast to integers (UB)
- **Severity:** medium
- **Location:** [apps/gwb/src/native_command.cpp:56-69](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L56-L69), [apps/gwb/src/native_command.cpp:194-196](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L194-L196), [apps/gwb/src/native_command.cpp:240](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L240), [apps/gwb/src/native_command.cpp:399](file:///C:/gw/wt/neon-review/apps/gwb/src/native_command.cpp#L399)
- **Defect:** `std::strtod` accepts `"nan"`, `"inf"`, and values exceeding `INT_MAX`/`INT64_MAX`, and `numbers()` does not check `std::isfinite(d)` before callers cast elements to `int64_t`/`int` (`--def`, `--counts`, `--disc`), causing UB and silent fractional truncation.
- **Concrete failing scenario:** `gwb grid create --project P --counts inf,10` or `gwb krige --project P --disc nan,1,1` triggers undefined behavior in `static_cast<int64_t>` / `static_cast<int>`.
- **Suggested fix:** Reject `!std::isfinite(d)` in `numbers()` and use a range-checked integer parser (`std::from_chars`) for integer arguments.

### N-59 — Wrong MSSE denominator and `NaN`-truth poisoning in `CrossValidationView` (`cv_summary`)
- **Severity:** medium
- **Location:** [libs/gw_ui/src/charts/cross_validation_view.cpp:56-85](file:///C:/gw/wt/neon-review/libs/gw_ui/src/charts/cross_validation_view.cpp#L56-L85)
- **Defect:** `ssse` only sums rows with finite `std_error` (positive variance), but `s.msse` divides by `s.n` (all estimated rows), biasing MSSE downward. Furthermore, rows with `NaN` true values and finite estimates are not skipped, poisoning `me`, `mse`, and `r` to `NaN`.
- **Concrete failing scenario:** A `CrossValidation` with row 0 (`error = 1, var = 1`) and row 1 (`error = 1, var = 0`) displays `MSSE = 0.5` instead of `1.0`; any row with `truth = NaN` and finite `estimate` turns all summary statistics to `NaN`.
- **Suggested fix:** Skip rows where `!std::isfinite(r.estimate) || !std::isfinite(r.truth)` in both loops, and divide `ssse` by a separate `n_var` counter (`kNaN` if `n_var == 0`).

### N-60 — `SessionChartView` plots wrong minor and vertical axes for 3D `VariogramModel` with dip or plunge
- **Severity:** medium
- **Location:** [libs/gw_ui/src/charts/session_chart_view.cpp:328-334](file:///C:/gw/wt/neon-review/libs/gw_ui/src/charts/session_chart_view.cpp#L328-L334)
- **Defect:** The minor series hardcodes `dip = 0.0` and the vertical series hardcodes `(azimuth = 0.0, dip = 90.0)` instead of evaluating along the second and third principal axes of `setrot_rotation(a.azimuth, a.dip, a.plunge)`.
- **Concrete failing scenario:** Viewing a 3D model with `dip = 45°, length = 100, anis2 = 0.2` plots the "vertical" series along `(0, 0, 1)` (effective range `~27.7`) instead of the model's vertical axis (range `20`); with `dip = 90°`, "vertical" plots identically to "major".
- **Suggested fix:** Compute the three rows of `setrot_rotation(a.azimuth, a.dip, a.plunge)` and evaluate `m->gamma()` along each unit principal axis.

### N-61 — `IndicatorModelsDialog` wipes out `"(stored model k)"` entries on `reloadChoices()` and leaves stale rows on `editSet(std::nullopt)`
- **Severity:** medium
- **Location:** [libs/gw_ui/src/data/data_dialogs.cpp:893-900](file:///C:/gw/wt/neon-review/libs/gw_ui/src/data/data_dialogs.cpp#L893-L900), [libs/gw_ui/src/data/data_dialogs.cpp:1039-1062](file:///C:/gw/wt/neon-review/libs/gw_ui/src/data/data_dialogs.cpp#L1039-L1062)
- **Defect:** `fillModelCombo()` parses the current selection with `current_id(box)` (which rejects `"stored:k"`) and clears the combo box, overwriting every stored model with the first project `VariogramModel` whenever `reloadChoices()` runs in edit mode. Also, `editSet(std::nullopt)` clears `stored_models_` without clearing `table_`.
- **Concrete failing scenario:** Open an existing `IndicatorModelSet` via `editSet(id)` and trigger `reloadChoices()` (e.g., on any project change): every row loses its `"(stored model k)"` entry and `accept_set()` overwrites the stored models. Calling `editSet(std::nullopt)` afterward leaves stale `"stored:k"` rows that fail `accept_set()`.
- **Suggested fix:** Preserve any `"stored:*"` item and its selection in `fillModelCombo()`, and clear `table_->setRowCount(0)` in `editSet(std::nullopt)` (and `stored_models_.clear()` on `projectReplaced`).

### N-62 — `ReproductionPanel` leaves `run_button_` permanently disabled if the project is replaced mid-run
- **Severity:** medium
- **Location:** [libs/gw_ui/src/checks/reproduction_panel.cpp:180-192](file:///C:/gw/wt/neon-review/libs/gw_ui/src/checks/reproduction_panel.cpp#L180-L192), [libs/gw_ui/src/checks/reproduction_panel.cpp:413](file:///C:/gw/wt/neon-review/libs/gw_ui/src/checks/reproduction_panel.cpp#L413)
- **Defect:** When `projectAboutToBeReplaced` cancels and deletes the running `QThread`, it clears `thread_` and `job_` without re-enabling `run_button_`; because `onCommit()` returns early when `!thread_ || !job_`, `run_button_` stays permanently disabled.
- **Concrete failing scenario:** Start `ReproductionPanel::run()`, then call `session->newProject()` or `session->open()` before completion: `run_button_` remains disabled forever.
- **Suggested fix:** Re-enable `run_button_->setEnabled(true)` and emit `checkFinished(ObjectId{}, false)` inside `if (thread_)` in the `projectAboutToBeReplaced` handler.

---

## Low Severity

### N-63 — Off-by-one truncation in `sim::build_template` drops boundary offsets on 1-ULP rounding
- **Severity:** low
- **Location:** [libs/gw_estim/src/sim/sim_common.cpp:346-358](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sim_common.cpp#L346-L358), [libs/gw_estim/src/sim/sim_common.cpp:380](file:///C:/gw/wt/neon-review/libs/gw_estim/src/sim/sim_common.cpp#L380)
- **Defect:** Line 357 truncates `e = sqrt(e2) / siz[a]` via `static_cast<int64_t>` with no tolerance, so exact integer ratios that round down by 1 ULP in IEEE 754 make `half[a]` 1 too small and drop boundary offsets that satisfy line 380's `1 + 1e-12` check.
- **Concrete failing scenario:** Grid with `xsiz = ysiz = 0.1`, isotropic search `radii = {0.7, 0.7, 0.7}`: `0.7 / 0.1 = 6.99999999999999911`, truncating `half` to `6` and omitting `(±7, 0, 0)` and `(0, ±7, 0)`.
- **Suggested fix:** Compute `half[a]` using `static_cast<std::int64_t>(std::floor(std::min(e, 1e15) + 1e-9))`.

### N-64 — `LmFitter` passes `NaN` or zero-distance lag bins (`pairs > 0`) to VarioWin's LM optimizer
- **Severity:** low
- **Location:** [libs/gw_engines/src/vw/lm_fitter.cpp:51-53](file:///C:/gw/wt/neon-review/libs/gw_engines/src/vw/lm_fitter.cpp#L51-L53), [libs/gw_engines/src/vw/lm_fitter.cpp:151-162](file:///C:/gw/wt/neon-review/libs/gw_engines/src/vw/lm_fitter.cpp#L151-L162)
- **Defect:** Unlike `powell_fitter.cpp:98`, `lm_fitter.cpp` does not skip bins with `!std::isfinite(l.value)` or `!(l.mean_distance > 0.0)` when `l.pairs > 0`, poisoning VarioWin's LM residuals and Jacobian with `NaN`.
- **Concrete failing scenario:** Fit a curve containing one lag bin with `pairs = 5, value = NaN` (e.g., from `gridded_variogram.cpp` when `variance == 0`): LM fails instead of skipping the invalid bin.
- **Suggested fix:** Filter bins in both `total_pairs()` and `to_vw_dir()` to require `l.pairs > 0 && l.mean_distance > 0.0 && std::isfinite(l.value)`.

### N-65 — `GriddedEngine::compute` propagates `NaN` from a single axis during omnidirectional pooling
- **Severity:** low
- **Location:** [libs/gw_engines/src/gridded/gridded_engine.cpp:73-84](file:///C:/gw/wt/neon-review/libs/gw_engines/src/gridded/gridded_engine.cpp#L73-L84)
- **Defect:** Omnidirectional pooling skips `b.pairs <= 0` but omits `!std::isfinite(b.value)`, so a single axis with `pairs > 0` and `value = NaN` turns the pooled bin into `NaN`.
- **Concrete failing scenario:** 2D grid constant along X (`z(x, y) = y`) with `Estimator::Correlogram` and omnidirectional direction: the X-axis bin has `pairs > 0, value = NaN` (`head_var == 0` on a single strip) and poisons the valid Y-axis correlogram.
- **Suggested fix:** Change line 75 to `if (b.pairs <= 0 || !std::isfinite(b.value)) continue;`.

### N-66 — `validate_transform_table` accepts `NaN` `zmin`/`zmax` and `+Inf` tail parameters
- **Severity:** low
- **Location:** [libs/gw_engines/src/vw/back_transform.cpp:59-68](file:///C:/gw/wt/neon-review/libs/gw_engines/src/vw/back_transform.cpp#L59-L68)
- **Defect:** Comparisons `t.zmin > tab.front().first`, `t.zmax < tab.back().first`, and `!(param > 0.0)` all return `false` for `NaN` limits or `+Inf` parameters, allowing invalid tables to pass validation and emit `NaN`/`Inf` in `back_transform_value()`.
- **Concrete failing scenario:** `TransformTable` with `zmin = NaN` or `upper = {4, +Inf}` passes `validate_transform_table()` and returns `NaN`/`Inf` in the tails.
- **Suggested fix:** Require `std::isfinite(t.zmin) && std::isfinite(t.zmax)` and `std::isfinite(param)` for options `2` and `4`.

### N-67 — `ProcessRunner` drops trailing stdout/stderr bytes lacking a final newline
- **Severity:** low
- **Location:** [libs/imported/wg_core/src/ProcessRunner.cpp:57-67](file:///C:/gw/wt/neon-review/libs/imported/wg_core/src/ProcessRunner.cpp#L57-L67)
- **Defect:** `readyReadStandardOutput` only drains `\n`-terminated lines via `canReadLine()`, and the `finished` handler emits `finished(exitCode)` without draining any remaining buffered bytes, losing trailing unterminated error lines from `ProcessOutcome::console`.
- **Concrete failing scenario:** A GSLIB process prints an error without a trailing newline and exits: `console_has_error()` misses it and `RunOrchestrator::complete()` may report `Succeeded`.
- **Suggested fix:** Before `emit finished(exitCode)`, drain `m_process.readAllStandardOutput()` and emit any remaining non-empty lines.

### N-68 — `operation.cpp` omits `realizations` field validation and skips nested `RepeatGroup` `FilePath` staging
- **Severity:** low
- **Location:** [libs/gw_gslib/src/operation.cpp:277-284](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/operation.cpp#L277-L284), [libs/gw_gslib/src/operation.cpp:311-322](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/operation.cpp#L311-L322)
- **Defect:** `collect_names()` does not validate `b.realizations` field names, and `Operation::file_fields()` only inspects top-level `SequenceKind::Line` entries, skipping `FilePath` fields inside `RepeatGroup` (such as `localData[].localfl` in `schemas/gslib/trans.json`).
- **Concrete failing scenario:** Running `trans` with `ldata = 1` and an absolute path in `localData[0].localfl`: `stage_file_fields()` never copies or shortens it into the staging directory, so `trans.exe` fails to open it (or truncates paths > 40 chars).
- **Suggested fix:** Include `b.realizations->file` and `b.realizations->n` in `collect_names()`, and stage `FilePath` items inside `RepeatGroup` entries.

### N-69 — `declus` summary optimum in `orchestrator.cpp` ignores `naive_mean` (cell size `0.0`)
- **Severity:** low
- **Location:** [libs/gw_gslib/src/orchestrator.cpp:879-893](file:///C:/gw/wt/neon-review/libs/gw_gslib/src/orchestrator.cpp#L879-L893) (vs `third_party/gslib/declus/declus.f:315,371`)
- **Defect:** `orchestrator.cpp` selects the min/max over `declustered_means[0..]` without comparing against `naive_mean`, whereas `declus.f` keeps equal weights (`cell size = 0.0`, `mean = naive_mean`) whenever no tried cell size strictly improves on `naive_mean` (for `ncell > 1`).
- **Concrete failing scenario:** Run `declus` (`ncell > 1`, `iminmax = 0`) on data clustered in low values where every cell size yields a mean `>= naive_mean`: `declus.out` outputs equal weights (mean = `naive_mean`), but `DeclusterResult` reports `cell_sizes[best]` and `declustered_means[best]`.
- **Suggested fix:** Initialize the optimum to `(0.0, declus_result->naive_mean)` unless `cell_sizes.size() == 1`, matching `declus.f:371`.

### N-70 — `RemoveObject::undo()` restores unrelated cleared fields in `ActiveSelection` and emits spurious `ActiveChanged`
- **Severity:** low
- **Location:** [libs/gw_model/src/commands.cpp:199-221](file:///C:/gw/wt/neon-review/libs/gw_model/src/commands.cpp#L199-L221)
- **Defect:** `undo()` restores *every* currently empty field of `ActiveSelection` from `active_before_` (not only the fields that pointed to `id_`) and emits `ActiveChanged` unconditionally even if no field changed.
- **Concrete failing scenario:** With `active = {dataset: D1, model: M1}`, remove `D1`, manually clear `active.model`, then `undo()` removing `D1`: `active.model` is unexpectedly restored to `M1`.
- **Suggested fix:** Only restore fields where `b.<field> && b.<field>->id == id_` and `!a.<field>`, and emit `ActiveChanged` only if `a` changed.

### N-71 — `Project::Impl::executing` and `delivering` flags lack exception safety
- **Severity:** low
- **Location:** [libs/gw_model/src/project.cpp:353-387](file:///C:/gw/wt/neon-review/libs/gw_model/src/project.cpp#L353-L387)
- **Defect:** `m.executing` and `m.delivering` are cleared only on normal return with no RAII guard; if a command or listener throws an exception, the flag remains `true` permanently and all subsequent project mutations fail with `gw.project.reentrant`.
- **Concrete failing scenario:** Register a listener that throws `std::runtime_error`, execute a command and catch the exception, then execute another command -> fails permanently with `gw.project.reentrant`.
- **Suggested fix:** Reset `m.executing` and `m.delivering` via an RAII scope guard.

### N-72 — `convention::from_variowin()` silently turns `NaN` minor/vertical ranges into isotropic
- **Severity:** low
- **Location:** [libs/gw_model/src/convention/convert.cpp:276-283](file:///C:/gw/wt/neon-review/libs/gw_model/src/convention/convert.cpp#L276-L283)
- **Defect:** Because `NaN > 0.0` is `false`, `NaN` in `range_minor` or `range_vert` enters the isotropic fallback (`anis1 = 1.0, anis2 = 1.0`), bypassing `m.validate()` instead of returning `kInvalidModel`.
- **Concrete failing scenario:** `from_variowin(VarioWinModel{0.0, {{Spherical, 1.0, 10.0, NAN, 10.0, 0, 0, 0}}, true})` succeeds as an isotropic model instead of returning `gw.convert.invalid_model`.
- **Suggested fix:** Explicitly reject `!std::isfinite(s.range_minor)` (and `!std::isfinite(s.range_vert)` when `vertical_defined`) for non-Power structures before computing `minor_ok`/`vert_ok`.

### N-73 — `CoregionalizationModel::check_positive_semidefinite()` falsely rejects isotropic LMCs with differing angles
- **Severity:** low
- **Location:** [libs/gw_model/src/variogram_sets.cpp:29-37](file:///C:/gw/wt/neon-review/libs/gw_model/src/variogram_sets.cpp#L29-L37)
- **Defect:** `same_basic_structure()` compares `azimuth`, `dip`, and `plunge` even when both structures are isotropic (`anis1 == 1 && anis2 == 1`), splitting identical isotropic structures into separate matrices and failing PSD.
- **Concrete failing scenario:** 2-variable isotropic LMC where `(0,0)` and `(1,1)` have `az = 0` and `(0,1)` has `az = 90`: `check_positive_semidefinite()` fails with `gw.convert.lmc_not_psd`.
- **Suggested fix:** Check `close(a.aniso.anis1, b.aniso.anis1) && close(a.aniso.anis2, b.aniso.anis2)` first and skip angle comparisons when both ratios are close to `1.0`.

### N-74 — `VariogramModel::gamma()` masks `NaN` lags
- **Severity:** low
- **Location:** [libs/gw_model/src/variogram.cpp:62-64](file:///C:/gw/wt/neon-review/libs/gw_model/src/variogram.cpp#L62-L64), [libs/gw_model/src/variogram.cpp:147-153](file:///C:/gw/wt/neon-review/libs/gw_model/src/variogram.cpp#L147-L153)
- **Defect:** `component()` returns `0.0` when `!(h > 0.0)`, which is true for `h = NaN`, so `VariogramModel::gamma(NAN, 0, 0)` silently returns `nugget_error + nugget_micro` instead of `NaN`.
- **Concrete failing scenario:** Calling `model.gamma(NAN, 0.0, 0.0)` on a model with `nugget_micro = 0.2` returns `0.2` instead of `NaN`.
- **Suggested fix:** Return `kNaN` if `std::isnan(h)` in `component()` (and if `std::isnan(dx) || std::isnan(dy) || std::isnan(dz)` in `gamma()`).

### N-75 — `gwb gslib` sill-policy flags apply in fixed priority order instead of last-flag-wins
- **Severity:** low
- **Location:** [apps/gwb/src/gslib_command.cpp:134-156](file:///C:/gw/wt/neon-review/apps/gwb/src/gslib_command.cpp#L134-L156), [apps/gwb/src/gslib_command.cpp:314-316](file:///C:/gw/wt/neon-review/apps/gwb/src/gslib_command.cpp#L314-L316)
- **Defect:** `--rescale-sill` and `--sill-as-is` do not clear the other sill-policy booleans, and lines 314–316 apply `require` > `as_is` > `rescale` in fixed order, silently ignoring a later `--rescale-sill`.
- **Concrete failing scenario:** `gwb gslib run sgsim --project P --sill-policy require --rescale-sill` still enforces `SillPolicy::Require` and refuses a non-unit-sill model.
- **Suggested fix:** Replace the three booleans with a single `std::optional<SillPolicy>` assigned by each option.

### N-76 — `gwb self-test` and `GeostatWorkbench --self-test` hardcode `*.exe` when counting GSLIB programs
- **Severity:** low
- **Location:** [apps/gwb/src/main.cpp:104-106](file:///C:/gw/wt/neon-review/apps/gwb/src/main.cpp#L104-L106), [apps/workbench/src/self_test.cpp:165-167](file:///C:/gw/wt/neon-review/apps/workbench/src/self_test.cpp#L165-L167)
- **Defect:** Both self-tests filter GSLIB binaries strictly by `.exe` without `#ifdef _WIN32`, whereas POSIX GSLIB executables have no extension (`GslibEnvironment::executable()`).
- **Concrete failing scenario:** Running `gwb self-test` or `GeostatWorkbench --self-test` on Linux/macOS with GSLIB binaries installed reports `GSLIB 0 programs`.
- **Suggested fix:** Guard the `.exe` filter with `#ifdef _WIN32`, and count executable regular files on POSIX.

### N-77 — `NscoreDialog` silently ignores unparseable `zmin`/`zmax` text
- **Severity:** low
- **Location:** [libs/gw_ui/src/data/data_dialogs.cpp:668-669](file:///C:/gw/wt/neon-review/libs/gw_ui/src/data/data_dialogs.cpp#L668-L669)
- **Defect:** `zmin_edit_` and `zmax_edit_` have no `QDoubleValidator`, and `NscoreDialog::run()` does not check whether non-empty text failed `parse_number()`, silently falling back to `std::nullopt` (data min/max).
- **Concrete failing scenario:** Enter `"0,5"` or `"10a"` into `zminEdit` in `NscoreDialog` and run: succeeds silently using the data minimum with no error message.
- **Suggested fix:** Attach `QDoubleValidator` to `zmin_edit_`/`zmax_edit_` and reject unparseable non-empty text in `run()`.

### N-78 — `VolumeView::setCamera()` does not update XZ/YZ slice aspect ratios when vertical exaggeration changes
- **Severity:** low
- **Location:** [libs/gw_ui/src/view3d/volume_view.cpp:654-658](file:///C:/gw/wt/neon-review/libs/gw_ui/src/view3d/volume_view.cpp#L654-L658), [libs/gw_ui/src/view3d/volume_view.cpp:670-671](file:///C:/gw/wt/neon-review/libs/gw_ui/src/view3d/volume_view.cpp#L670-L671)
- **Defect:** `updateViews()` passes `d.zsiz * cam_.exaggeration` to `slices_[1]` and `slices_[2]`, but `setCamera()` only repaints `canvas3d_` and never refreshes the slice views.
- **Concrete failing scenario:** Open a 3D grid in `VolumeView` and change `exaggerationBox` from `1.0` to `10.0`: the 3D canvas stretches 10× vertically while the XZ and YZ slice views stay at 1× until the cursor or band changes.
- **Suggested fix:** Call `updateViews()` inside `setCamera()` whenever `cam_.exaggeration` changes.

### N-79 — `ToolboxPanel::openResult()` creates an untracked parentless chart window holding `Project&`
- **Severity:** low
- **Location:** [libs/gw_ui/src/toolbox/toolbox_panel.cpp:265-273](file:///C:/gw/wt/neon-review/libs/gw_ui/src/toolbox/toolbox_panel.cpp#L265-L273)
- **Defect:** When `openRequested` has no connected slot, `openResult()` creates a parentless `SessionChartView`/`CrossValidationView` holding a raw `Project&`, causing a use-after-free in `project_.unsubscribe()` if the window outlives `ToolboxPanel` and `Project`.
- **Concrete failing scenario:** Embed `ToolboxPanel` standalone without connecting `openRequested`, call `openResult(id)`, destroy `ToolboxPanel` and `Project`, then close the spawned chart window -> use-after-free crash.
- **Suggested fix:** Parent the window to `this` with `Qt::Window` (or track opened `QPointer<QWidget>` windows and delete them in `~ToolboxPanel()`).

### N-80 — `ExperimentalTab::loadObject()` drops `dip` on 3D curves with `dip_tol >= 90`, breaking subsequent `compute()`
- **Severity:** low
- **Location:** [libs/gw_ui/src/vario/experimental_tab.cpp:309-317](file:///C:/gw/wt/neon-review/libs/gw_ui/src/vario/experimental_tab.cpp#L309-L317), [libs/gw_ui/src/vario/experimental_tab.cpp:396-399](file:///C:/gw/wt/neon-review/libs/gw_ui/src/vario/experimental_tab.cpp#L396-L399)
- **Defect:** `loadObject()` only stores `dip` when `c.dir.dip_tol < 90.0`, so a 3D curve with `az_tol < 90` and `dip_tol >= 90` (e.g., from `gamv`) is loaded with an invalid `dip`, which `compute()` then rejects as a 2D direction on a 3D dataset.
- **Concrete failing scenario:** Load a 3D dataset and an `ExperimentalVariogram` with `az_tol = 22.5, dip = 0.0, dip_tol = 90.0` in `ExperimentalTab` and click `Compute` -> fails with `"direction 1 has no dip set, but the dataset is 3D"`.
- **Suggested fix:** Populate `dip` whenever `studio_->datasetIs3D()` or `c.dir.dip_tol < 90.0` (instead of conflating `dip_tol >= 90` with a 2D direction).

### N-81 — `SimulateDialog::run()` checks `engineAvailable(engine())` instead of `serviceAvailable(service())`
- **Severity:** low
- **Location:** [libs/gw_ui/src/sim/simulate_dialog.cpp:495-498](file:///C:/gw/wt/neon-review/libs/gw_ui/src/sim/simulate_dialog.cpp#L495-L498)
- **Defect:** `SimulateDialog::run()` converts the selected `service()` string to `SimEngine` (which falls back to `NativeSgsim` for any other registered simulator ID) and checks `engineAvailable(engine())` rather than `serviceAvailable(service())`.
- **Concrete failing scenario:** Register a custom `ISimulator` (or build without `native.sgsim` while another simulator is registered) and run it: `SimulateDialog::run()` checks `native.sgsim` availability instead of the selected service.
- **Suggested fix:** Replace `if (!engineAvailable(engine()))` with `if (!serviceAvailable(service()))`.
