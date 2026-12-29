# Kriging

**Analysis → Krige…**, or right-click a dataset, variogram model or grid definition → Krige… (the dialog opens with that object chosen).

## The Krige dialog

![Krige dialog, native engine, ordinary kriging of Primary](images/krige-dialog.png)

| Group | Control | Meaning |
|---|---|---|
| Inputs | Dataset, Variable, Variogram model, Grid | The grid is a grid definition object |
| Estimator | Method | The estimators of the service registry: Native 3D kriging (`native.krige3d`), Gridding Studio 2D kriging (`gs.kriging2d`), GSLIB kt3d (`gslib.kt3d`). Unavailable entries are disabled (`gs.kriging2d`: 3D grids and datasets with a Z column; `gslib.kt3d`: no kt3d executable) |
| | Kriging type | Ordinary, Simple, Universal with a linear drift (x, y) or a quadratic drift (x, y, x², y², xy) |
| | Simple kriging mean | Simple kriging only |
| | Search radii (major, minor, vertical) | 0 ("model") = the practical ranges of the model's longest **bounded** structure, with its angles ([conventions.md §4.1](../conventions.md#41-search-neighbourhood-searchparams-fix-round-b)); every engine, GSLIB kt3d included |
| | Data (min, max, per octant) | Neighbour limits; per octant 0 = no octants. The octants are GSLIB octants (4 on a plane) for `native.krige3d` and kt3d, eight 45° sectors for `gs.kriging2d` (decision E-V-5; tooltip) |
| | Block discretisation | 1 1 1 = point kriging |
| | Block rule | `gs.kriging2d` block kriging only: "Gauss-Legendre 3x3 (Gridding Studio)" (default) or "Surfer-compatible"; see [Block rule](#block-rule). Disabled, with a tooltip, for `native.krige3d`, GSLIB kt3d and point kriging |
| | Report standard deviation instead of variance | Second band named `stddev` instead of `variance` |
| | Variance / std-dev convention | Surfer (default) or noise-free surface; see [below](#standard-deviation-convention). A **project setting**: one value for every window and `gwb`, saved with the project |
| Buttons | Run, Cross-validate, Open result | |

The run happens in the background; the status line shows progress. The result is a grid named "<variable> kriged (<service>)" with bands `estimate` and `variance` (or `stddev`), built from the dataset, the model and the grid definition. A run record keeps the parameters and the estimator's notes.

The dialog offers Ordinary, Simple and Universal kriging (linear or quadratic drift; every estimator, recorded as `drift_terms` and re-run; `gwb krige --type kt --drift …` takes any term set). It also offers **External drift (KED)** and **Simple, locally varying mean (LVM)**; see [External drift and local mean](#external-drift-and-local-mean). The run record is written when the computation ends: a cancelled or failed run appears once in the run log, finished.

The status line ends with the estimator's notes ("notes: …"): what an engine did differently from the request (for example kt3d's noise-free variance, a clamped negative variance), so a switch of Method never changes the result silently.

**Cross-validate** (native methods) runs leave-one-out cross-validation with the dialog's settings and adds a `CrossValidation` object; the run record's log line gives the point count, ME, MSE, MSSE and the correlation. Double-click the object in the project tree for the [cross-validation view](view3d.md#cross-validation-view) (table, statistics, scatter plot, error map). For GSLIB kt3d use `koption` = 1 in the Toolbox: the result is a `CrossValidation` object like the native one (kt3d writes estimates with three decimals; the true values are taken from the dataset), and the dataset is not changed.

## External drift and local mean

For **External drift (KED)** the estimate is ordinary kriging with one more unbiasedness condition: the estimate follows a secondary variable (the *drift*, e.g. elevation or a seismic attribute) linearly. For **Simple, locally varying mean (LVM)** simple kriging is applied to the residuals from a mean that varies in space (GSLIB kt3d `ktype` 3 and 2). Both need the drift / mean twice:

| Where | From (group "Drift / local mean") |
|---|---|
| At the grid nodes | A **grid** (any band; default band `drift`, else the first) or a **dataset whose rows are the grid nodes** (x fastest, then y, then z; with X/Y columns the rows must lie at the nodes), column chosen in "Band / column" |
| At the data | A column of the dataset, or "(sample the drift grid at the data)": the value of the drift cell containing each datum. Data without a drift value are not used |

"KED: add the linear trend (x, y)" adds the x and y drift terms (KED with a trend). The source is recorded in the run record as binding `drift` (role `drift_grid` or `drift_column`, its revision and band / column) with `parameters.drift_band` and `parameters.external_drift_variable`: the kriged grid depends on it, so changing the drift grid or the drift column makes the result stale, and **Re-run** reads the current drift again. `gwb krige --type ked|lvm --drift-grid NAME [--drift-band BAND] [--drift-column COLUMN]` (or `--drift-dataset NAME --drift-band COLUMN`) builds the same request.

| Estimator | KED | LVM |
|---|---|---|
| `native.krige3d` | Yes, with any trend terms; a drift grid of another geometry is sampled at the cell containing each node (run note) | Yes |
| `gs.kriging2d` | Gridding Studio's external drift: constant + drift only (trend terms refused); the drift at the data is always interpolated from the drift grid (the column is noted as unused) | Refused |
| `gslib.kt3d` | `ktype 3` + `idrif`; the drift grid is written as `extfl` (it must have the grid's geometry and no missing values), the drift at the data as column `iextv` | `ktype 2` |

The bundled kt3d needed a fix for this (GW-ADAPT in `third_party/gslib/kt3d/kt3d.f`: its optimised grid loop never read `extfl` and every KED system was singular). The oracle cases `kt3d_2d_ked`, `kt3d_2d_ked_lin`, `kt3d_2d_lvm` and `kt3d_2d_ked_xval` compare `native.krige3d` with it to kt3d's print precision.

## Native or Gridding Studio or GSLIB

| | `native.krige3d` | `gs.kriging2d` | GSLIB kt3d |
|---|---|---|---|
| Dimension | 2D and 3D | 2D grids only (the entry is disabled for a 3D grid) | 2D and 3D |
| Method | kt3d's method, written in C++ | Gridding Studio's Surfer-validated kriging, called unchanged | The Fortran program |
| Model | The unified model exactly (rotated 3D anisotropy per structure) | Horizontal section of the model (exact for data and grid on one plane) | Converted to GSLIB; refused if the model has an error nugget, more than 4 structures, or a type GSLIB lacks |
| Error nugget | Yes | Yes | No (fold into `c0` to run) |
| Blocks | kt3d convention: `nxdis·nydis·nzdis` points, nuggets excluded from the block covariance | 3×3 Gauss–Legendre nodes over one cell (the counts are not used); `block_rule`: Gauss–Legendre weights (default, = Gridding Studio) or Surfer's table (corners 25/384, reproduces Surfer's block grids) | `nxdis nydis nzdis` |
| Neighbour order at equal distance | (distance, data index); GSLIB's own order only through the API (parity tests) | Gridding Studio's | Super-block order, single precision |

Native results match kt3d to its print precision except at ties on the max-data boundary (on the `kt3d_2d_ok` oracle case, 66 of 625 nodes differ, all at such ties).

**GSLIB kt3d** (`gslib.kt3d`) is an estimator service like the native ones (fix round B): the dialog and `gwb krige` build one request and only the engine differs. The service maps every field of the request to kt3d or refuses / notes what kt3d cannot do:

| Request field | kt3d |
|---|---|
| Kriging type | Simple → `ktype 0` + `skmean`; Ordinary → `ktype 1`; universal drift → `ktype 1` + `idrif`; external drift → `ktype 3` (+ `idrif`), locally varying mean → `ktype 2`, with `extfl` / `iextv` ([above](#external-drift-and-local-mean)) |
| Search radii and angles | `radius radius1 radius2`, `sang1 sang2 sang3` (as typed; 0 = from the model, the same rule as the native estimators) |
| Data (min, max, per octant) | `ndmin`, `ndmax`, `noct` |
| Block discretisation | `nxdis nydis nzdis` |
| Report standard deviation | kt3d writes the variance; the service returns `sqrt` of it in a `stddev` band (negative variances clamped to 0, with a note) |
| Std-dev convention | kt3d has no error nugget: a model with one is refused unless "fold error nugget" (a project setting, Toolbox binding options or `gwb krige --fold-error-nugget`) is on; the notes then say how the convention was met |

The result is a grid with bands `estimate` and `variance` (or `stddev`), like the native ones; the run record (operation `gslib.kt3d`) holds the request, the kt3d values under `parameters.gslib`, and the `.par` text. Re-run repeats it through the service. The kt3d form of the Toolbox remains available for everything else (cross-validation, `koption`, drift terms, …).

### 2D data and the grid

Data without a Z column lie on the grid's first layer, `z = zmn`, for `native.krige3d` (a run note appears when `zmn ≠ 0`) and for GSLIB kt3d (the binder exports a constant Z column). `gs.kriging2d` is 2D only and refuses a dataset with a Z column (the dialog disables it). Data with a Z column keep their coordinates. See [conventions.md §4](../conventions.md#4-grids).

## Standard-deviation convention

The Workbench follows **Surfer's convention by default**: the reported kriging variance and standard deviation **include the error nugget**. For point kriging:

```text
σ²_reported = σ²_noise-free + nugget_error
```

The alternative, the noise-free-surface convention (Gridding Studio's own output), excludes it.

- The difference exists only when the model has an error nugget (the Model tab's "Error nugget"). With `nugget_error = 0` both conventions give the same numbers.
- **Block kriging:** nothing is added under either convention; this is also what Surfer does (its block standard deviations exclude the error nugget, [validation finding V-F8](../validation/findings.md)). The run record carries a note "block kriging: the error nugget is not added…" when the model has an error nugget.
- GSLIB kt3d has no error nugget at all.
- The convention is also recorded on the result: the variance (or standard deviation) band of the kriged grid carries a band note with the run note text, shown in the properties panel and saved with the grid. The panel also lists the run's parameters and notes.

### How to switch

- **Krige dialog:** "Variance / std-dev convention" (Surfer, the default, or noise-free surface).
- **`gwb krige`:** `--stddev-convention surfer|noise-free` (default: the project setting, `gwb project settings --stddev-convention`).
- **Code:** `KrigeParams::variance_includes_error_nugget` (`true` = Surfer, default; `false` = noise-free surface), in `libs/gw_engines/include/gw/engines/services.hpp`.

Every native kriging and cross-validation run records the choice twice: under `parameters.variance_includes_error_nugget` and as the **first run note**, for example "std-dev convention: Surfer (default): reported variance includes the error nugget (0.25) at points".

## Block rule

`gs.kriging2d` integrates block covariances over 3x3 Gauss-Legendre nodes per cell; the X/Y discretisation counts only switch block kriging on (above 1). Two weight tables are available ([validation finding V-F8](../validation/findings.md)):

- **Gauss-Legendre 3x3 (Gridding Studio)**, the default: the normalised product weights, bit-identical to Gridding Studio.
- **Surfer-compatible**: Surfer's table (corner weights 25/384 instead of 25/324). It reproduces Surfer's block grids, values and standard deviations, to about 1e-9.

`native.krige3d` and GSLIB kt3d discretise blocks the kt3d way (`nxdis·nydis·nzdis` points) and have no block rule.

- **Krige dialog:** "Block rule", enabled for `gs.kriging2d` with an X or Y block discretisation above 1.
- **`gwb krige`:** `--block-rule gauss-legendre|surfer` (default `gauss-legendre`).
- **Code:** `KrigeParams::block_rule` (`BlockRule::GaussLegendre`, default, or `BlockRule::Surfer`).

Block kriging runs record the rule under `parameters.block_rule` (`"gauss-legendre"` or `"surfer"`) and as a run note, e.g. "block rule: Surfer-compatible (3x3 nodes, corner weights 25/384; …)". Re-running a stale result repeats the recorded rule; records written before the option existed re-run with Gauss-Legendre. If `native.krige3d` is given `--block-rule surfer`, the note says the rule was ignored.

## Kriging services

`gwb services` lists the estimators:

```text
estimator:
    gs.kriging2d           Kriging 2D (Gridding Studio)
    gslib.kt3d             GSLIB kt3d
    native.krige3d         Kriging 3D (native)  (default)
```

`native.krige3d` is the default estimator (decision E-G-1). `gwb krige --service gslib.kt3d` runs the same request through kt3d.

### Other Gridding Studio 2D methods (Grid data…)

Gridding Studio's deterministic 2D methods are services of the kind `interpolator` (no variogram model): `gs.idw` (inverse distance to a power, the default), `gs.shepard` (modified Shepard), `gs.min_curvature`, `gs.rbf` (five basis functions), `gs.natural_neighbour`, `gs.nearest_neighbour`, `gs.moving_average`, `gs.polynomial` (regression), `gs.local_polynomial` and `gs.triangulation` (linear interpolation). They run the copied `gs_gridding` functions on the dataset's X/Y and a 2D grid definition and give a grid with band `estimate` (NaN where a method leaves a node blank, e.g. outside the hull or the search radius).

- **GUI:** Analysis > **Grid data…** (also on datasets and grid definitions in the project tree). Choose the method; the form below it shows that method's options with tooltips. Anisotropy is given as a ratio (>= 1) and an azimuth in degrees clockwise from north, as everywhere in the Workbench; the run note gives the Gridding Studio angle it became.
- **CLI:** `gwb grid data --method gs.rbf --set kernel=thin_plate_spline`; `gwb grid methods` lists every method with its options and defaults ([CLI](cli.md#gwb-grid)).
- **Surfer-compatible options** (default off = Gridding Studio's results; decision D48, docs/validation/findings.md):
  - `gs.rbf` `surfer_compatible`: Surfer's interpolant adds a constant term (multiquadric, inverse multiquadric) or a linear term c + a·x + b·y (multilog, natural cubic spline, thin plate spline) with the matching side conditions, and its automatic R² is (data-extent diagonal)² / (25 n) rounded to two significant digits. Reproduces Surfer's grids to ~1e-9 of the z-range (V-F4).
  - `gs.natural_neighbour` `surfer_compatible`: also blanks nodes closer than 0.4 × the smaller grid spacing to the convex hull of the data, nodes on the hull included, which is Surfer's blank mask; with it the values match Surfer's too (V-F9). (The cell of a node near a long hull edge used to be truncated; that bug is fixed for every run, so natural-neighbour grids near the hull differ from those of earlier versions.)
  - `gs.min_curvature` `surfer_compatible`: a datum's residual is taken against the trend plane at its own location and the ghost node outside a data-holding edge node lies on the plane, as in Surfer; reproduces Surfer's converged grids with zero tension (V-F5). Data more than half a cell outside the grid act only through the trend plane, in Surfer as in Gridding Studio. (The `use_outside_data` option of earlier versions was removed: it was not Surfer's rule. Projects that recorded it still open and re-run; the option is ignored.)
  - `gs.idw`, `gs.nearest_neighbour`, `gs.moving_average` `surfer_compatible`: a datum exactly on the search radius / ellipse is decided as Surfer does (it scales by 1 / R rounded to single precision, so with R = 20 such a datum is left out, with R = 4 it is kept); IDW and nearest neighbour also rank equally distant data by smaller x, then smaller y (Gridding Studio: input order). Surfer's nearest neighbour ignores anisotropy; leave it at 1 to compare.
  - `gs.local_polynomial` `surfer_compatible`: least-squares weight (1 − d/R)^(2p) (Surfer applies its weight to the residual), only the requested order (a node where it cannot be fitted is blank, no lower-order fallback), Surfer's search boundary.
  - `gs.shepard` `surfer_compatible`: the radius of a datum's local quadratic is 1.01 × the distance to its NQ-th neighbour (Gridding Studio, after Renka: the (NQ + 1)-th).
  - 8-sector search (`gs.kriging2d`): a datum exactly on a sector boundary can fall on the other side than in Surfer; no rule reproduces Surfer's choices, so nothing is changed (V-F3).
- **Record:** the run record keeps every option (defaults filled in), so a stale result re-runs with the same options. Minimum curvature notes whether it converged; the notes of `gs.rbf`, `gs.natural_neighbour` and `gs.min_curvature` say which convention was used (automatic R² value, polynomial term, hull margin, extended lattice size).

## Cokriging

Cokriging estimates a primary variable from its own data and one or two secondary variables (GSLIB cokb3d's method). It needs a **coregionalization model** (linear model of coregionalization, LMC): one set of basic structures (type, range, anisotropy) shared by every direct and cross variogram, with one sill matrix per structure plus nugget matrices; every matrix must be positive semi-definite. The project checks this when the model is used (`gw.convert.lmc_not_psd`, `gw.convert.lmc_structures`). Experimental cross-variograms are the `cross semivariogram` estimator of `vw.directional` (the same values as gamv `ivtype 2`).

- **Services:** kind `cokriger`: `native.cokrige3d` (default) and `gslib.cokb3d` (the same request through cokb3d). The native engine reproduces cokb3d's search (one ellipsoid, the primary radii; `--ndmax` primary and `--ndmax-sec` secondary data) and its three systems: `simple` (known means), `ordinary` (one unbiasedness constraint, secondaries shifted to the primary mean; cokb3d `ktype 1`) and `ordinary-traditional` (primary weights sum to 1, each secondary's to 0; `ktype 2`). Against cokb3d's outputs it agrees to 5e-5 (estimate) and 3e-6 relative (variance). Its variance is the full cokriging variance; cokb3d's subtracts the Lagrange multipliers unscaled, which the GSLIB engine keeps.
- **Collocated cokriging:** the secondary is a grid on the target grid definition (one value per node; band `secondary`, else the first band, or `--secondary-band`). The cross covariance comes from the LMC or from Markov model 1 (the primary model, the correlation coefficient ρ and the secondary variance). Nodes without a secondary value are not estimated.
- **Fitting an LMC:** `gwb lmc fit` (Goulard–Voltz: given basic structures, every coefficient matrix projected onto the PSD cone at each step) on direct and cross experimental variograms. A fitted matrix is often rank 1 (on the PSD boundary); `native.cokrige3d` accepts it, `gslib.cokb3d` refuses a model that cokb3d's own check rejects (zero direct nugget or sill, or c_ii·c_jj < c_ij² in single precision; `gw.gslib.cokb3d_not_posdef`) because cokb3d would stop at a console prompt.
- **CLI:** `gwb cokrige` ([CLI](cli.md#gwb-cokrige)). The run record binds the dataset, the coregionalization model (or the primary model), the grid definition and the secondary grid; changing any of them makes the result stale, and `gwb project rerun-stale` re-runs it.
- **GUI:** Analysis > **Cokriging…** (also the **Cokriging…** button of the Krige dialog and **Cokrige…** on a coregionalization model in the project tree): engine, dataset, primary, grid definition, full (secondary columns) or collocated (secondary grid and band), LMC or Markov model 1 (primary model, ρ, secondary variance), system, means, search radius (empty = from the primary model), maximum primary / secondary data. It runs in the background; **Cancel run** leaves no run record. A stale result has **Re-run** in the project tree. Coregionalization models are built in the Variogram Studio's [Coregionalization tab](variogram-studio.md#coregionalization-tab-cross-variograms-and-the-lmc).

Not offered: faults and breaklines (no polyline objects).

## Indicator kriging

Indicator kriging estimates, at every node, the probability that the variable is at or below each cutoff of an **indicator model set** (GSLIB ik3d's method, continuous variable). A datum codes as 1 at a cutoff when z <= cutoff, else 0, the same rule as the indicator variograms and SISIM. The result is a grid with one band per cutoff, named `prob_le_<cutoff>` (band note `P(Z <= cutoff)`).

- **Services:** kind `indicator_kriger`: `native.ik3d` (default) and `gslib.ik3d` (the same request through ik3d). Full IK solves one system per cutoff with that cutoff's model; a median-IK set (one model) solves one system per node and uses its weights for every cutoff. **Ordinary** IK constrains the weights to sum to 1; **simple** IK uses the global cdf as the means. The global cdf is typed (one value per cutoff) or taken from the data: the proportion at or below each cutoff, declustered with a weight set if you choose one. A neighbourhood with no datum gives the global cdf; fewer than the minimum data, or a singular system, leaves the node empty.
- **Order relations:** the probabilities are clipped to [0, 1] and made non-decreasing as ik3d does (the average of the upward and the downward corrected ccdf). The run notes say how many values moved. `native.ik3d` can skip the correction (raw kriged values); `gslib.ik3d` cannot and refuses that request.
- **Agreement with ik3d:** with ik3d's neighbour order `native.ik3d` reproduces the GSLIB oracle outputs to the printed 4 decimals; the default order breaks ties between data at the same distance by data index, which changes a few nodes on gridded data such as cluster.dat. `gslib.ik3d` refuses Gaussian structures, more than 50 cutoffs and more than 256 data per system (ik3d limits). Categorical indicators and soft indicator data stay in the GSLIB Toolbox (ik3d, then postik for E-type and quantiles).
- **CLI:** `gwb ik` ([CLI](cli.md#gwb-ik)). The run record binds the dataset, the indicator model set and the grid definition; changing any of them (or the weight set behind the global cdf) makes the result stale, and `gwb project rerun-stale` re-runs it.
- **GUI:** Analysis > **Indicator kriging…** (also the **Indicator kriging…** button of the Krige dialog and **Indicator kriging…** on an indicator model set in the project tree): engine, dataset, variable, indicator model set, grid definition, system, global cdf, weight set, search radius (empty = from the first model), minimum and maximum data, octants, order-relation correction. It runs in the background; **Cancel run** leaves no run record.
