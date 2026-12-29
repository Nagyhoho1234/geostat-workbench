# Data menu

Wave-4 dialogs for preparing data and targets. Every dialog writes through one undoable command (Edit → Undo removes everything it added). Declustering, normal score and back-transform also write a run record (backend native, operation = the service id) with the parameters and notes. Each entry is also in the project tree's context menu, with the right-clicked object chosen.

| Menu entry | Tree entry on | Result |
|---|---|---|
| Import CSV points… | — | A dataset from a delimited text file, made active |
| Import vector points… | — | A dataset from a point layer of a Shapefile, GeoPackage, GeoJSON, … (GDAL), made active |
| Import grid… | — | A grid from Surfer `.grd`, GeoTIFF, ESRI ASCII, VTK or GeoEAS (and optionally its grid definition) |
| New grid definition… | Dataset | A grid definition (`GridDef`), made active |
| (Edit grid definition…) | Grid definition | The same object, changed |
| Decluster… | Dataset | A weight set on the dataset and a declustering summary |
| Normal score… | Dataset | A score column on the dataset and a transform table |
| Back-transform… | Grid, transform table | A new grid with back-transformed values |
| Indicator models… | Variogram model; (Edit…) on an indicator model set | An indicator model set, made active |
| Export grid… | Grid | A file: GeoEAS, Surfer 7 `.grd`, GeoTIFF, ESRI ASCII, VTK |

## CSV import

**Data → Import CSV points…** asks for a file (`*.csv *.txt *.tsv *.dat`) and opens the import dialog. The file is read once; every option change re-reads it and updates the preview (first 20 rows of the numeric columns) and the summary line.

| Option | Choices | Auto-detect |
|---|---|---|
| Delimiter | comma, semicolon, tab, blanks | the character found the same number of times on the first lines (outside quotes); tab before semicolon before comma; none: blanks |
| Decimal point | point (1.5), comma (1,5) | comma when the delimiter is not a comma and values are written like `1,5` and never like `1.5` |
| Header | first row holds the names, no header row | a header when the first row has a field that is not a number and not a missing token; without a header the columns are `col1`, `col2`, … |
| Skip lines | 0–1000 | lines dropped before the header or the first row |
| Missing values | tokens separated by blanks; default `NA N/A NaN null -999` | an empty field is always missing; tokens match case-insensitively, a number token also matches numerically (`-999` matches `-999.0`) |

Fields may be quoted (`"…"`, `""` inside a quoted field is a quote; a quoted field may hold the delimiter or a line break). A UTF-8 byte-order mark and blank lines are skipped. A short row is padded with missing values; a row with more fields than the header is an error. Thousands separators are not supported.

A column with any value that is neither a number nor a missing token (a sample id, a lithology code) is a **text column**: it is left out, and the summary line names it.

Then choose the X and Y columns (detected from names such as `x`, `east…`, `easting`, `y`, `north…`; otherwise the first two columns), the Z column (detected from `z`, `elev…`, `depth…`; choose "(none)" for a 2D dataset), the variables (default: every other column) and the name (default: the file name). The dataset gets the same X/Y/Z and Variable roles as a GeoEAS import, becomes the active dataset, and one undo removes it.

The parser is `gw/model/csv.hpp` (gw_model), shared with `gwb data import-csv` ([CLI](cli.md#gwb-data)).

## Vector point import

**Data → Import vector points…** reads Shapefile, GeoPackage, GeoJSON, GML, GPX, KML/KMZ, MapInfo and DXF files through GDAL/OGR (Gridding Studio's `gs_io` vector codecs). When several layers hold points, the layer is asked for.

- The point geometry gives the X and Y columns, and Z when the layer has 3D points. A multi-point gives one row per point, each with the feature's attributes.
- Numeric attribute fields (integer or real) become variables; a field that is unset on a feature is a missing value. Text fields are left out and named in the log.
- Layers with lines or polygons are refused. No centroids are made: a polygon centroid is not a sample location.
- The file's coordinate reference system is stored on the dataset (see [Coordinate reference systems](#coordinate-reference-systems)).

The code is `gw/app/vector_import.hpp`, shared with `gwb data import-vector` ([CLI](cli.md#gwb-data)).

## Grid import

**Data → Import grid…** is the inverse of the grid export below: Surfer `.grd` (Surfer 6 ASCII/binary and Surfer 7), GeoTIFF, ESRI ASCII and VTK give one band named `value`. Blank nodes (the Surfer blank value 1.70141e38 and above, the file's no-data value) become missing values. The grid geometry comes from the file (cell centres are the file's nodes; a one-row or one-column grid takes the cell size of the other axis). A GeoEAS `.dat` file has no geometry: a grid definition of the project is asked for, and every column becomes a band. Optionally the grid's geometry is also added as a grid definition, to krige or simulate on the same nodes. The band note says which file the grid came from; the file's CRS (embedded or a `.prj` / `.gsr2` / `.aux.xml` sidecar) is stored on the grid. A VTK file written by the export holds blanks as 0, so they do not come back as missing.

## Coordinate reference systems

Datasets and grids carry a coordinate reference system (CRS). It is a label: the Workbench never reprojects coordinates.

- **Where it comes from:** vector and grid import store the file's CRS. A CSV file has none: use **Set CRS…** on the dataset in the project tree (or `gwb data import-csv --crs`). **Set CRS…** accepts `EPSG:23700` (or the bare code), WKT, or a PROJ string; empty clears it. It is undoable.
- **Results inherit it:** a grid made by kriging, simulation or any other run takes the CRS of its inputs. A stack, a model or a declustering result shows the CRS of its inputs in the properties panel ("from the inputs").
- **Mixed inputs:** when the inputs of one run have different CRSs, the result takes the first input's CRS and the run record gets a note naming both. Nothing is reprojected; reproject the data elsewhere (a GIS) first.
- **Changing it** makes results that depend on the dataset's coordinates stale.
- **Export:** GeoTIFF embeds the CRS; ESRI ASCII, VTK and Surfer `.grd` get a `.prj` sidecar (Surfer also a `.gsr2`). GeoEAS files have no place for it.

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
