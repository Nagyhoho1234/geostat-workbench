# Simulation

**Analysis → Simulate…**, or right-click a dataset, variogram model, grid definition, indicator model set or transform table → Simulate….

## The Simulate dialog

![Simulate dialog, native SGSIM](images/simulate-dialog.png)

| Control | Meaning |
|---|---|
| Dataset, Variable, Declustering weights | Conditioning data. The weights are used for the normal-score table SGSIM builds itself and for SISIM's global cdf |
| Variogram model (SGSIM) | Model of the normal scores |
| Indicator models (SISIM) | An indicator model set (one model per cutoff) |
| Normal-score table (SGSIM) | A transform table, or "(none: built from the data)" |
| Grid | A grid definition object |
| Method | The simulators of the service registry: Native sequential Gaussian (`native.sgsim`), Native sequential indicator (`native.sisim`), GSLIB sgsim (`gslib.sgsim`), GSLIB sisim (`gslib.sisim`) |
| Kriging type | Simple (default) or Ordinary |
| Simple kriging mean (raw data) | SK mean |
| Realizations | Default 10 |
| Seed | 0 = the project's seed mode: its fixed seed when one is set, else the next seed of the sequence (odd, distinct per run, recorded) |
| Search radii | 0 ("model") = practical ranges of the longest bounded structure (SISIM: over every indicator model), with its angles; every engine |
| Data (min, max), simulated nodes (max), per octant | Default max data 16, max previously simulated nodes 12 |
| Multiple-grid levels | "off" or the number of coarser grid levels visited first |
| Assign data to grid nodes | The closest datum takes a node; others are dropped (run note) |
| Back-transform normal scores (SGSIM) | Off: the output stays in normal-score units |
| Categorical variable (SISIM) | Cutoffs are category codes; pdf instead of cdf |
| Sill policy (SGSIM) | Require a total sill of 1 (default), Rescale to 1, or As is. A **project setting**, applied identically by `native.sgsim`, `gslib.sgsim` and the sgsim Toolbox form |
| Fold the error nugget | Off (default): a model with an error nugget is refused by both engines; on: simulated as part of the nugget effect (note). A project setting |

The run happens in the background. The realizations are written to `<runs>/<run id>/realizations.gwgrid` and moved into `grids/` when the project is saved. The new **Realizations** object depends on the data, grid, model and transform. The run record stores all parameters, the seed and the simulator's notes. While it runs, the realizations are written to a staging folder (`<runs>/.staging/`); only a run that succeeds is recorded and gets its `<runs>/<run id>/` folder. A cancelled or failed simulation leaves no run record and no files: the reason is shown in the dialog's status line (and printed by `gwb simulate`).

The native simulators need a grid definition object (**Data → New grid definition…**). Native SISIM also needs an indicator model set (**Data → Indicator models…**: cutoffs, one model per cutoff or median IK). See [Data menu](data.md).

### Normal scores in SGSIM

- A transform table of the simulated variable: the data are transformed with it and the output back-transformed with its tails.
- A table of another variable: the chosen variable is taken to be normal scores already; the table is used only for the back-transform (run note).
- No table and Back-transform on: SGSIM builds a table from the data (with the declustering weights) and notes it.
- No table and Back-transform off: the data are simulated as given.

Nodes that hold a datum output the original datum value.

## Native or GSLIB

| | `native.sgsim` / `native.sisim` | GSLIB sgsim / sisim (and lusim, sasim, dssim, …) |
|---|---|---|
| Results | Statistically equivalent to GSLIB, not identical (different random numbers) | Exact legacy results |
| Random numbers | xoshiro256** per realization, seeded from (seed, realization index); the output depends on the seed only, not on the thread count | GSLIB's ACORN |
| Threads | Whole realizations in parallel | Serial |
| Previously simulated nodes | Template of grid offsets in the search ellipsoid ordered by the search metric (capped at 100 000 offsets, run note) | Covariance-ordered table |
| Not supported | SGSIM: unbounded models, kriging types other than SK/OK (LVM, external drift, collocated cosimulation); block discretization ignored | — |
| Error nugget | Simulated as part of the nugget (note) | Refused unless folded into `c0` |
| SISIM order relations | Clip to [0, 1] and average upward/downward corrections (continuous); clip and renormalize (categorical) | GSLIB's |

**GSLIB sgsim** and **GSLIB sisim** (`gslib.sgsim`, `gslib.sisim`) are simulator services like the native ones (fix round B): the dialog and `gwb simulate` build one request and only the engine differs. The services map the request to the program (`nsim`, `seed`, search radii and angles, `ndmin`/`ndmax`/`nodmax`/`noct`, `sstrat`, `mults`/`nmult`, `ktype`, tails and `zmin`/`zmax`, sisim `ivtype`) and refuse or note what the program cannot do (a normal-score table without back-transform for sgsim, tabulated tails for sisim, sisim's `min_data`, the SK mean when sgsim simulates normal scores). The notes are shown at the end of the status line and kept in the run record with the `.par` text and the program values (`parameters.gslib`). The result is a realization stack, as for the native simulators; re-run repeats it through the service.

The other GSLIB simulators (sgsim_fc, sisim_gs, sisim_lm, lusim, sasim, dssim, ellipsim, iksim, …) are run directly from the Toolbox.

Parity: the native simulators are checked against GSLIB ensembles at statistical bounds (`tests/parity/sim`).

## Postsim

**Analysis → Postsim…**, or right-click a realization stack → Postsim…. This is the native postsim (`estim::postsim`); the result is a grid that depends on the stack.

| Output | Bands | Parameter |
|---|---|---|
| E-type mean and variance | `etype`, `variance` | — |
| Probability above a cutoff, conditional means | `prob_above` (z > cutoff), `mean_above`, `mean_below` (z ≤ cutoff), `variance` | cutoff |
| Quantile | `quantile`, `variance` | cdf value |
| Probability interval | `lower`, `upper`, `variance` | probability |

The variance is the population variance. The local cdf uses (i + 0.5)/n with linear interpolation, clamped to the extreme values; this matches GSLIB postsim on its four oracle cases. An empty conditional set gives a missing value (GSLIB writes −999).

### GSLIB postsim and postsim2

In the Toolbox (and `gwb gslib run postsim`) the realizations file comes from a realization stack: the newest stack in the project, the one picked under **Input GridStack** in the Toolbox, or `--stack NAME|ID` in `gwb`. The stack is written into the run directory as a GSLIB realizations file (missing → −999), and `nx`, `ny`, `nz` and `nsim` are filled from it (linked fields, like the grid fields of other programs). Pin `datafl` to use a file of your own; then nothing is taken from the stack.

The output file is imported as a grid on the stack's grid definition, with −999 read as missing. The bands get the native names:

| `iout` | `postsim` bands | `postsim2` bands |
|---|---|---|
| 1 E-type | `etype`, `variance` | `etype` |
| 2 probability above `outpar` | `prob_above`, `mean_above`, `mean_below`, `variance` | `prob_above`, `mean_above`, `mean_below` |
| 3 quantile at cdf `outpar` | `quantile`, `variance` | `quantile` |
| 4 interval of probability `outpar` | `lower`, `upper`, `variance` | `lower`, `upper` |
| 5 conditional variance | `etype`, `variance` | `variance` |

GSLIB counts z ≥ cutoff in `prob_above` (the native postsim counts z > cutoff); the run notes say so. GSLIB writes values with 4 decimals for options 2–4. When neither a stack nor a grid definition of the same size gives the geometry, the grid has unit cells starting at 0.5 and a run note says so.

## Reproduction checks

Right-click a realization stack → **Check reproduction…** (or Analysis → Check reproduction…). The page has:

| Control | Meaning |
|---|---|
| Realization stack | The realizations to check |
| Realizations (first N) | "all" or the first N |
| Realization list | e.g. `1-10, 15` (1-based; overrides the count) |
| Dataset, Variable, Declustering weights | The data the realizations should reproduce |
| Data variogram | An experimental variogram of the data, or "compute along the grid axes" |
| Lags (computed variogram) | Default 10 |
| Model | The variogram model to compare with |
| Check reproduction | Runs the check in the background |

For each realization the gridded variogram (`native.gridded`, grid axes and diagonals) is computed along the nearest grid step of each data curve. The page shows:

- **Variogram reproduction:** the data variogram, the model, and the realization P05/P50/P95 envelope per direction.
- **Histogram reproduction:** the cumulative distribution of the data (declustered when weights are chosen) against the realization quantiles.
- A summary table: per curve, the share of data points inside P05–P95, the mean |P50 − data| relative to the sill, the RMS of P50 − model relative to the model sill; for the histogram, the share of data quantiles inside P05–P95 and the largest deviation of the median over the 0.05–0.95 levels.

The check is saved as a **Reproduction check** object (with the list of realizations used); double-click it in the tree to reopen it. It goes stale when the stack or the model changes.
