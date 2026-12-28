# Data menu

Wave-4 dialogs for preparing data and targets. Every dialog writes through one undoable command (Edit → Undo removes everything it added). Declustering, normal score and back-transform also write a run record (backend native, operation = the service id) with the parameters and notes. Each entry is also in the project tree's context menu, with the right-clicked object chosen.

| Menu entry | Tree entry on | Result |
|---|---|---|
| New grid definition… | Dataset | A grid definition (`GridDef`), made active |
| (Edit grid definition…) | Grid definition | The same object, changed |
| Decluster… | Dataset | A weight set on the dataset and a declustering summary |
| Normal score… | Dataset | A score column on the dataset and a transform table |
| Back-transform… | Grid, transform table | A new grid with back-transformed values |
| Indicator models… | Variogram model; (Edit…) on an indicator model set | An indicator model set, made active |
| Export grid… | Grid | A file: GeoEAS, Surfer 7 `.grd`, GeoTIFF, ESRI ASCII, VTK |

## Grid definitions

**Data → New grid definition…**

- **From a dataset extent:** choose the dataset, 2D or 3D, *cell size* or *node counts*, and a margin, then **Compute from dataset**.
  - Cell size: the cells cover the extent plus the margin and the grid is centred on it (`n = ceil(width / size)`).
  - Node counts: the cells tile the extent exactly (`size = width / n`, first centre at `min + size/2`).
  - 2D grids have `nz = 1` and `zmn` = the middle of the data's Z range (0 for data without Z), so 2D data lie on the grid's layer ([conventions §4](../conventions.md#4-grids)).
- **Geometry:** nodes, first cell centre and cell size per axis (GSLIB convention). The fields keep the exact values; type them directly to define a grid without a dataset.
- **Make it the active grid** (on by default): GSLIB forms and the Krige/Simulate dialogs then use it.

The grid definition has no dependency on the dataset, so adding weights or columns to the data does not make it stale. Right-click a grid definition → **Edit grid definition…** to change it (one undo entry); dependent results become stale.

`gwb grid create` does the same from the command line ([cli](cli.md#gwb-grid)).

## Declustering

**Data → Decluster…** runs `vw.declus.cell` (VarioWin's port of GSLIB `declus`) or `vw.declus.polygon` (when built with GEOS).

| Control | Meaning |
|---|---|
| Cell sizes: count, min, max | GSLIB `ncell`, `cmin`, `cmax` (24, 1, 25) |
| Origin offsets | GSLIB `noff` (8) |
| Objective | Minimum (default) or maximum declustered mean (GSLIB `iminmax`) |
| Fixed cell size | > 0 skips the search |
| Cell anisotropy | y/x and z/x |
| Weight set name | Default `declus`; a number is added when the name is taken |

The weights (mean 1) go into the dataset; a summary object keeps the declustered mean per cell size, the naive and declustered means and the chosen size. "Make the weight set active" (on by default) makes GSLIB forms and the native dialogs use it.

## Normal score and back-transform

**Data → Normal score…** runs `vw.nscore`: a column `<variable>_ns` (or the name you give) and a transform table referenced by the dataset. Choose the declustering weights for the cdf; set zmin/zmax and the tails (lower: 1 linear, 2 power; upper: 1 linear, 2 power, 4 hyperbolic) used by later back-transforms. The table is used by GSLIB forms (transform role) and by native SGSIM.

**Data → Back-transform…** back-transforms one band of a grid (for example a kriged normal-score estimate) with a transform table, GSLIB `backtr` semantics. Empty nodes stay empty. Back-transforming a variance band is allowed but not meaningful; the run record says so.

## Indicator model sets

**Data → Indicator models…** builds the `IndicatorModelSet` that native SISIM (and GSLIB ik3d/sisim through the binder) needs.

1. Choose a dataset and variable, a number of cutoffs and **Cutoffs at quantiles** (data quantiles k/(n+1)); or **Add cutoff** and type values. Cutoffs must increase.
2. Pick a variogram model per cutoff in the table, or choose one and **Use for every cutoff**.
3. **Median IK** uses the first row's model for every cutoff (one model stored).
4. **Rescale each model's sill to F(1 − F)** scales nuggets and sills so the total sill is the indicator variance at the cutoff (F = the data's cdf, unweighted). Off by default.

The set depends on the models chosen. Right-click a set → **Edit indicator models…** keeps its cutoffs and median flag; the stored models are values, so choose the models again.

## Grid export

**Data → Export grid…** or right-click a grid → **Export grid…**. The format follows the extension:

| Extension | Format | Bands | 3D |
|---|---|---|---|
| `.dat` (also `.gslib`, `.out`, `.geoeas`) | GeoEAS, GSLIB order, NaN written as −999 | all | yes |
| `.grd` | Surfer 7 binary | one (asked when there are several) | no |
| `.tif` | GeoTIFF (GDAL) | one | no |
| `.asc` | ESRI ASCII | one | no |
| `.vtk` | legacy VTK | one | no |

Node coordinates are exactly those of the grid definition (the conversion to Gridding Studio's grid keeps `xmn + i·xsiz` bit for bit, finding V-F1). `gwb export` does the same.
