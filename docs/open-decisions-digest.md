# Open decisions: digest for the release review

Condensed from [open-decisions.md](open-decisions.md) at tag `m6` (2026-12-28). The full
reasoning for each item is in that file under the same ID. The lines below need a decision
before release. Each one gives the provisional choice that is in the code now; if you
accept it, nothing changes.

## Licensing

- Qt Charts is GPL-3.0 or commercial; it is still used, and a licence route is needed before any binary release. (E8, E-P-6)
- The package has only Qt SBOMs under licenses/Qt/; the full LGPL-3.0 and GPL-3.0 texts must be added. Release blocker. (E-P-5)
- CGAL's GPL-3.0 triangulation packages are compiled into both executables through gs_geom; THIRD-PARTY-NOTICES flags this but does not resolve it. (E-P-6)
- FLUVSIM has no licence notice and was published separately; it is shipped and flagged in NOTICE, pending legal review. (E7)

## Numerical conventions and behaviour

- gamv dip sign: positive dip points up (+z) along the azimuth (settled by the oracle). (E13, E5)
- Kriging std-dev uses the Surfer convention by default; the Krige dialog and `gwb krige --stddev-convention` can switch it, and the first run note records the choice. (E-D-2, E-G-4)
- 2D data on a grid lie on the first layer, z = zmn, on every path (native kriging, simulation, GSLIB binder). (E48, E-WS11-6, E-WS12-6)
- GSLIB exports shift the origin automatically when any |coordinate| > 1e5, and imports add the shift back. (WS8-3)
- Normal-score GSLIB programs (sgsim, …) refuse a model whose total sill is not 1. Rescale and AsIs are opt-in, but only in the API; there is no UI switch yet. (WS8-4, E41)
- Native sgsim/sisim use xoshiro256** rather than GSLIB's ACORN: results are seed-deterministic but agree with GSLIB only statistically. (E-WS11-1)
- native.krige3d breaks neighbour ties by (distance, data index) rather than GSLIB's order, so nodes can differ at max_data ties; GSLIB order is available on request. (E-WS7b-1)
- Block kriging: native.krige3d follows kt3d and gs.kriging2d uses the GS 3×3 rule. Neither adds the error nugget, and both stay outside the Surfer tolerance. (E3, E28, E-WS7b-2, E-V-6)
- Coincident data: native.krige3d treats points within 1e-10 × extent as the same point, while gs.kriging2d needs bit-identical coordinates; `max_per_octant` means 8 sectors in gs.kriging2d and GSLIB octants in native.krige3d. (E-V-4, E-V-5)
- Variogram Studio angles default to the VarioWin convention (CCW from east); a toggle switches to GSLIB azimuth. Ranges are shown as practical ranges. (E-WS9-4)
- Practical-range factors: RationalQuadratic uses √19·A (95 %), and Wave/HoleEffectCos use A; GS angles are reduced to [0,180). (E24)
- Pair counts are distinct pairs for every engine (GSLIB doubles omnidirectional counts); the exact normal CDF replaces GSLIB's approximation. (E34, E36)

## GSLIB quirks

- The cova3 power model γ = cmax − cc·h^aa (which can go negative) is kept in the oracle fixtures; the native code follows the textbook method. (E14)
- Parity is not checked for models with more than one power structure. (E25)
- The upstream sisim_lm defects (allocatable primn, REAL index) are fixed as GW-ADAPT. (E6)
- Missing values go to GSLIB as 1e21 and are trimmed by binding tmax = 1e21. (WS8-2)
- The gamv importer drops GSLIB's h = 0 lag and halves omnidirectional pair counts (except for cross semivariograms). (WS8-8)
- gamv/varmap take one variable per run, with no indicator cutoff and no weights; other requests return gw.not_implemented until the schema is extended. (WS8-12)
- cokb3d (MM2): the secondary and residual blocks are filled from the CoregionalizationModel, or from the active model when there is none, with an approximation note. (WS8-6)
- Indicator forms without an IndicatorModelSet copy the active model to every cutoff and show a warning. (WS8-5)
- Outputs that are not bound back: dual3d (no header), the fluvsim Z axis, and grids with only nx/ny/nz; iksim binds the lower limit only. (E18)

## Product scope and gaps

- Not built: import of GSLIB postsim output as grids, and a view for CrossValidation objects. (E-G-10, E-G-9, E-D-3)
- Not built: CSV/GDAL vector import, and .gwpz / .par menu entries (projects open as folders only). (E-G-10, E-WS9-6, E-D-3)
- Not built: a sill-policy / fold-nugget / seed switch on GSLIB forms, so normal-score forms stay blocked on a non-unit sill unless the user overrides the field. (E-G-10, E41)
- Not built: re-running stale results, and Gridding Studio 2D methods other than kriging in the GUI. (E-G-10, E-D-3)
- The package now ships GDAL, PROJ (proj_9) and HDF5/netCDF DLLs, plus share/proj and share/gdal (~15 MB), because gw_app links gs_io for grid export. This was verified at m6: the export runs on a clean PATH. To keep the package GDAL-free instead, export would be GeoEAS only. (E-G-8, E-P-2)
- The 3D view is drawn with QPainter (orthographic, slices/voxels/cutaway), with no VTK or OpenGL; a VTK voxel view would be a later optional feature. (E-WS12-1)
- Variogram Studio computations run on the UI thread with a wait cursor; worker threads come later. (E-WS9-2)
- native.sgsim refuses unbounded models, LVM, external drift and collocated cosimulation. (E-WS11-9)
- The GUI has no `--self-test` flag, so the package smoke test only checks that the GUI is still alive after 10 s offscreen. (E-P-8)
- The docs have no screenshots, and there is no `stress` test label. (E-D-1, E-D-7)

## Platforms and CI

- CI has never run. Open questions: whether to push and run it at all, the macOS minutes (billed at 10x), and the 10 GB cache limit. (E9)
- The ifx 2025.3 integration with VS 2026 on CI runners has not been checked. (E10)
- Untested on Linux/macOS: the sisim_lm gfortran build, process-tree cancel, and GridStack mmap. (E15, E19, E33)
- Intermittent LNK1235 at -j16 has not been reproduced; mitigated by /Z7 and link pool 8. A Defender exclusion for C:\gw\build needs admin and your decision. (E45, E-P-9)
- Windows installer: only the ZIP is built; WiX/MSI (plan) or NSIS, the tool still to choose. (E-P-4)
- .github/CODEOWNERS names the owner handle taken from the origin URL; replace it if the lead's account differs. (E-G-6)

## Gridding Studio follow-ups

- Merge PR #1 and push quick-wins PR #2 of gridding-software. Waiting for you. (E12)
- Surfer QA phases B–F: the block kriging gap (up to 0.13), minimum curvature, RBF, and natural-neighbour hull edges. (E11)
- V-F3 (sector ties), V-F4 (RBF constant term / default R²) and V-F5 (minimum curvature with data outside the grid) are handed to QA phase F; the Workbench copy is not adapted. (E-V-7)

<details>
<summary>Accepted technical defaults (no action unless you object)</summary>

E1, E2, E4, E16, E17, E20, E21, E22, E23, E26, E27, E29, E30, E31, E32, E35, E37, E38,
E39, E40, E42, E43, E46, E47, E49, E50, E51,
E-WS7b-3, E-WS7b-4, E-WS7b-5,
E-WS9-1, E-WS9-3, E-WS9-5, E-WS9-7,
WS10-1, WS10-2, WS10-3, WS10-4, WS10-5, WS10-6, WS10-7,
WS8-1, WS8-7, WS8-9, WS8-10, WS8-11,
E-WS11-2, E-WS11-3, E-WS11-4, E-WS11-5, E-WS11-7, E-WS11-8,
E-WS12-2, E-WS12-3, E-WS12-4, E-WS12-7, E-WS12-8, E-WS12-9,
E-V-1, E-V-2, E-P-1, E-P-3, E-P-7,
E-G-1, E-G-2, E-G-3, E-G-5, E-G-7.

Already closed or fixed: E44, E-WS12-5, E-D-4, E-D-5, E-D-6, E-V-3.

</details>
