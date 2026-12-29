# Open decisions: status at m11.1

Condensed from [open-decisions.md](open-decisions.md) at tag `m11.1` (2026-12-29). The user decided
D21-D26 on 2026-12-28 ([decisions.md](decisions.md), Round 4) and left the remaining items to the
lead (D26); rounds 5-8 (D27-D50) settled the review findings and leftovers. Each line gives the
decision; the full text is in open-decisions.md under the same ID. The unresolved items are listed
at the end, in the same order as [open-decisions.md, Still open](open-decisions.md#still-open).

## Licensing

- Workbench licence: decided, GPL-3.0-or-later; the Gridding Studio copy in libs/imported/gs_* is relicensed by its owner; binaries are GPL-3.0 because of Qt Charts. Supersedes the "proprietary" licence of Round 3 and D51. (D52, 2026-12-29)
- Qt Charts: decided, used under GPL-3.0-only in the GUI chart views. (E8, D21)
- CGAL triangulation: decided, used under GPL-3.0-or-later through gs_geom; notices list both GPL parts with source locations, no open items. (E-P-6, D22)
- Qt licence texts: closed, licenses/Qt/ ships LGPL-3.0, GPL-3.0, the generated Qt third-party attributions and the SBOMs; package_smoke.ps1 checks them. (E-P-5, D24)
- FLUVSIM: closed, part of GSLIB under the same Stanford licence; the special case is removed. (E7, D23)

## Numerical conventions and behaviour

- gamv dip sign: decided, positive dip = up (oracle). (E13, E5)
- Kriging std-dev: closed, Surfer convention by default, switch in the Krige dialog and `gwb krige --stddev-convention`, first run note records it. (E-D-2, E-G-4)
- 2D data on a grid lie on z = zmn on every path: closed by E48. (E48, E-WS11-6, E-WS12-6)
- GSLIB origin shift above |coordinate| 1e5: accepted. (WS8-3)
- Normal-score sill policy: decided, Require stays the default; Rescale and As is are selectable in the Toolbox Binding options and with `gwb gslib run --sill-policy`. (WS8-4, E41)
- Native sgsim/sisim RNG: decided, keep xoshiro256** (statistical parity with GSLIB, D11). (E-WS11-1)
- native.krige3d tie rule: decided, keep (distance, data index); GSLIB order stays an option. (E-WS7b-1)
- Block kriging: closed, Surfer's rule reproduced to 1e-9 with block_rule = Surfer (Krige dialog, `gwb krige --block-rule`), quadratic drift included (D48); default stays Gauss-Legendre; native.krige3d keeps the kt3d discretisation; no error nugget on block variances, as in Surfer. (E11 block part, E28, E3, E-WS7b-2, E-V-6)
- Surfer differences of the copied gs_gridding: opt-in `surfer_compatible` options (RBF, minimum curvature, natural-neighbour blanking, search boundary and ties); natural-neighbour cell clipping, DXF and BLN readers fixed by default. (D48, E11, E-V-7)
- Coincident data and `max_per_octant` meanings: accepted. (E-V-4, E-V-5)
- Variogram Studio angles: decided, keep the VarioWin default with the GSLIB-azimuth toggle. (E-WS9-4)
- Practical-range factors and pair counts: accepted. (E24, E34, E36)

## GSLIB quirks

- cova3 power model kept in the fixtures; parity skipped for >1 power structure: accepted. (E14, E25)
- sisim_lm defects fixed as GW-ADAPT: accepted. (E6)
- Missing values as 1e30 above tmax = 1e21 (amended from 1e21 by review D-01), gamv importer rules, gamv/varmap one variable per run: accepted. (WS8-2, WS8-8, WS8-12)
- cokb3d block filling and indicator forms without a model set: accepted. (WS8-6, WS8-5)
- Unbound outputs: postsim is bound; dual3d (koption 0), fluvsim (stratigraphic Z) and anneal (final images) are imported (D49); the dual3d jackknife output, fluvsim side files and the iksim lower limit stay as before. (E18)

## Product scope

- Done at m7: CSV point import, CrossValidation view, GSLIB postsim/postsim2 import as grids, re-run of stale results, Toolbox Binding options (sill policy, fold error nugget, seed), `.gwpz` open/save in the File menu. (E-G-10, E-G-9, E41, E-WS9-6, E-D-3)
- Done in the leftovers rounds (m10): `.par` import, GDAL vector import, postsim stack picker, Gridding Studio 2D methods as interpolator services, `gwb vario`/`fit`, Studio worker threads, screenshots, stress label (D28-D37); GSLIB grid inputs (D38), external drift and LVM kriging (D40), staged simulations (D41), LMC and cokriging (D42, D43). (E-G-10, E-D-3, E-WS9-2, E-D-1, E-D-7)
- Done at m11: indicator kriging `native.ik3d` / `gslib.ik3d` (D46), CRS on datasets and grids (D47), GSLIB outputs outside GeoEAS where the layout is determined (D49). (D44, D34, E18)
- GDAL, PROJ and HDF5 stay in the package (grid export needs gs_io). (E-G-8, E-P-2 superseded)
- 3D view: decided, keep QPainter; VTK later as an optional feature. (E-WS12-1)
- sgsim refusals (LVM, external drift, collocated cosimulation in native.sgsim): kept for now. (E-WS11-9)
- GUI self-test: closed, `GeostatWorkbench --self-test` and `gwb self-test`, checked by package_smoke.ps1. (E-P-8)
- Packaging: decided, ZIP only for now. (E-P-4)
- CODEOWNERS handle: kept; matters only once pushed. (E-G-6)
- normalize_sill_to_one alias: kept until the first breaking contract change. (E40, E46)

## Platforms and CI

- CI: parked by D25, nothing is pushed and CI does not run until thorough testing is done. (E9, E10)
- Linux: verified at m10 on Ubuntu 24.04 (WSL 2), GCC 13 + gfortran 13, all tests in the C and de_DE locales, ASan/UBSan. (E15, E19, E33 Linux parts)
- LNK1235 (E45, E-P-9): closed at m11.1. Root cause proven: a link.exe 14.52 incremental-link bug (the .ilk caches a stale library size). Fix: /INCREMENTAL:NO with a configure-time guard (D50); repro in tools/repro/lnk1235. /Z7 and link pool 8 stay for compiler caches and memory.

## Still open

1. Push and CI (D25): E9, E10, VS version on the runners.
2. macOS: closed on branch port/macos (macOS 26.2 arm64, docs/dev/macos.md); E15, E19, E33 closed.
3. Windows installer tool, chosen at release. (E-P-4)
4. Surfer differences left in the gs_gridding copy: V-F3 sector ties (not adaptable), lattice12 natural neighbour (6.4e-4 of the z-range), minimum curvature with tension and the cover case. (D48, E11, E-V-7)
5. Gridding Studio side: gridding-software PRs. (E12)
6. Removing unused contract types (normalize_sill_to_one alias, IOperation/IPreparedRun) at the first breaking contract change. (E40, E46, D28)
7. GSLIB outputs left unimported: dual3d jackknife, fluvsim side files, anneal without snapshot counts. (E18, D49)

<details>
<summary>Accepted technical defaults (D26)</summary>

E1, E2, E4, E16, E17, E20, E21, E22, E23, E26, E27, E29, E30, E31, E32, E35, E37, E38,
E39, E42, E43, E47, E49, E50, E51,
E-WS7b-3, E-WS7b-4, E-WS7b-5,
E-WS9-1, E-WS9-3, E-WS9-5, E-WS9-7,
WS10-1, WS10-2, WS10-3, WS10-4, WS10-5, WS10-6, WS10-7,
WS8-1, WS8-7, WS8-9, WS8-10, WS8-11,
E-WS11-2, E-WS11-3, E-WS11-4, E-WS11-5, E-WS11-7, E-WS11-8,
E-WS12-2, E-WS12-3, E-WS12-4, E-WS12-7, E-WS12-8,
E-V-1, E-V-2, E-P-1, E-P-3, E-P-7,
E-G-1, E-G-2, E-G-3, E-G-5, E-G-7.

Closed or fixed earlier: E44, E-WS12-5, E-WS12-9, E-D-4, E-D-5, E-D-6, E-V-3.

</details>
