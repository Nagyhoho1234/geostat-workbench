# Variogram Studio

The Variogram Studio is the first central page. It reworks VarioWin's tabs on the project: everything it computes or edits is a project object, and every edit is one undo step.

The bar at the top selects:

- **Dataset**, **Variable** and **Weights** (a declustering weight set of the dataset, or "(none)"). These set the project's active selection, so GSLIB forms follow them.
- **Azimuths**: the angle convention shown in the Studio. Unchecked (default): VarioWin, degrees counter-clockwise from east. Checked: GSLIB azimuth, degrees clockwise from north, which is the convention stored in the project. The setting only changes the display; [conventions.md §2](../conventions.md#2-angles) gives the conversion.

The Studio runs its computations on the UI thread with a wait cursor, as VarioWin did. Large 3D datasets block the window while they compute.

## Variogram tab: experimental variograms

| Control | Meaning |
|---|---|
| Experimental variogram | Choose an existing experimental variogram to show, or create a new one |
| Engine | The registered experimental engines (below) |
| Lag spacing, Number of lags, Lag tolerance | GSLIB `xlag`, `nlag`, `xltol` |
| Direction / Azimuth, Angular tolerance, Dip | One direction. Angular tolerance 90 = omnidirectional. Dip is positive upward |
| Add Direction, Remove Selected, Directions | The direction list |
| Measure | Variogram, Std. Variogram (standardized sill), Correlogram, Covariance, Madogram |
| Compute | Computes and adds (or replaces) an `ExperimentalVariogram` object |

Engines (from `gwb services`):

| Id | Engine | Notes |
|---|---|---|
| `vw.directional` | VarioWin directional engine, `gamv` semantics | GUI default (Tools → Settings). 2D and 3D, weights |
| `gs.polar_grid` | Gridding Studio polar grid | 2D only, no weights; fixed lag bins, lag tolerance ignored |
| `native.gridded` | Gridded variogram along grid axes and diagonals | For data on a regular lattice; no weights or cross variograms |
| `gslib.gamv` | GSLIB `gamv` run in the background | One variable, no weights, no indicator (schema limitation) |

Pair counts are the number of distinct pairs for every engine. GSLIB `gamv` counts each omnidirectional pair twice; the importer halves those counts.

GSLIB `gamv` results run from the Toolbox also appear in the list and can be shown and fitted like native ones.

## Model tab: variogram models and fitting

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
| Export to GSLIB… | Writes the model as a GSLIB variogram block to a text file |

Ranges in the table are **practical ranges**: 3·A for exponential, √3·A for Gaussian, A for spherical and other compact types, and the length parameter A for unbounded types (power, linear). Minor and vertical ranges are absolute values; editing the major range keeps them. The project stores A, not the practical range ([conventions.md §3.1](../conventions.md#31-lengths-follow-gridding-studio)).

Structure types: the unified model has 13 types. Not every type converts to GSLIB or VarioWin; a GSLIB form shows a refusal when the model cannot be written exactly ([conventions.md §3.5](../conventions.md#35-refusals)).

Model edits take effect on finished entry (keyboard tracking is off). Each edit raises the model's revision, so every open GSLIB form bound to the model re-binds, and results built from the old revision become stale.

## Variogram Map tab

| Control | Meaning |
|---|---|
| Variogram map | Choose a map or create a new one |
| Lag spacing, Number of lags | Lag cell size and cells per half axis |
| Angular sectors | Number of polar sectors over 180° |
| Compute | Computes the map with `gs.polar_grid.map` and adds a `VariogramMap` object |

The map is built from polar-grid sector variograms rasterized on half-lag cells. It is 2D. GSLIB `varmap` (from the Toolbox) gives a map from the points directly, also in 3D.

## Limits

- No dialog for native declustering or normal scores: use GSLIB `declus` and `nscore` in the Toolbox.
- Indicator model sets and coregionalization models cannot be created or edited in the Studio.
- `vw.lm` in 2D fits the angle even with Fix angles set (a note is added to the fit).
