# 3D view and charts

## 3D view

![3D view of ten SGSIM realizations](images/view3d.png)

Right-click a grid or a realization stack → **3D view**, or **Analysis → 3D view** (it opens the grid or stack selected in the tree, else the most recent one). The view opens as a closable page.

The bar at the top:

| Control | Meaning |
|---|---|
| Band | Band of a grid (`estimate`, `variance`, `etype`, …) |
| realization N | Realization of a stack (1-based) |
| Mode | Orthogonal slices, Voxel block, Cutaway at cursor |
| ix, iy, iz | The cursor cell (0-based indices) |
| z × | Vertical exaggeration (default 1) |

Below it are the 3D canvas and three slice views: XY level, XZ section, YZ section.

- Drag with the left mouse button in the 3D canvas to turn the camera (azimuth and elevation).
- Click a cell in a slice view to move the cursor there. The footer shows the cell indices, its coordinates and value, and the color scale range.
- Missing values are transparent.

The view is drawn with QPainter (orthographic camera, painter's algorithm), not OpenGL or VTK, so it also works offscreen. It suits block models of moderate size; a VTK voxel view is a possible later build option.

The view follows the project: if the object changes or is removed, the view updates or says so.

## Chart views

![Histogram of a kriged grid](images/chart-kriged-grid.png)

![Location map of cluster.dat](images/chart-location-map.png)

Double-click an object in the tree (or right-click → Open chart view) to open a chart page. Toolbox results open the same way. The charts are WinGslib's Qt Charts views fed from the project.

| Object | Charts |
|---|---|
| Dataset | Histogram, Probability plot, Location map, Scatter plot, Bivariate plot, Q-Q plot, P-P plot |
| Grid | Grid slice, Histogram, Probability plot |
| Realizations, Variogram map | Grid slice |
| Experimental variogram, Variogram model | Variogram plot (the active model is overlaid along each curve direction) |
| Cross-validation | Cross-validation view (below) |

Dataset charts take their columns from the column roles (variable, X/Y); you can pick other columns. Grid histograms and probability plots drop missing values. In grid slices, missing cells are light pink.

Experimental variograms and models open in the Variogram Studio on double-click; use "Open chart view" for the chart page.

### Cross-validation view

A `CrossValidation` object (from the Krige dialog's **Cross-validate** or `gwb krige --xvalid`) opens in a read-only view:

- **Statistics**: n (estimated points of all validated points), ME, MSE, MSSE and r. They are recomputed from the object with the definitions of `native.krige3d`: error = estimate − true value; MSSE averages error² / variance over points with a positive variance (≈ 1 for a consistent model); r is the correlation of estimate and true value.
- **Table**, one row per validated point: dataset row (1-based), X, Y, Z (from the dataset the cross-validation was built from, by its X/Y/Z roles), true value, estimate, error, std. dev. = √variance, standardized error = error / std. dev. A dash marks a value that does not exist (point not estimated, zero variance). The variance follows the std-dev convention chosen in the Krige dialog ([kriging](kriging.md#standard-deviation-convention)).
- **Charts**: *Estimate vs true* (scatter plot) and *Error map* (location map of the points coloured by error).

If the dataset has been removed, the coordinate columns and the error map are left out. If it has changed since the run, the view says the object is stale and shows the current coordinates.
