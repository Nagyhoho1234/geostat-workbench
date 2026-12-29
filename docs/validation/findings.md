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
| V-F3 | upstream (tie), not adaptable (D48) | `gs_gridding` sector search | a datum exactly on a sector boundary falls on the other side than in Surfer; no deterministic rule reproduces Surfer's choices |
| V-F4 | explained, fixed (opt-in, D48) | `gs_gridding` RBF | Surfer adds a constant (MQ, IMQ) or linear (multilog, natural cubic, TPS) term and rounds its default R² to 2 digits; `surfer_compatible` reproduces Surfer to ~1e-9 |
| V-F5 | explained, fixed (opt-in, D48); tension open | `gs_gridding` minimum curvature | Surfer takes a datum's residual against the trend plane at the datum and keeps the ghost of a fixed edge node on the plane; `surfer_compatible` reproduces Surfer's converged grids (≤ 1.2e-6 of the z-range); the `use_outside_data` variant was not Surfer's rule and was removed at m11 |
| V-F6 | gap | `native.krige3d` octants | `max_per_octant` uses GSLIB octants; for 2D data these are 4 quadrants, not Surfer's 8 sectors |
| V-F7 | upstream (GSLIB) | kt3d `cova3` | power/linear model with a nugget: the nugget disappears (E14); zero lag = h < 1e-5 absolute |
| V-F8 | explained, fixed (decision round, opt-in) | `gs_gridding` block kriging | Surfer's 3×3 block weights have corners 25/384 instead of 25/324 (sum 0.952); `block_rule = Surfer` reproduces Surfer to 1e-9; the drift row keeps the plain Gauss–Legendre weights (confirmed with quadratic drift) |
| V-F9 | explained, fixed (cell: bug fix; blanking: opt-in, D48) | `gs_gridding` natural neighbour | the copied code truncated the Voronoi cell of nodes near long hull edges (fixed by default); Surfer blanks nodes within 0.4 × min(dx, dy) of the convex hull (`surfer_compatible`); Diablo matches to 2e-10 of the z-range, lattice12 to 6e-4 |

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

**Fix round (fix/gs-diffs, D48): not adaptable.** `tools/validation/sector_ties.py` recomputes the
grid in numpy under candidate tie rules: Gridding Studio's floating-point rule and the exact
half-open rule [k·45°, (k+1)·45°) give 113/121, (k·45°, (k+1)·45°] 94, rotated frames, float32
offsets and atan/acos angles 111–113, an asin-based angle 116; none gives 121. The deciding datum
(the summit) lies on a diagonal of each of the 8 nodes; Surfer puts it on either side depending on
the distance (750 m behaves unlike 250, 500, 1000 and 1250 m) and not point-symmetrically (45° vs
225°), so its choice follows from its own arithmetic, not from a rule the Workbench could adopt.
The copied code keeps Gridding Studio's rule; `test_parity_surfer_methods` pins the 113/8 split and
checks that every mismatching node has a datum exactly on a boundary.

## V-F4 (upstream): RBF multiquadric without the constant term

`smoke_rbf_mq` (Diablo 11 × 11, multiquadric, R² = 250000) re-run with matched R² through the
Workbench (copied `gs_gridding` `fit_rbf`, `auto_r_squared = false`): 44.0 from Surfer (the
harness's earlier 76.1 also had different R²: Gridding Studio's automatic value is 76276).
A numpy MQ interpolant with a constant term and the side condition Σw = 0 reproduces Surfer to
1.0e-6 (Surfer's noise level); without the constant term it gives Gridding Studio's 44.0; a linear
polynomial gives 93. So Surfer's RBF = MQ + constant. The default R² also differs from Surfer's
when the caller does not pass one. Fix belongs to `gs_gridding` (`grid_rbf.cpp`).

**Fix round (fix/gs-diffs, D48): explained and fixed, opt-in.** New Surfer runs
(`tools/validation/surfer_cases/gsdiff.json`, Diablo 11 × 11 and lattice12) show that Surfer's
polynomial term depends on the basis function: a constant with Σw = 0 for the multiquadric and the
inverse multiquadric, a linear polynomial c + a·x + b·y with Σw = Σw·x = Σw·y = 0 for multilog,
natural cubic spline and thin plate spline (each reproduces Surfer to 1–4e-6, Surfer's noise; the
wrong polynomial leaves 4–250). Surfer's automatic R² is (data-extent diagonal)² / (25 n) in the
input coordinates, rounded to two significant digits: 76276.2 → 76000 (Diablo, also with
anisotropy 2 / 30°, where Gridding Studio uses the anisotropic working space), 0.10667 → 0.11
(lattice12, also on a grid wider than the data). GW-ADAPT in `grid_rbf.{hpp,cpp}`:
`RbfConfig::polynomial` (None | Constant | Linear), `rbf_surfer_polynomial(kernel)`,
`RbfConfig::r_squared_rule` (GriddingStudio | Surfer); the service option `gs.rbf`
`surfer_compatible` selects both. All 10 stored RBF cases match Surfer to ≤ 3.7e-9 of the z-range
(`test_parity_surfer_methods`); the default stays Gridding Studio's.

## V-F5 (explained, fixed opt-in): minimum curvature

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

**Fix round (fix/gs-diffs, D48): outside data opt-in; solver difference open.** Gridding Studio
drops data more than half a cell outside the grid. GW-ADAPT `MinCurvatureConfig::outside_data =
ExtendGrid` (service option `gs.min_curvature` `use_outside_data`) solves on a lattice extended
with the same spacing to every datum and crops it: w4_mc_diablo11_conv 463 → 276, cover case
unchanged (43.7, all data inside). A new case with every datum on a grid node
(`gsd_mc_lat12_onnode`, lattice12 on 41 × 41, converged to 1e-9) still differs by 6.45 (109 % of the
z-range): Surfer's surface dips to 4.5 between corner data of 9–10, while Gridding Studio equals a
direct least-squares minimiser of Σ(u_xx² + 2u_xy² + u_yy²) (6.448 from Surfer). Neither a membrane
term (tension 0–0.99), a Laplacian-only functional with linear or reflected ghost nodes, nor
leaving the boundary data out of the solve reproduces Surfer. So data assignment is not the only
cause: Surfer's equations or boundary conditions differ, which needs Surfer's algorithm, not a
parameter. The gaps are pinned in `test_parity_surfer_methods` (±10 %).

**Port from Gridding Studio qa/surfer-bf (dc72a24, D48): explained.** Surfer differs in two
places (surfer-compare REPORT, V-F5): a datum's residual is z − P(x_k, y_k) at the datum's own
location (Gridding Studio: z − P(node)), and the ghost node outside an edge node that holds data
stays on the trend plane (Gridding Studio: Smith–Wessel extrapolation 2u₀ − u₁). GW-ADAPT
`MinCurvatureConfig::surfer_compatible` (solver flag `fixed_edge_ghost_on_plane`; service option
`gs.min_curvature` `surfer_compatible`) does both. Data more than half a cell outside the grid act
only through the trend plane, in Surfer as in Gridding Studio, so the "outside data" explanation
above was wrong and `use_outside_data` is not Surfer's rule: combined with `surfer_compatible` it
moves diablo11 away from Surfer again. Max |Workbench − Surfer| (single thread, tolerance 1e-9 for
`surfer_compatible`):

| case | Gridding Studio | `use_outside_data` | `surfer_compatible` | both |
|---|---|---|---|---|
| w4_mc_diablo11_conv (14 of 20 data outside) | 463 | 276.5 | 4.8e-5 (all 121 nodes within 1e-6 of the z-range) | 318 |
| gsd_mc_lat12_onnode (every datum on a node) | 6.45 | 6.45 | 7.1e-6 (1.2e-6 of the z-range) | 7.1e-6 |
| w4_mc_diablo_cover_conv (all data inside) | 43.7 | 43.7 | 11.6 (1.2 %) | 11.6 |

The cover case ran with Surfer's MaxResidual 0.01; surfer-compare found Surfer stopping at 15–60 ×
its MaxResidual, so the 1.2 % is attributed to Surfer's early stop (not re-run here). Open:
tension (surfer-compare: internal tension 0.5 matches, internal tension 1 and boundary tension 0.5
do not). `use_outside_data` reproduced no Surfer grid and was removed at m11 (lead decision, D48);
the table keeps its measured gaps for the record. Pinned in `test_parity_surfer_methods`.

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

## V-F8 (explained): Surfer's block kriging weight table

Cause of the block-kriging difference (formerly report §3.1 "open", 0.107–0.132 = 2.2 % of the
z-range). Surfer evaluates block kriging exactly as Gridding Studio does (3×3 Gauss–Legendre
nodes at ±√0.6·d/2 around the node, block = one grid cell in each direction, micro nugget on the
coincident quadrature points, error nugget never added, the data-to-data matrix unchanged),
except for the weights of the four corner nodes: **25/384 = 0.0651** instead of
(5/18)² = 25/324 = 0.0772. Centre 64/324 and edges 40/324 are the Gauss–Legendre values. The
weights therefore sum to 0.95177, not 1. Surfer keeps Σλ = 1 (the drift row is averaged with the
plain Gauss–Legendre weights, i.e. the exact cell average; see the end of this section), and computes the RHS and the block self-covariance in the variogram
form C(0) − Σ w γ, which is what `gs_gridding` already does.

How it was found (scratch numpy over the fixtures; no Surfer needed for steps 1–3):

1. Surfer's E and M block grids differ (by up to 0.138) although the data matrix is the same in
   both. Their difference depends only on K and on the micro-nugget share of the RHS at a datum
   that coincides with the node: fitting that share gives 0.19753 = 64/324 exactly, the centre
   weight of the 3×3 Gauss–Legendre rule (max error 0 at 4 decimals; 1/9, 1/25 and the other
   regular rules miss by 0.06–0.11). So the rule is GL 3×3, centred on the node, and
   K = C + (e + m)·I is unchanged.
2. Scaling the whole RHS by k: k = 0.955 brings the N0 gap from 0.132 to 0.005, i.e. the
   averaged covariance is ~5 % too small, not differently shaped.
3. A least-squares fit of a symmetric 9-point rule (edge offset a, corner offset b, edge and
   corner weights; centre 64/324) to the 4 lattice12 value grids converges to a = b = √0.6/2,
   edge 40/324, corner 0.065104167 (= 25/384 to 3e-10), residual 1e-12. With that table the
   std-dev grids are reproduced (1e-9) when the self-covariance is computed as
   C(0) − Σ_ab w_a w_b γ(q_a − q_b) − e·Σ w_a² (Gridding Studio's formula), which in covariance
   form is Σ w w C + m·Σ w² − C(0)·(1 − Σw)² (C(0) = total sill): Surfer's variance follows the variogram form.
4. Confirmed on 4 new Surfer cases (`tools/validation/surfer_cases/dec_block.json`): rectangular
   non-unit cells (dx 0.5, dy 1.5) with e and m; anisotropy 2 at 30° with m; gaussian with linear
   drift; Diablo 11×9 (dx 250, dy 250) with exponential anisotropic model, e = 2000, m = 1000.

| Case | GS Gauss–Legendre − Surfer (value) | `block_rule = Surfer` − Surfer: value / sd |
|---|---|---|
| nugx_lat12_block_N0 / E / M / EM | 0.132 / 0.107 / 0.107 / 0.107 | 1.2e-9 / 9.5e-10 / 9.3e-10 / 9.3e-10; sd ≤ 7.4e-10 |
| dec_block_lat12_rect_EM | 0.109 | 1.1e-9 / 6.9e-10 |
| dec_block_lat12_aniso_M | 0.082 | 6.9e-10 / 7.1e-10 |
| dec_block_lat12_gau_driftlin_N0 | 0.158 | 1.6e-9 / 8.2e-10 |
| dec_block_diablo11_E (z-range 1005) | 27.4 | 4.8e-7 / 6.0e-8 |

Not the cause (ruled out in wave 4 and here): block width 0.05–4 cells, GL / regular / end-point
rules of 1–7 points per axis and independent x/y widths (best 0.064); centre shifts (the centre
point must coincide with the node, step 1); node-to-node cells; a regularised data matrix
(0.59–0.94); C(mean distance), C(rms distance), C(min / max distance) RHS (0.086–1.0); averaging
the point-kriged surface over neighbouring nodes (≥ 0.074); Surfer adding the error nugget to
block variances (it does not: the sd grids match only without it).

Change: `gs::gridding::KrigingConfig::block_rule` (`KrigingBlockRule::GaussLegendre` default,
`Surfer`), mapped from `KrigeParams::block_rule` by `gs.kriging2d` (GW-ADAPT in
`grid_kriging.{hpp,cpp}`). The default stays Gridding Studio's normalised rule, so gs.kriging2d
remains bit-identical with Gridding Studio. `native.krige3d` keeps the kt3d discretisation (its
GSLIB parity is the reference there) and ignores `block_rule`.

Drift row (fix ported from Gridding Studio qa/surfer-bf 85a89ca): the first version averaged the
drift row with the Surfer table normalised to sum 1. That is exact for the linear terms (symmetric
nodes) but not for x², xy, y²: the exact cell average x₀² + dx²/12 needs the plain Gauss–Legendre
weights, which Surfer uses. `C_block_syn_dquad_surfer` (surfer-compare phase C, synth25, quadratic
drift, e = 0.05; fixture `tests/parity/surfer/data/C_block_syn_dquad_surfer.json`): value
1.5e-4 → 9.6e-9, sd 9.6e-5 → 3.1e-10. Linear drift is unchanged (`C_block_syn_dlin_surfer`
3.9e-9). Unit test: the drift row reproduces the exact cell average of a quadratic for both rules
(`test_gs_surfer_compat.cpp`).

## V-F9 (explained, blanking fixed): natural-neighbour hull edges

`smoke_natural_neighbor` (Diablo 11 × 11) matched Surfer to 4.7e-7 except two nodes that Surfer
leaves blank and Gridding Studio interpolates, 90 m inside the convex hull. Dense Surfer grids
(`gsd_nn_*`: Diablo and lattice12, square and rectangular cells) show the rule: Surfer blanks every
node whose Euclidean distance to the hull boundary is below 0.4 × min(dx, dy), nodes on the hull
included (blanked up to 0.3946, kept from 0.4004 times the smaller spacing in all four grids; a
box test or cell-unit distance does not fit the rectangular cells). GW-ADAPT
`NatNeighConfig::hull_margin_cells` (`kNatNeighSurferHullMargin` = 0.4; service option
`gs.natural_neighbour` `surfer_compatible`) reproduces Surfer's blank mask exactly in all 5 cases.
Values: on the dense grids some nodes near the hull still differ (Diablo: 43 nodes within 1.2
spacings of the hull, max 6.6 = 0.65 % of the z-range; Diablo with 100 × 25 m cells: max 24;
lattice12, where cocircular and collinear data put every node near the hull: max 0.58); a Monte
Carlo Sibson check sides with Gridding Studio, so Surfer's weights near the hull are not plain
Sibson coordinates. Open; the gaps are pinned in `test_parity_surfer_methods`.

**Values explained (bug fix ported from Gridding Studio qa/surfer-bf 8f44ab1, default).** The
copied code built the new Voronoi cell of a node inside the data box padded by twice its extent.
Next to a long hull edge (length L, node at distance d) the cell reaches about L²/d beyond the
edge, so it was truncated and the Sibson weights were wrong; the conclusion above (Surfer not
plain Sibson) is withdrawn. The cell is now built in node-centred coordinates in a box that grows
until the cell no longer touches it. Max |Workbench − Surfer| with `surfer_compatible`:
gsd_nn_diablo_fine 6.57 → 2.3e-7, gsd_nn_diablo_rect 24.1 → 2.3e-7 (every node within 1e-6 of the
z-range), gsd_nn_lat12_fine 0.578 → 0.0029 (154 of 6019 nodes beyond 1e-6 of the z-range),
gsd_nn_lat12_rect 0.578 → 0.0038 (85 of 2990). Lattice12 has cocircular data, so its Delaunay
triangulation is not unique; surfer-compare saw the same kind of residual at nodes exactly on a
Delaunay edge (Franke, 1.5e-4 of the z-range). The default changes: Gridding Studio's grids near
long hull edges differ from the earlier Workbench grids.
