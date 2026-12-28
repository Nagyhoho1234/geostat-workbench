# Variogram Studio

The Variogram Studio is the first central page. It reworks VarioWin's tabs on the project: everything it computes or edits is a project object, and every edit is one undo step.

The bar at the top selects:

- **Dataset**, **Variable** and **Weights** (a declustering weight set of the dataset, or "(none)"). These set the project's active selection, so GSLIB forms follow them.
- **Azimuths**: the angle convention shown in the Studio. Unchecked (default): VarioWin, degrees counter-clockwise from east. Checked: GSLIB azimuth, degrees clockwise from north, which is the convention stored in the project. The setting only changes the display; [conventions.md §2](../conventions.md#2-angles) gives the conversion.

Computations (Compute, Auto-fit) run in the background, one at a time. While one runs, the top bar shows a progress bar and **Cancel**, and the Compute and Auto-fit buttons are disabled; the window stays usable. Cancel stops the engine; an engine that cannot stop early finishes, and its result is thrown away. Nothing is added to the project after Cancel. Opening or creating another project cancels a running computation. The finished result is one undo step.

## Variogram tab: experimental variograms

![Variogram tab with an omnidirectional variogram of cluster.dat](images/main-window.png)

| Control | Meaning |
|---|---|
| Experimental variogram | Choose an existing experimental variogram to show, or create a new one |
| Engine | The registered experimental engines (below) |
| Lag spacing, Number of lags, Lag tolerance | GSLIB `xlag`, `nlag`, `xltol` |
| Direction / Azimuth, Angular tolerance, Dip | One direction. Angular tolerance 90 = omnidirectional. Dip is positive upward |
| Add Direction, Remove Selected, Directions | The direction list |
| Measure | Variogram, Std. Variogram (standardized sill), Correlogram, Covariance, Madogram, Indicator |
| Indicator cutoff | For the Indicator measure: values at or below the cutoff are coded 1, others 0 (the cdf convention of `ik3d`/`sisim`; `gamv` codes the complement, which gives the same semivariogram except for values equal to the cutoff) |
| Standardize sill | GSLIB `isill`: the (indicator) semivariogram is divided by the variance of the data |
| Horizontal / Vertical bandwidth | GSLIB `bandwh` / `bandwd` of every direction; "none" = no limit. The vertical bandwidth applies to 3D data only |
| Compute | Computes and adds (or replaces) an `ExperimentalVariogram` object. The selected object is replaced only when the same engine computed it in the Studio from the same dataset, variable and weight set; otherwise a new object is added |

Choosing an object selects the engine that computed it. An engine that does not use declustering weights (for example `gs.polar_grid`, `gslib.gamv`) computes without the chosen weight set and says so in the status line and the run notes. The status line also shows the engine's notes (for example the fixed lag bins of `gs.polar_grid`). The cutoff, sill standardization and bandwidths are recorded in the run and restored when the object is chosen; a re-run uses them. `gs.polar_grid` refuses a bandwidth, sill standardization and the Indicator measure; `native.gridded` notes that bandwidths are not used (lattice steps lie on the direction). An engine whose program is not installed is listed but cannot be chosen.

Engines (from `gwb services`):

| Id | Engine | Notes |
|---|---|---|
| `vw.directional` | VarioWin directional engine, `gamv` semantics | GUI default (Tools → Settings). 2D and 3D, weights |
| `gs.polar_grid` | Gridding Studio polar grid | 2D only, no weights; fixed lag bins, lag tolerance ignored |
| `native.gridded` | Gridded variogram along grid axes and diagonals | For data on a regular lattice; no weights or cross variograms |
| `gslib.gamv` | GSLIB `gamv` run in the background | No weights. Indicator as `ivtype 9` (continuous cutoff) |

Pair counts are the number of distinct pairs for every engine. GSLIB `gamv` counts each omnidirectional pair twice; the importer halves those counts.

GSLIB `gamv` results run from the Toolbox also appear in the list and can be shown and fitted like native ones.

## Model tab: variogram models and fitting

![Model tab: the sample project's model (sills scaled to the variogram) over the experimental variogram](images/studio-model.png)

| Control | Meaning |
|---|---|
| Model | Choose a model or create a new one |
| Fit to | The experimental variogram the model is drawn against and fitted to |
| Nugget | Micro-scale nugget (GSLIB `c0`, VarioWin nugget). Kriging stays exact at data points |
| Error nugget | Measurement-error variance. Kriging smooths at data points. GSLIB and VarioWin have no equivalent: GSLIB forms refuse a model with an error nugget unless you fold it into `c0` |
| Structure table | Type, Sill, Range, Power, Minor Range, Angle/Azimuth, Vert. Range, Dip, … per structure |
| Add Structure, Remove Selected | Edit the structure list |
| Fitter | `gs.powell` (default, bounded Powell) or `vw.lm` (VarioWin Levenberg–Marquardt) |
| Weights | Fit weighting: Equal, Pairs, Pairs / distance, Cressie |
| Max lag (0 = all), Fix nugget, Fix angles | Fit options |
| Auto-fit | Fits the model to the chosen experimental variogram and replaces it (one undo step). The model then depends on that experimental variogram |
| Fit Score table | Per direction, lower is better |
| 3D model | The model's vertical part (Vert. Range, Dip, Plunge columns). New models follow the dataset; unchecked = a 2D model |
| Accept model | Shown with the stale note when the experimental variogram changed after the fit: keeps the model as it is (one undo step) without changing it, so results built from the model stay up to date |
| Export for external GSLIB… | Writes the model as a GSLIB variogram block to a text file, for GSLIB programs run outside the Workbench. Not needed inside: the GSLIB forms and the Krige / Simulate dialogs use the model directly |

Ranges in the table are **practical ranges**: 3·A for exponential, √3·A for Gaussian, A for spherical and other compact types, and the length parameter A for unbounded types (power, linear). Minor and vertical ranges are absolute values; editing the major range keeps them. The project stores A, not the practical range ([conventions.md §3.1](../conventions.md#31-lengths-follow-gridding-studio)).

Structure types: the unified model has 13 types. Not every type converts to GSLIB or VarioWin; a GSLIB form shows a refusal when the model cannot be written exactly ([conventions.md §3.5](../conventions.md#35-refusals)).

Model edits take effect on finished entry (keyboard tracking is off). Each edit raises the model's revision, so every open GSLIB form bound to the model re-binds, and results built from the old revision become stale.

## Variogram Map tab

![Variogram Map tab](images/studio-map.png)

| Control | Meaning |
|---|---|
| Variogram map | Choose a map or create a new one |
| Engine | `gs.polar_grid.map` (default) or `gslib.varmap` |
| Lag spacing, Number of lags | Lag cell size and cells per half axis |
| Angular sectors (polar grid) | Number of polar sectors over 180° |
| Compute | Computes the map and adds a `VariogramMap` object (or replaces the selected map when the same engine made it from the same inputs) |

`gs.polar_grid.map` builds the map from polar-grid sector variograms rasterized on half-lag cells. It is 2D; a cell's pair count is the count of its sector and lag bin, repeated over the bin's cells. `gslib.varmap` runs GSLIB `varmap` on the points: cells of one lag, and a cell's pair count is the pairs whose separation falls in that cell. Neither uses weights: with a weight set chosen, the map is computed without it (noted).

## Coregionalization tab: cross variograms and the LMC

- **Cross variogram:** head and tail columns of the Studio's dataset, engine `vw.directional` or `gslib.gamv` (cross semivariogram, gamv `ivtype 2`), lag and number of lags (omnidirectional; the Studio's weight set applies). Head = tail gives a direct variogram. The result is an experimental variogram, recorded like `gwb vario`.
- **LMC fit:** tick the variables and the experimental variograms that hold their direct and cross curves, give the basic structures (**Use its structures** copies them from a fitted direct model; type, range, azimuth, anisotropy ratio can be typed) and whether a nugget matrix is fitted. **Fit LMC (Goulard–Voltz)** adds a coregionalization model (every coefficient matrix positive semi-definite), makes it active and records the run (`native.lmc_fit`); it depends on the experimental variograms.
- **Coefficients:** the nugget and structure sill matrices of the chosen model, editable. The verdict under the table says whether the edited model is a valid LMC (every matrix PSD); **Save sills** stores it as one undo step and is refused while it is not valid.

## Limits

- No dialog for native declustering or normal scores: use GSLIB `declus` and `nscore` in the Toolbox.
- Indicator model sets and coregionalization models cannot be created or edited in the Studio.
- `vw.lm` in 2D fits the angle even with Fix angles set (a note is added to the fit).
