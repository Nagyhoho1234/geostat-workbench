# Open decisions: status at m7

Condensed from [open-decisions.md](open-decisions.md) at tag `m7` (2026-12-28). The user decided
D21-D26 on 2026-12-28 ([decisions.md](decisions.md), Round 4) and left the remaining items to the
lead (D26). Each line gives the decision; the full text is in open-decisions.md under the same ID.
What is still unresolved is listed at the end.

## Licensing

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
- Block kriging: closed, Surfer's rule reproduced to 1e-9 with block_rule = Surfer (Krige dialog, `gwb krige --block-rule`); default stays Gauss-Legendre; native.krige3d keeps the kt3d discretisation; no error nugget on block variances, as in Surfer. (E11 block part, E28, E3, E-WS7b-2, E-V-6)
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
- GDAL, PROJ and HDF5 stay in the package (grid export needs gs_io). (E-G-8, E-P-2 superseded)
- 3D view: decided, keep QPainter; VTK later as an optional feature. (E-WS12-1)
- Variogram Studio on the UI thread and the sgsim refusals: kept for now. (E-WS9-2, E-WS11-9)
- GUI self-test: closed, `GeostatWorkbench --self-test` and `gwb self-test`, checked by package_smoke.ps1. (E-P-8)
- Packaging: decided, ZIP only for now. (E-P-4)
- CODEOWNERS handle: kept; matters only once pushed. (E-G-6)
- normalize_sill_to_one alias: kept until the first breaking contract change. (E40, E46)

## Platforms and CI

- CI: parked by D25, nothing is pushed and CI does not run until thorough testing is done. (E9, E10)
- LNK1235 (E45, E-P-9): closed at m11.1. Root cause proven: a link.exe 14.52 incremental-link bug (the .ilk caches a stale library size). Fix: /INCREMENTAL:NO with a configure-time guard (D50); repro in tools/repro/lnk1235. /Z7 and link pool 8 stay for compiler caches and memory.

## Still open

- CI-dependent tests: ifx/VS 2026 on runners, sisim_lm gfortran build, process-tree cancel and GridStack mmap on Linux/macOS. (E10, E15, E19, E33)
- Gridding Studio side: gridding-software PRs. Workbench copy (D48, opt-in): RBF, minimum curvature and natural-neighbour blanking match Surfer; natural-neighbour cell clipping, block drift row, DXF/BLN bugs fixed by default; open: sector ties (not adaptable). (E12, E11, E-V-7)
- Installer tool, chosen at release. (E-P-4)
- GSLIB Grid-type inputs and remaining gridded outputs (new C5 role); external drift / LVM kriging from the dialog and gwb. (review UI M5, services M10)
- Removing unused contract types (normalize_sill_to_one alias, IOperation) at the first breaking contract change. (E46, D28)

Closed in the leftovers round (decisions D28-D37): .par import, GDAL vector import, postsim stack picker, Gridding Studio 2D method services, gwb vario/fit, Studio worker threads, screenshots, stress label; the Defender exclusion was added by the user. (E-G-10, E-D-3, E-WS9-2, E-D-1, E-D-7, E45)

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
