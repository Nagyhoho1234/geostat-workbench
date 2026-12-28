# 3D view and charts

## 3D view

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

Double-click an object in the tree (or right-click → Open chart view) to open a chart page. Toolbox results open the same way. The charts are WinGslib's Qt Charts views fed from the project.

| Object | Charts |
|---|---|
| Dataset | Histogram, Probability plot, Location map, Scatter plot, Bivariate plot, Q-Q plot, P-P plot |
| Grid | Grid slice, Histogram, Probability plot |
| Realizations, Variogram map | Grid slice |
| Experimental variogram, Variogram model | Variogram plot (the active model is overlaid along each curve direction) |
| Cross-validation | Scatter plot (true value against estimate) |

Dataset charts take their columns from the column roles (variable, X/Y); you can pick other columns. Grid histograms and probability plots drop missing values. In grid slices, missing cells are light pink.

Experimental variograms and models open in the Variogram Studio on double-click; use "Open chart view" for the chart page.
