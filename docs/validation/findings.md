# Validation findings (wave 4)

Found while comparing the Workbench with Surfer 30.01.218, Gridding Studio and GSLIB kt3d
(`report.md`). No library code was changed by the validation stream. Each item has a minimal
reproduction. Status: **bug** (Workbench code is wrong), **gap** (Workbench behaviour is
deliberate but undocumented or inconsistent between engines), **upstream** (copied
`gs_gridding` or GSLIB behaves differently from Surfer; the fix belongs to the source project).

| # | Status | Where | One line |
|---|---|---|---|
| V-F1 | bug (fixed, wave 4) | `gw_model` `GridDef::to_gs2d` + `gs.kriging2d` | gs.kriging2d evaluates nodes 1 ulp away from the GridDef's nodes; a datum on a node loses zero lag |
| V-F2 | gap | `native.krige3d` | zero lag = within 1e-10 × data extent, while Surfer, Gridding Studio and gs.kriging2d use bit-identical coordinates |
| V-F3 | upstream (tie) | `gs_gridding` sector search | a datum exactly on a sector boundary falls on the other side than in Surfer (floating-point tie) |
| V-F4 | upstream | `gs_gridding` RBF | Surfer's multiquadric interpolant has a constant term (Σw = 0); Gridding Studio's has none |
| V-F5 | upstream, open | `gs_gridding` minimum curvature | data outside the grid are handled differently from Surfer; with all data inside, 4.4 % of the z-range remains |
| V-F6 | gap | `native.krige3d` octants | `max_per_octant` uses GSLIB octants; for 2D data these are 4 quadrants, not Surfer's 8 sectors |
| V-F7 | upstream (GSLIB) | kt3d `cova3` | power/linear model with a nugget: the nugget disappears (E14); zero lag = h < 1e-5 absolute |

## V-F1 (bug): gs.kriging2d node coordinates differ from the GridDef by 1 ulp

`GridDef::to_gs2d()` (`libs/gw_model/src/grid.cpp` line 36) sets
`xmax = xmn + (nx − 1)·xsiz`; `gs::core::GridGeometry::x_at(c)` then computes
`xmin + c·(xmax − xmin)/(cols − 1)`, which is not always `xmn + c·xsiz`. In 40 of 200 000 random
grids (3-decimal limits, 2–200 nodes) at least one node moves by 1 ulp; for
`nx = 87, xmn = 158.756, xsiz = (8262.244 − 158.756)/86` it is 78 of 87 nodes.
Surfer, Gridding Studio and `native.krige3d` all use `xmin + c·dx`. A datum that is
bit-identical to a node is therefore at zero lag for them and not for gs.kriging2d: with a
nugget the estimate and the variance at that node change.

Reproduction (hidden test, `test_parity_surfer "[known-bug]"`, in `tests/parity/surfer/test_parity_surfer.cpp`):
grid 87 × 2, x 158.756 … 8262.244, y 0 … 1; data (x₃, 0, 10), (158.756, 1, 5), (8262.244, 1, 7),
(4210.5, 0.5, 3) with x₃ = 158.756 + 3·(8262.244 − 158.756)/86; spherical scale 1, length 5000,
micro nugget 0.5, global ordinary kriging. Node 3: native.krige3d 10 (exact), Gridding Studio
(`gs_krige --query`) 10, **gs.kriging2d 7.4835, σ 0.867** (should be 10, σ 0).

None of the 61 stored Surfer cases hits it (their limits divide exactly), so the parity test passes.
**Fixed (wave 4, `w4/gaps`):** `to_gs2d` now searches the few ulps around `xmn + (nx−1)·xsiz` for
an `xmax` whose step `(xmax − xmn)/(nx − 1)` equals `xsiz` bit for bit (same for y), so
`x_at(c) == xmn + c·xsiz`. The test below is no longer hidden; `test_gw_model_session`
"to_gs2d nodes equal the GridDef's node coordinates" checks 2000 random grids.

Original suggestion (owner gw_model / WS7a): in `to_gs2d` choose `xmax` so that
`(xmax − xmin)/(nx − 1) == xsiz` (step with `std::nextafter` from `xmn + (nx−1)·xsiz`), or keep
the user's original `xmax` in the GridDef when it came from GS-style limits. Then add the hidden test
to the suite (remove `[.]`).

## V-F2 (gap): native.krige3d zero-lag tolerance

`libs/gw_estim/src/krige3d.cpp` line 187: `zero_tol2_ = (1e-10 × data extent)²`; data closer than
that to a point target are treated as coincident (right-hand side `C(0) − nugget_error`).
Surfer, Gridding Studio and gs.kriging2d treat only bit-identical coordinates as zero lag
(harness case `kriging_nugget_tri3_ulp.json`). With a micro nugget the two Workbench engines
then disagree at such a node.

Reproduction: harness case `nug_tri3ulp_sph_M` (data (0,0,1), (0.1,0,3), (0.3,0.1,2); grid 4 × 2,
x 0 … 0.3, y 0 … 0.1; spherical 1 / 0.4; micro nugget 0.5). Node (col 1, row 0) is
x = 0.09999999999999999, 1.4e-17 from the datum at 0.1. Surfer, Gridding Studio, gs.kriging2d:
2.394001; native.krige3d: **3.0** (difference 0.606, σ 0 instead of 0.902).
Provisional decision E-V-4: document as a convention of native.krige3d (it guards against
coordinates that went through float32 GeoEAS files); revisit if Surfer-identical behaviour of
native.krige3d at near-data nodes is wanted.

## V-F3 (upstream): data exactly on a sector boundary

`libs/imported/gs_gridding/src/pipeline_core.cpp` `ellipse_sector_of` (line 315): sector
k = ⌊angle / (360°/n)⌋ with the angle from `atan2`, CCW from the search ellipse's major axis. A
datum exactly on a boundary (here |dx| = |dy|, i.e. 45°, 135°, 315°) lands on either side
depending on how the angle rounds (44.999… or 45.000…1). Surfer resolves some of these ties the
other way, and no clean rule explains all of them: forcing every diagonal datum into the lower
sector matches Surfer at 112 nodes, the floating-point rule at 113.

Reproduction: Surfer case `w4_search_diablo11_oct_M` (Diablo 11 × 11, spherical 30000 / 6000, micro
nugget 2000, 8 sectors, 1 datum per sector, max 8, radius 100000). gs.kriging2d matches Surfer to
1e-9 at 113 of 121 nodes. Each of the other 8 (max difference 41.7 = 4.2 % of the z-range) has one
datum at exactly 45° or 315° from the node, because the Diablo coordinates and the 250 m grid share
offsets. Moving that datum into the other adjacent sector reproduces Surfer to ≤ 1.2e-9 at all 8
nodes (`tools/validation/hypotheses.py`, "sector"). Classification: a tie at an exact sector
boundary, which neither program defines. It is not a convention difference, and it does not occur
with data in general position. It is noted for Gridding Studio QA (phase F), where an explicit tie
rule could be added.

## V-F4 (upstream): RBF multiquadric without the constant term

`smoke_rbf_mq` (Diablo 11 × 11, multiquadric, R² = 250000) re-run with matched R² through the
Workbench (copied `gs_gridding` `fit_rbf`, `auto_r_squared = false`): 44.0 from Surfer (the
harness's earlier 76.1 also had different R²: Gridding Studio's automatic value is 76276).
A numpy MQ interpolant with a constant term and the side condition Σw = 0 reproduces Surfer to
1.0e-6 (Surfer's noise level); without the constant term it gives Gridding Studio's 44.0; a linear
polynomial gives 93. So Surfer's RBF = MQ + constant. The default R² also differs from Surfer's
when the caller does not pass one. Fix belongs to `gs_gridding` (`grid_rbf.cpp`).

## V-F5 (upstream, open): minimum curvature

Converged runs (Surfer max residual 1e-7 or 0.01 with relaxation 1, tensions 0; copied
`gs_gridding` with tolerance 1e-9):

| case | grid | data outside the grid | Surfer − Workbench max | correlation |
|---|---|---|---|---|
| w4_mc_diablo11_conv | 11 × 11 window | 15 of 20 | 463 (46 % of z-range) | 0.33 |
| w4_mc_diablo41_conv | 41 × 41 window | 15 of 20 | 706 (GS not converged in 200 000 sweeps) | – |
| w4_mc_diablo_cover_conv | 22 × 18 covering all data | 0 | 43.7 (4.4 %) | 0.9988 |

Most of the difference comes from data outside the grid (Gridding Studio vs Surfer treatment).
With all data inside, 4.4 % remains: data-to-node assignment and the boundary condition are the
candidates. Not resolved; Gridding Studio's minimum-curvature slice.

## V-F6 (gap): "8 sectors" in native.krige3d

`KrigeParams::search.max_per_octant` is GSLIB's octant limit. gs.kriging2d maps it to 8 Surfer-style
sectors; native.krige3d uses kt3d octants (`libs/gw_estim/src/search.cpp` `octant`), which for 2D
data (dz = 0) collapse to 4 quadrants with `max_per_octant` data each. Case `w4_search_diablo11_oct_M`:
native.krige3d − Surfer up to 117 (gs.kriging2d 41.7, see V-F3). Documented as a convention
(E-V-5).

## V-F7 (upstream GSLIB): kt3d power model with a nugget; kt3d zero lag

- `third_party/gslib/gslib/cova3.f` lines 76–90 and 137: `cmax` includes `c0`, and the power
  structure returns `cmax − cc·h^a`, so for h > 0 the nugget is never subtracted: kriging with a
  power/linear model and a nugget equals kriging without the nugget (E14). Measured:
  `nug_lat12_lin_M` kt3d vs Surfer 0.423 (= 7 % of the z-range); kt3d equals Surfer's `nug_lat12_lin_N0`
  to 5e-4 (print precision). `w4_pow_lat12_M` 0.33. native.krige3d follows the model (matches Surfer).
  Consequence for link 4: the "same model" kriged with kt3d and natively differs whenever a
  power/linear model has a nugget. Suggested: the binder warns when it binds such a model to kt3d.
- `cova3` treats h² < 1e-10 (h < 1e-5 in data units, single precision) as zero lag:
  `nug_line3eps_sph_*` (datum 1e-6 from a node) differs from Surfer by 0.615 with a nugget.
