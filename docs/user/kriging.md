# Kriging

**Analysis → Krige…**, or right-click a dataset, variogram model or grid definition → Krige… (the dialog opens with that object chosen).

## The Krige dialog

| Group | Control | Meaning |
|---|---|---|
| Inputs | Dataset, Variable, Variogram model, Grid | The grid is a grid definition object |
| Estimator | Method | Native 3D kriging (`native.krige3d`), Gridding Studio 2D kriging (`gs.kriging2d`), GSLIB kt3d (Toolbox). Unavailable entries are disabled |
| | Kriging type | Ordinary or Simple |
| | Simple kriging mean | Simple kriging only |
| | Search radii (major, minor, vertical) | 0 ("model") = the practical ranges of the model's longest structure, with its angles |
| | Data (min, max, per octant) | Neighbour limits; per octant 0 = no octants |
| | Block discretisation | 1 1 1 = point kriging |
| | Block rule | `gs.kriging2d` block kriging only: "Gauss-Legendre 3x3 (Gridding Studio)" (default) or "Surfer-compatible"; see [Block rule](#block-rule). Disabled, with a tooltip, for `native.krige3d`, GSLIB kt3d and point kriging |
| | Report standard deviation instead of variance | Second band named `stddev` instead of `variance` |
| | Variance / std-dev convention | Surfer (default) or noise-free surface; see [below](#standard-deviation-convention). Disabled for GSLIB kt3d |
| Buttons | Run, Cross-validate, Open result | |

The run happens in the background; the status line shows progress. The result is a grid named "<variable> kriged (<service>)" with bands `estimate` and `variance` (or `stddev`), built from the dataset, the model and the grid definition. A run record keeps the parameters and the estimator's notes.

The dialog offers only Ordinary and Simple kriging. Universal kriging, external drift and non-stationary SK are implemented in `native.krige3d` but have no GUI; use GSLIB kt3d (`ktype`) in the Toolbox.

**Cross-validate** (native methods) runs leave-one-out cross-validation with the dialog's settings and adds a `CrossValidation` object; the run record's log line gives the point count, ME, MSE, MSSE and the correlation. Double-click the object in the project tree for the [cross-validation view](view3d.md#cross-validation-view) (table, statistics, scatter plot, error map). For GSLIB kt3d use `koption` = 1 in the Toolbox: the result is a `CrossValidation` object like the native one (kt3d writes estimates with three decimals; the true values are taken from the dataset), and the dataset is not changed.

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

When you choose **GSLIB kt3d**, the dialog makes your choices the active selection, writes `ktype`, `skmean`, `ndmin`, `ndmax`, `noct` and `nxdis/nydis/nzdis` into the kt3d form of the Toolbox and runs it there. The result appears in the Toolbox results and in the tree.

### 2D data and the grid

Data without a Z column lie on the grid's first layer, `z = zmn`, for `native.krige3d` (a run note appears when `zmn ≠ 0`) and for GSLIB kt3d (the binder exports a constant Z column). `gs.kriging2d` ignores z. Data with a Z column keep their coordinates. See [conventions.md §4](../conventions.md#4-grids).

## Standard-deviation convention

The Workbench follows **Surfer's convention by default**: the reported kriging variance and standard deviation **include the error nugget**. For point kriging:

```text
σ²_reported = σ²_noise-free + nugget_error
```

The alternative, the noise-free-surface convention (Gridding Studio's own output), excludes it.

- The difference exists only when the model has an error nugget (the Model tab's "Error nugget"). With `nugget_error = 0` both conventions give the same numbers.
- **Block kriging:** nothing is added under either convention; this is also what Surfer does (its block standard deviations exclude the error nugget, [validation finding V-F8](../validation/findings.md)). The run record carries a note "block kriging: the error nugget is not added…" when the model has an error nugget.
- GSLIB kt3d has no error nugget at all.

### How to switch

- **Krige dialog:** "Variance / std-dev convention" (Surfer, the default, or noise-free surface).
- **`gwb krige`:** `--stddev-convention surfer|noise-free` (default `surfer`).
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
    native.krige3d         Kriging 3D (native)
```

Neither is marked as the default estimator.

### Other Gridding Studio 2D methods

Gridding Studio's library (`libs/imported/gs_gridding`) also has inverse distance, Shepard, minimum curvature, radial basis functions, natural neighbour, nearest neighbour, moving average, polynomial regression, triangulation with linear interpolation, cokriging and indicator kriging. None of them is registered as a service (only `gs.kriging2d` is an `IEstimator`), so neither the Krige dialog nor `gwb krige` offers them; they would first need an estimator adapter in `gw_engines`.
