# GSLIB oracle fixtures (`tests/oracle`)

Reference outputs of the pinned GSLIB programs (`third_party/gslib`), built with Intel ifx 2025.3 on Windows (`/O2 /heap-arrays0 /libs:static /threads`, serial). They are the oracle for the Workbench's native code (docs/plan.md §9): declustering, transforms, variography, variogram models, kriging and simulation parity tests read them.

Generated only by WS2 with `tools/generate_gslib_oracle.py`. Do not edit by hand.

## Layout

| Path | Content |
|---|---|
| `v1/manifest.json` | Format `gw-gslib-oracle` v1: the embedded `gslib_build.json` (compiler, version, flags, source commit), the git tree hash of `third_party/gslib`, the OS, the determinism result, and one entry per case |
| `v1/<case>/<program>.par` | The parameter file, run as `echo <program>.par \| <program>` in a directory holding the inputs under bare names |
| `v1/<case>/<output>` | The outputs, LF line endings |
| `v1/<case>/summary.json` | Statistics for realization files (per realization, all values, E-type mean/variance per node) |
| `CMakeLists.txt` | The `oracle` and `gslib_live` tests |

A case entry lists `program`, `description`, `tags`, `stdin`, `par` (path, sha256), `inputs` (name in the run directory, `source`, path, sha256) and `outputs` (name, sha256, bytes, `stored`, path). Input sources: `data:<file>` is `tests/data/gslib/<file>`, `gslib:<path>` is `third_party/gslib/<path>`, `case:<id>/<file>` is the output of an earlier case. An output above 5 MiB is not stored (`stored: false`); its sha256 and size stay in the manifest and `summary.json` holds its statistics.

## Commands

```sh
python tools/generate_gslib_oracle.py check                       # offline check (ctest -L oracle)
python tools/generate_gslib_oracle.py live --bin <gslib bin dir>  # regenerate and compare (ctest -L gslib_live)
python tools/generate_gslib_oracle.py generate --bin <gslib bin dir>  # rewrite the fixtures (WS2 only)
python tools/generate_gslib_oracle.py make-inputs                 # rewrite tests/data/gslib (WS2 only)
```

`generate` runs every case twice in fresh directories and stops if any output differs. `live --print-precision` (the ctest form) accepts a difference of one unit in the last printed digit, and compares summaries to a relative 1e-4, so the same test is the Windows-ifx = Linux-ifx gate. `oracle_gslib_live` is skipped (exit code 77) when `GW_GSLIB_RUNTIME_DIR` is empty.

### Other Fortran compilers (gfortran on Linux and macOS)

`live` reads the compiler id from `<bin>/gslib_build.json`. When it differs from the compiler that made the fixtures (`gslib_build.compiler.id` in the manifest, IntelLLVM), the comparison uses cross-compiler tolerances instead of the last-digit rule: a printed value may differ by up to 1e-3 times the largest absolute value on the same oracle line (`CROSS_COMPILER_LINE_RTOL`), and summaries by a relative 1e-3 (`CROSS_COMPILER_SUMMARY_RTOL`). The programs compute in single precision (REAL*4), and gfortran and ifx round and contract float32 expressions differently, so long accumulations and simulation paths drift in the last printed digits. Measured on Ubuntu 24.04, gfortran 13.3 `-O2`, against the ifx fixtures (largest difference relative to the line maximum): about 24 outputs byte-identical; `sgsim_2d_10real` 6.3e-4, `sgsim_2d_1real` 1.4e-4, kb2d/kt3d up to 1.9e-4, the `sgsim_3d_100real` summary 1.0e-4, `postsim` variance 4e-5 (cancellation), `vmodel_all_types_nested` 7e-8 (7 printed digits on a power-model cancellation). A run with `-fcheck=all -finit-real=snan` and floating-point traps found no further problem. On macOS arm64 (gfortran 16.2 `-O2`) gfortran also contracts float32 expressions into fused multiply-adds: 29 outputs are byte-identical, the largest differences are `sgsim_2d_10real` 6.3e-4 (as on Linux), `sisim_median_5real` 3.4e-4, `sisim_full_sk` 2.1e-4 and `ik3d_full_sk` 1.1e-4; with `-ffp-contract=off` the sisim and ik3d differences return to the Linux values. The tolerance is unchanged (docs/dev/macos.md). The gfortran run found one real bug: `cokb3d` left `nsec` undefined for collocated cokriging (`icoloc=1`), so `cokb3d_coloc_mm1` came out as 2.7529 instead of 3.9630; both copies of `newcokb3d.f` now set `nsec = 0` (`c GW-ADAPT`), which does not change the ifx output.

## Results recorded by the fixtures

- **Determinism (Windows, ifx):** every case gave byte-identical outputs in two runs, and a third full regeneration (`live`) matched the committed fixtures.
- **gamv dip sign (`gamv_dipsign`):** positive dip points **up** (+z) along the azimuth. On data that are constant along (0, cos 30°, +sin 30°), azimuth 0 / dip +30 gives γ = 0 at every lag and dip −30 gives γ > 0. Recorded in `docs/conventions.md` §2.
- **Model ang2 sign (`vmodel_ang2_sign`):** with ang1 = 0, ang2 = +30 and a short vertical range, the long range is seen along azimuth 0 / dip +30 (γ reaches the sill at 40) and the short one along dip −30 (sill at about 6). So positive ang2 tilts the major axis up, as `docs/conventions.md` states for `Anisotropy3`.
- **Power model (legacy behaviour kept):** `gslib/cova3.f` evaluates a power structure as `cmax − cc·h^aa`, where `cmax` includes `c0` and the sills of the other structures. For h > 0 `vmodel`'s γ therefore omits the nugget and the other sills: `vmodel_power` (c0 0.2) gives γ(1) = 0.05, and `vmodel_all_types_nested` has negative γ. Converter parity tests must reproduce this, or skip power models with a nugget or other structures.
- **sgsim:** the first realization of `sgsim_3d_100real` equals `sgsim_3d_1real` (same seed), as both summaries show.
- `kt3d_3d_*` leave 139 of 4000 nodes unestimated (−999): with 2 data per octant and at least 4 data, nodes far from the drillholes have too few data. `postsim_prob` writes −999 where no realization lies above or below the threshold. Both are GSLIB behaviour.

## Cases (v1)

| Case | Program | What it covers | Outputs |
|---|---|---|---|
| `declus_2d` | declus | Cell declustering of cluster.dat, minimum declustered mean, 24 cell sizes 1-25, 5 offsets | `declus.sum`, `declus.out` |
| `declus_3d` | declus | 3D cell declustering of pts3d.dat, Z cell anisotropy 0.2, 20 cell sizes 5-50 | `declus.sum`, `declus.out` |
| `nscore_cluster` | nscore | Normal scores of cluster.dat primary, unweighted | `nscore.out`, `nscore.trn` |
| `nscore_cluster_wt` | nscore | Normal scores of cluster.dat primary with declustering weights (column 5) | `nscore.out`, `nscore.trn` |
| `backtr_linear` | backtr | Back-transform of gauss.dat with nscore_cluster_wt's table; linear tails, zmin 0, zmax 60 | `backtr.out` |
| `backtr_power` | backtr | Back-transform; power lower tail (w=2.5) and power upper tail (w=0.5) | `backtr.out` |
| `backtr_hyper` | backtr | Back-transform; linear lower tail and hyperbolic upper tail (w=1.5) | `backtr.out` |
| `gamv_2d` | gamv | cluster.dat: omni + 4 directions (22.5 tol, bandh 10), 10 variogram types incl. cross and indicator, 10 lags of 2.5 | `gamv.out` |
| `gamv_3d` | gamv | pts3d.dat: horizontal omni, azm 30/120, vertical, azm 30 dip +20 and -20, semivariogram and correlogram, 12 lags of 3 | `gamv.out` |
| `gamv_dipsign` | gamv | Dip sign convention: dipcheck.dat is constant along d+ = (0, cos30, +sin30) (z up) and varies across it. Direction 1 (azm 0, dip +30) must give gamma = 0, direction 2 (azm 0, dip -30) gamma > 0. | `gamv.out` |
| `varmap_2d_scattered` | varmap | Variogram map of cluster.dat (scattered), 10x10 lags of 2.5, semivariogram and cross semivariogram | `varmap.out` |
| `varmap_3d_grid` | varmap | Variogram map of the 20x20x5 grid in grid3d.dat (regular grid), 6x6x2 lags of one cell (5, 5, 4), standardized semivariogram | `varmap.out` |
| `vmodel_spherical` | vmodel | spherical (it=1), c0 0.2, cc 0.8, a_hmax 10, a_hmin 5, a_vert 2, azm 0; N, E, NE, vertical; 25 lags | `vmodel.var` |
| `vmodel_exponential` | vmodel | exponential (it=2), c0 0.2, cc 0.8, a_hmax 10, a_hmin 5, a_vert 2, azm 0; N, E, NE, vertical; 25 lags | `vmodel.var` |
| `vmodel_gaussian` | vmodel | gaussian (it=3), c0 0.2, cc 0.8, a_hmax 10, a_hmin 5, a_vert 2, azm 0; N, E, NE, vertical; 25 lags | `vmodel.var` |
| `vmodel_power` | vmodel | power (it=4), c0 0.2, cc 0.05, a_hmax 1.5; N, E, NE, vertical; 25 lags. Legacy cova3 behaviour: the power structure is evaluated as cmax - cc*h^aa with cmax including c0 and the other sills, so gamma(h > 0) omits them (with a nugget, or nested, gamma differs from c0 + sum) | `vmodel.var` |
| `vmodel_hole_effect` | vmodel | hole_effect (it=5), c0 0.2, cc 0.8, a_hmax 10, a_hmin 5, a_vert 2, azm 0; N, E, NE, vertical; 25 lags | `vmodel.var` |
| `vmodel_rot3d_nested` | vmodel | Nested 3D model, ang1 30, ang2 20, ang3 10, anis 0.5/0.2: c0 0.1 + sph(0.4, 20) + exp(0.3, 40) + gau(0.2, 30); 6 directions incl. dip +/-20; 40 lags | `vmodel.var` |
| `vmodel_ang2_sign` | vmodel | Model dip sign: one spherical structure, ang1 0, ang2 +30, a_hmax 40, a_hmin 40, a_vert 4. Directions azm 0 dip +30 and azm 0 dip -30 show which one is the long (major) axis. | `vmodel.var` |
| `vmodel_all_types_nested` | vmodel | All five GSLIB types nested in one isotropic model (sph, exp, gau, power, hole effect); N; 30 lags of 1. Legacy cova3 behaviour: the power structure is evaluated as cmax - cc*h^aa with cmax including c0 and the other sills, so gamma(h > 0) omits them (with a nugget, or nested, gamma differs from c0 + sum) | `vmodel.var` |
| `kb2d_ok` | kb2d | cluster.dat, 25x25 grid of 2.0; OK, isotropic spherical, point kriging | `kb2d.out` |
| `kb2d_sk_aniso` | kb2d | cluster.dat, 25x25 grid of 2.0; SK (mean 4.35), exponential azm 30, a 20/8 | `kb2d.out` |
| `kb2d_ok_block` | kb2d | cluster.dat, 25x25 grid of 2.0; OK block kriging, 4x4 discretization | `kb2d.out` |
| `kt3d_2d_ok` | kt3d | cluster.dat 2D, 25x25 grid of 2.0, OK, isotropic spherical | `kt3d.out` |
| `kt3d_2d_sk_aniso` | kt3d | cluster.dat 2D, SK (mean 4.35), exponential azm 30, a 20/8, matching search ellipse | `kt3d.out` |
| `kt3d_2d_ok_block` | kt3d | cluster.dat 2D, OK block kriging, 4x4x1 discretization | `kt3d.out` |
| `kt3d_2d_xval` | kt3d | cluster.dat 2D, OK cross validation (option 1) | `kt3d.out` |
| `kt3d_3d_ok_rot` | kt3d | pts3d.dat, 20x20x10 grid; OK; rotated anisotropic model (ang 30/20/10, anis 0.5/0.2, sph+exp), octant search (2 per octant), search ellipsoid = model | `kt3d.out` |
| `kt3d_3d_sk_rot` | kt3d | pts3d.dat, 20x20x10 grid; SK (mean 10); rotated anisotropic model (ang 30/20/10, anis 0.5/0.2, sph+exp), octant search (2 per octant), search ellipsoid = model | `kt3d.out` |
| `kt3d_3d_ok_block` | kt3d | pts3d.dat, 20x20x10 grid; OK block kriging 3x3x3; rotated anisotropic model (ang 30/20/10, anis 0.5/0.2, sph+exp), octant search (2 per octant), search ellipsoid = model | `kt3d.out` |
| `kt3d_2d_ked` | kt3d | ked2d.dat 2D, 25x25 grid of 2.0; external drift (ktype 3), drift2d.dat column 1 as extfl (needs the GW-ADAPT kt3d.f) | `kt3d.out` |
| `kt3d_2d_ked_lin` | kt3d | as `kt3d_2d_ked` plus the linear trend x, y (idrif 1 1) | `kt3d.out` |
| `kt3d_2d_lvm` | kt3d | SK with a locally varying mean (ktype 2), mean column 5 at the data, drift2d.dat column 2 at the nodes | `kt3d.out` |
| `kt3d_2d_ked_xval` | kt3d | external drift cross validation (option 1), drift column 4 at the data | `kt3d.out` |
| `cokb3d_lmc_ok` | cokb3d | cluster.dat primary + secondary (all at data points), full cokriging, OK (standardized), LMC sph 15; 50x50 grid | `cokb3d.out` |
| `cokb3d_lmc_oktrad` | cokb3d | As cokb3d_lmc_ok with traditional OK constraints (ktype 2) | `cokb3d.out` |
| `cokb3d_coloc_mm1` | cokb3d | Colocated SK with Markov model 1 (rho 0.6), secondary = true.dat column 2 on the 50x50 grid | `cokb3d.out` |
| `ik3d_full_sk` | ik3d | cluster.dat, 5 thresholds, full IK, SK with declustered global cdf; 25x25 grid | `ik3d.out` |
| `ik3d_median_ok` | ik3d | cluster.dat, 5 thresholds, median IK (threshold 3), OK, anisotropic exp azm 45 | `ik3d.out` |
| `sgsim_2d_1real` | sgsim | cluster.dat with declustering weights, normal-score transform, SK, 50x50 grid of 1.0, 1 realization, seed 69069 | `sgsim.out`, `sgsim.trn` |
| `sgsim_2d_10real` | sgsim | As sgsim_2d_1real on a 25x25 grid of 2.0, 10 realizations, seed 112063 (input of the postsim cases) | `sgsim.out`, `sgsim.trn` |
| `sgsim_3d_1real` | sgsim | pts3d.dat, transform (tails: linear to 0 and 25), SK, 30x30x6 grid over 100x100x40, rotated model (30/20/10, anis 0.5/0.2), search ellipsoid = model; 1 realization | `sgsim.out`, `sgsim.trn` |
| `sgsim_3d_100real` | sgsim | pts3d.dat, transform (tails: linear to 0 and 25), SK, 30x30x6 grid over 100x100x40, rotated model (30/20/10, anis 0.5/0.2), search ellipsoid = model; 100 realizations (stored as summary statistics; first realization equals sgsim_3d_1real) | `sgsim.out` (summary only), `sgsim.trn` |
| `sisim_full_sk` | sisim | cluster.dat, 5 thresholds, full IK, SK, tabulated tails from cluster.dat with weights; 50x50; 1 realization | `sisim.out` |
| `sisim_median_5real` | sisim | As sisim_full_sk with median IK (cutoff 2.5) and 5 realizations, seed 112063 | `sisim.out` |
| `postsim_etype` | postsim | sgsim_2d_10real realizations, option 1: E-type mean and conditional variance | `postsim.out` |
| `postsim_prob` | postsim | sgsim_2d_10real realizations, option 2: probability and mean above/below threshold 2.5 | `postsim.out` |
| `postsim_quantile` | postsim | sgsim_2d_10real realizations, option 3: z-value of the 0.9 quantile | `postsim.out` |
| `postsim_interval` | postsim | sgsim_2d_10real realizations, option 4: symmetric 80% probability interval | `postsim.out` |
| `lusim_2d` | lusim | Normal scores of cluster.dat (nscore_cluster_wt output, column 6), 10x10 grid of 5.0, 5 realizations | `lusim.out` |
