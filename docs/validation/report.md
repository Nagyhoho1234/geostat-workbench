# Validation report (wave 4, M6)

> Written at M6 and updated at m7 (block rule). The final parity status at `m11.1`, after the Surfer options of D48, is in [README.md](README.md); rows below marked *(m11)* were updated.

Plan §8.3 (wave 4), §9 (testing and validation), §10.3 (Surfer-compatible std-dev).
Branch `w4/validation`, based on tag `i3`. Date 2026-12-28.

| Reference | Version / source |
|---|---|
| Surfer | 30.01.218, COM, driven only through `C:\gridding\surfer-compare` (`surfer_compare.py`), one instance, under the lock `surfer.lock` (`tools/validation/run_surfer_locked.py`) |
| Gridding Studio | `gridding-cli` 0.1.0 (`C:\gridding\build-ci`) and the harness wrapper `tools/gs_krige.exe` (std-dev, nested models, blocks) |
| Workbench | this branch, preset `msvc-local`: `gs.kriging2d` and `native.krige3d` through `tests/parity/surfer/gw_surfer_driver` (default `KrigeParams`, i.e. the Surfer std-dev convention), plus the copied `gs_gridding` RBF / minimum curvature / natural neighbour, which the Workbench ships but does not expose as services yet |
| GSLIB | `kt3d` from `C:\gw\build\i1-gslib\bin` (ifx build of `third_party/gslib`) |

Per-case numbers: [`three_way.md`](three_way.md) (table) and `three_way.json` (all statistics).
Bugs and upstream differences: [`findings.md`](findings.md). Reproduce with the commands in
`tools/validation/README.md`.

## 1. Cases and how they were run

- 48 kriging cases from the harness's first slice (results stored in `C:\gridding\surfer-compare\results`, 2026-12-27):
  point kriging with nugget splits E / M / EM / N0 (error only, micro only, half each, none) on
  tri3, tri3ulp, line3eps, lattice12 (spherical, exponential, linear) and Diablo 3×3 and 11×11; linear
  drift; nested model; 8-nearest search; 4 block cases. Plus 8 smoke cases for the other methods.
- 4 block cases run in Surfer in the decision round (`tools/validation/surfer_cases/dec_block.json`,
  results in `C:\gw\build\dec-bk\surfer-runs`, one Surfer run under the lock) to confirm V-F8.
- 17 new cases run in Surfer by this stream (`tools/validation/surfer_cases/`, results in
  `C:\gw\build\wsv\surfer-runs`):
  - anisotropy: 8 cases, ratio 1.5–3, angles 30°/75°/120°/150°, spherical / exponential / gaussian / nested, lattice12 and Diablo;
  - search: radius 1500 with min 2; ellipse 2000 × 1000 at 30° with 3–6 data; 8 sectors with 1 datum each;
  - quadratic drift, gaussian, power;
  - minimum curvature converged on 11×11, 41×41 and on a 22×18 grid that covers all data.
- Surfer ran 4 times (aniso + search; min curvature twice more after "did not converge" at 41×41,
  then once more for the grid that covers all data). Each time: lock taken, Surfer quit by the
  harness, lock removed, no Surfer.exe left. No run failed for automation reasons, so no stored
  result had to stand in for a live run.
- kt3d is the fourth reference where it can express the case: no quadratic drift, no sector
  search, no Surfer-only model types. An error nugget has no kt3d equivalent; it changes only the
  on-data nodes, so for E/EM cases kt3d runs with c0 = e + m and is compared off the data.
  kt3d prints 3 decimals, so 5e-4 is its agreement floor.

Tolerance class "Tight" (`surfer-compare/PLAN.md`): max |Δ| ≤ 1e-6 × data z-range. Surfer's own
value grids carry noise of about 1e-9 relative (two Surfer runs of one model differ by that much).

## 2. Results per method

Max |Δ| relative to the data z-range, over all nodes defined in both grids (worst case of the group;
absolute values in `three_way.md`). "sd" = standard deviation; Workbench sd with the default
`variance_includes_error_nugget = true`.

| Method / group | Cases | WB gs.kriging2d − Surfer | WB native.krige3d − Surfer | WB gs.kriging2d − GS | sd WB − Surfer | sd GS − Surfer (raw) | kt3d − Surfer | Verdict |
|---|---|---|---|---|---|---|---|---|
| Point kriging, nugget splits | 32 | 1.5e-9 | 1.5e-9 (30 cases); 0.30 at near-data nodes of tri3ulp M/EM | 0 | 6e-9 | up to 0.17 (E cases) | 5e-4 floor; 0.31 (line3eps), 0.07 (linear + nugget) | PASS (convention, V-F2, V-F7) |
| Linear / quadratic drift | 5 | 9.6e-15 | 8.4e-15 | 0 | 1.5e-10 | 0.08 (E) | 8.4e-5 | PASS |
| Nested model | 4 | 3.7e-14 | 3.6e-14 | 0 | 3.3e-9 | 0.08 (E) | 7.7e-5 | PASS |
| Anisotropy (new) | 8 | 1.1e-9 | 1.1e-9 | 0 | 3.3e-9 | 0.08 (E) | 8.5e-5 | PASS: angle CCW from +X → azimuth 90° − θ, ratio → anis1 = 1/ratio verified |
| Model types: gaussian, power (new) | 2 | 3.3e-9 | 3.3e-9 | 0 | 1.2e-8 | 0.09 (E) | 0.056 (power + nugget, V-F7) | PASS |
| Search: 8 nearest, radius 1500, ellipse | 6 | 1.6e-10 | 1.6e-10 | 0 (ellipse: GS CLI cannot express it) | 1.4e-13 abs | – | 6.7e-7 | PASS: ellipse radii / angle verified |
| Search: 8 sectors × 1 | 1 | 0.042 (8 of 121 nodes) | 0.12 | – | 1.4e-3 | – | n/a | open tie (V-F3), convention (V-F6) |
| Block kriging | 4 + 4 (decision round) | 2.7e-10 with `block_rule = Surfer` (default Gauss–Legendre: 0.027, 0.08–0.16 abs) | 0.031 (kt3d discretisation) | 0 (default rule) | 6e-8 abs, Surfer rule | 7.7e-3 | 0.031 | PASS with the Surfer rule; explained (§3.1, V-F8) |
| Minimum curvature (converged) | 3 + smoke | 0.46 (window), 0.044 (grid covering the data) | – | 2e-6 rel (tolerance) | – | – | – | open (V-F5) |
| RBF multiquadric, R² matched | 1 | 0.044 | – | 0.032 (GS ran with automatic R²) | – | – | – | explained: Surfer adds a constant (V-F4) |
| Natural neighbour | 1 | 4.7e-10 where both defined; 2 nodes blank in Surfer only | – | 0 | – | – | – | open, low impact (§3.4) |
| IDW, nearest, triangulation, polynomial (GS only, smoke) | 5 | – | – | – | – | – | – | GS − Surfer ≤ 5.1e-10 rel (harness) |

**Standard deviation convention (§10.3).** With the default `variance_includes_error_nugget = true`,
both Workbench engines reproduce Surfer's std-dev grids at every point-kriging node, on and off the
data (worst 6e-9 of the z-range, 3.5e-8 absolute, at a node where the variance is 0 and Surfer
writes the root of its round-off). Gridding Studio's raw grids differ by
sqrt(σ² + e) − σ (up to 20.5 on Diablo, e = 2000). With `false`, the Workbench returns
Gridding Studio's noise-free value, and sqrt(σ² + e) reproduces Surfer. Both directions are
checked by `test_parity_surfer`.

**Workbench vs Gridding Studio (plan §9.3, regression oracle).** gs.kriging2d is **bit-identical** to
Gridding Studio's value grids in all 60 kriging cases that the CLI or `gs_krige` can express
(max |Δ| = 0; the ellipse and 8-sector searches are beyond both tools). The copied minimum curvature, RBF and natural neighbour are bit-identical too when
run with the CLI's parameters (natural neighbour 0; minimum curvature differs only by the tighter
tolerance used here). One defect does not show on these grids: V-F1, where the node coordinates
move by 1 ulp for some grid limits.

**native.krige3d vs gs.kriging2d.** Equal to ≤ 1e-14 wherever both use the same neighbourhood. There
are two convention differences, now documented: zero lag within 1e-10 × data extent (V-F2), and GSLIB
octants instead of sectors (V-F6).

## 3. Differences: convention or open

| Difference | Size | Class | Where documented |
|---|---|---|---|
| Std-dev includes the error nugget (Surfer) / excludes it (GS) | sqrt(σ²+e) − σ | **convention**, Workbench default = Surfer | conventions.md §3.4, plan §10.3, `surfer-nugget-verification.md` |
| Zero lag = bit-identical (Surfer, GS, gs.kriging2d) vs ≤ 1e-10 × extent (native.krige3d) vs h < 1e-5 (kt3d) | 0.3 rel at near-data nodes with a nugget | **convention** (native: E-V-4; kt3d: GSLIB) | findings V-F2, V-F7 |
| kt3d power/linear model with a nugget drops the nugget | 0.07 rel | **upstream GSLIB defect**, known (E14) | findings V-F7 |
| 8 sectors: Surfer sectors vs GSLIB octants (native) | 0.12 rel | **convention** (E-V-5) | findings V-F6 |
| Datum exactly on a sector boundary | 0.042 rel at 8/121 nodes | **numerical tie**, neither program defines it | findings V-F3 |
| Block kriging values | 0.107–0.132 abs (2.2 %) with the default rule | **explained, fixed (opt-in)**: Surfer's corner weight 25/384; ~1e-9 with `block_rule = Surfer` | §3.1, V-F8 |
| Minimum curvature | 46 % (data outside the grid), 4.4 % (all data inside) | **explained, fixed (opt-in, D48)** *(m11)*: `surfer_compatible` ≤ 1.2e-6 of the z-range on converged runs; tension open | findings V-F5 |
| RBF multiquadric | 4.4 % | **explained, fixed (opt-in, D48)** *(m11)*: Surfer = MQ + constant, rounded R²; ~1e-9 | findings V-F4 |
| Natural neighbour: 2 nodes blank in Surfer only | mask | **explained, fixed** *(m11)*: hull blanking opt-in, cell clipping fixed by default; lattice12 values open | findings V-F9 |

### 3.1 Block kriging (explained in the decision round, findings V-F8)

- Surfer uses Gridding Studio's block construction (3×3 Gauss–Legendre nodes over one grid cell
  centred on the node, micro nugget on coincident quadrature points, no error nugget in the block
  variance, data matrix unchanged, Σλ = 1) with one different weight: the four corners weigh
  **25/384** instead of 25/324, so the weights sum to 0.952. RHS and block variance in the
  variogram form C(0) − Σ w γ, as in Gridding Studio.
- `gs.kriging2d` with `KrigeParams::block_rule = Surfer` reproduces all 8 Surfer block cases
  (the 4 lattice12 nugget splits and 4 discriminating cases run in this round: rectangular
  non-unit cells, anisotropy, gaussian + linear drift, Diablo with both nuggets) to 1.6e-9 abs
  (values, z-range 5.9) / 4.8e-7 (Diablo, z-range 1005) and 8e-10 / 6e-8 (std-dev).
- The default stays Gridding Studio's normalised rule (bit-identical to GS; 0.08–0.16 from
  Surfer). native.krige3d keeps kt3d's discretisation (0.08–0.18 from Surfer, 8e-5 from kt3d).
- Ruled out on the way (numbers in V-F8): block widths 0.05–4 cells and independent x/y widths
  with GL / regular / end-point rules of 1–7 points; centre shifts; regularised data matrix;
  non-linear RHS forms; averaging the point surface; error nugget in the block variance.

### 3.2 Minimum curvature, 3.3 RBF: see findings V-F5, V-F4.

### 3.4 Natural neighbour

Surfer leaves 2 nodes of the Diablo 11×11 grid blank: (row 5, col 0) and (row 5, col 9). Both are
about 90 m **inside** the convex hull, on a 250 m grid, so this is not hull-edge handling. Both
lie on the row whose y is bit-identical to the Mt Diablo Summit datum, and Surfer defines the
other nodes of that row. Values agree to 4.7e-10 relative wherever both programs define the node.
Most likely a Surfer-side degeneracy. Not reproduced elsewhere; low impact. *(m11)*: superseded by findings V-F9: Surfer blanks every node within 0.4 × min(dx, dy) of the convex hull (100 m here, so both nodes); `gs.natural_neighbour` `surfer_compatible` reproduces Surfer's blank masks.

## 4. GSLIB oracle parity (`ctest -L "parity|oracle|links"`)

Build `C:\gw\build\wsv\msvc-local`: **43 of 43 passed**, including the new `test_parity_surfer` (4).

| Test (cases) | Covers | Result |
|---|---|---|
| `oracle_fixtures` (1) | manifest and fixture integrity of `tests/oracle/v1` (49 programs) | pass |
| `test_gw_variogram_vmodel` (2) | unified model vs vmodel: all types, nested, rotated 3D, ang2 sign | pass |
| `test_gw_engines_vw_parity` (11) | declus 2D/3D, nscore (± weights), backtr (linear, power, hyperbolic tails), gamv 2D/3D (dip, bandwidths, six estimators, weights live) | pass at the GSLIB class (E16) |
| `test_parity_kriging` (4) | native.krige3d vs kt3d ×7 (2D/3D, SK/OK, rotated anisotropy 30/20/10, octants, 3×3×3 blocks, cross-validation) and kb2d ×3, at 0.001 (one printed digit); tie order | pass, 327 assertions |
| `test_parity_sim` (6) | native SGSIM/SISIM/postsim vs GSLIB ensembles (§5 below) | pass, 214 351 assertions |
| `test_parity_surfer` (4) | **new**: Workbench vs stored Surfer grids (§7) | pass |
| links (15) | see §6 | pass |

## 5. Native simulation ensembles (`test_parity_sim`)

| Check | Result |
|---|---|
| SGSIM 3D, 100 realizations vs GSLIB sgsim summaries | mean 10.396 vs 10.417 (0.51 se), variance 8.500 vs 8.408 (1.02 se), P05…P95 within 1.19 se; K–S to the transform cdf 0.011 (GSLIB 0.008, bound 0.046); data reproduced at all 127 data nodes |
| SGSIM 2D declustered, 10 realizations | mean 2.358 vs 2.394 (0.87 se), variance 17.85 vs 18.88 (1.04 se), quantiles ≤ 1.01 se |
| SISIM full IK / median IK | F(z_k) within tolerance at all 5 cutoffs; worst \|native − GSLIB\| 0.020 (full, tol 0.168), 0.020 (median, tol 0.038) |
| Exact small case (100 nodes × 400 realizations) vs dense SK conditional | worst E-type 2.16 se, worst variance 3.07 se; lusim standardised residuals mean 0.091, var 0.994 (n = 485) |
| Variogram reproduction, unconditional | model inside the P5–P95 band at all 24 lags (mean slightly below the model past the range: 0.957 vs 1.0, ergodic fluctuation) |
| postsim E-type / probability / quantile / interval | value by value, worst error / tolerance 0.22 / 0.998 / 0.998 / 0.998 |

## 6. Coverage of the four links (plan §2.5, §9.7)

| Link | Headless | GUI (offscreen) | Live GSLIB | Validation additions | Gaps |
|---|---|---|---|---|---|
| 1. VarioWin model → every GSLIB form | `test_links_ws8:link1_model_to_all_forms` (14 schemas + indicator family, re-bind, refusals) | `test_gui_links`, `test_gui_workflow` | `test_links_ws8_live:link1_live` (vmodel curves = unified γ; kt3d/kb2d/sgsim/ik3d/cokb3d run and import), `gwb_cli_live` | – | `.par` round trip only through the binder tests (`test_gw_gslib`) |
| 2. GSLIB outputs → VarioWin | `test_links_i3` (native SGSIM ×20 → reproduction check saved/reopened), `test_link2_realization_reproduction` ×2 (synthetic ensemble; GSLIB sgsim on cluster.dat) | `test_gui_i3_workflow` | gamv importer: `test_gw_gslib_live` | – | envelope asserted on raw units only (E49) |
| 3. Shared data, one project | `test_links_ws8:link3_weights_and_trn`, `test_links_i1` (declus → nscore → vario → fit → save/load) | `test_gui_workflow` | `test_links_ws8_live:link3_live` (GSLIB declus = native, weighted nscore = native, backtr recovers data) | – | – |
| 4. Same model kriged natively and by kt3d; GSLIB grids are Grids | `test_links_i3` (2D data on zmn, kt3d through the binder) | `test_link4_krige_and_open_gslib_grid` (native 2D/3D, kt3d through the Toolbox, open GSLIB grid and realizations) | kt3d in link4 (live) | **three-way**: 60 kriging cases with kt3d vs native.krige3d vs Surfer; **`test_parity_surfer`**: gs.kriging2d and native.krige3d vs Surfer (57 tight cases) and vs Gridding Studio | kt3d with power + nugget differs (V-F7); 8-sector search not comparable (V-F6) |

## 7. Automated Surfer parity test

`tests/parity/surfer/test_parity_surfer` (label `parity`). Surfer is not needed at test time.

- Fixtures: `tests/parity/surfer/data/*.json`, 65 cases (~380 KB; 61 in wave 4, 4 block cases added in the decision round), exported by
  `tools/validation/three_way.py --export-fixtures`. Each holds the data points, grid, model, search,
  Surfer's value and std-dev grids, and Gridding Studio's grids.
- 57 "tight" cases (nugget 32, anisotropy 8, search 6, drift 5, nested 4, model types 2): every engine
  listed in the fixture must match Surfer to 1e-6 × z-range (values) and 1e-6 × max sd (std-dev,
  Surfer convention). The noise-free convention plus e must also reproduce Surfer, and it must
  differ from Surfer when e > 0. native.krige3d is left out of tri3ulp M/EM (V-F2). The 8-sector
  case is not a fixture.
- gs.kriging2d must reproduce Gridding Studio's grids (tolerance 0 = bit-identical when that was
  measured) wherever GS was parameter-matched.
- 8 block cases (class `block`): gs.kriging2d with `block_rule = surfer` must match Surfer's value
  and std-dev grids in the tight class (both std-dev conventions: Surfer adds no error nugget to
  blocks); with the default Gauss–Legendre rule the gap stays inside ±10 % of the measured one.
- The test for V-F1 (formerly hidden `[known-bug]`) runs with the suite since the wave-4 fix.
- Mutation check: a 1e-4 change to one Surfer value in one fixture makes the tight test fail.

## 8. Provisional decisions

E-V-1 … E-V-7 in `docs/open-decisions.md`.
