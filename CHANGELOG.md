# Changelog

One entry per milestone tag on local `main` (nothing pushed, D25). Decisions D1–D50: [docs/decisions.md](docs/decisions.md); item numbers (E…): [docs/open-decisions.md](docs/open-decisions.md). Test counts are CTest tests, all passing.

## macOS 15 deployment target (2026-12-29, not tagged)

- Floating-point parsing goes through fast_float 9.0.2 (`third_party/fast_float`, vendored, MIT/Apache-2.0/BSL-1.0) on every platform instead of `std::from_chars`, with the same grammar, errors and end pointer (D53). Apple's libc++ provides floating-point `std::from_chars` only from macOS 26.
- macOS binaries (Workbench and GSLIB programs) target macOS 15.0 instead of the build host's macOS (26); the macOS CI job runs on `macos-15` instead of the scarce `macos-26`.
- Packages ship `licenses/fast_float/`.
- The macOS CI jobs run only on demand (`gh workflow run ci.yml -f macos=true`): GitHub's arm64 macOS runners were never available for this repository (D54).
- Tests: Windows 1395, Linux 1390, macOS 1390 (C and de_DE locales).

## Licence (2026-12-29, not tagged)

- The Workbench is relicensed from proprietary to GPL-3.0-or-later (D52). Root `LICENSE` is the GPL-3.0 text; the component notices moved to a new `NOTICE` and the README.
- The Gridding Studio copy (`libs/imported/gs_*`) is relicensed to GPL-3.0-or-later by its copyright holder; upstream Gridding Studio is licensed separately.
- Binaries are GPL-3.0 because Qt Charts is GPL-3.0-only. Package notices updated; the package now ships `licenses/NOTICE.txt`, and the Gridding Studio licence is `licenses/GriddingStudio-LICENSE.txt`.

## port/macos (branch, not tagged)

- macOS port (Apple Silicon, macOS 26.2): Apple clang 17, Homebrew packages and gfortran 16, Qt 6.8.3; `macos-clang` preset; AGL dropped from Qt's OpenGL link on SDKs without it; `GeostatWorkbench.app` bundle; Qt-only deployment, ad-hoc signed bundle, `.tar.gz` package; `tools/package_smoke.sh` on macOS ([docs/dev/macos.md](docs/dev/macos.md)). E15, E19, E33 closed.
- VarioWin auto-fit: a Levenberg-Marquardt run that cannot lower its cost any more at a vanished gradient now reports converged (found through arm64 FMA contraction; GW-ADAPT).
- The Boost.Math special-function path is checked against reference values on every platform.
- Tests: Windows 1395, Linux 1390, macOS 1390 (C and de_DE locales).

## m11.1 (2026-12-29)

- LNK1235 root cause proven (E45): a `link.exe` 14.52.37032 incremental-link bug; the `.ilk` caches each library's size, and a grown, re-archived library then reads as corrupt. Deterministic, unrelated to load, Defender or concurrency.
- `/INCREMENTAL:NO` kept, with a configure-time guard against incremental linking on a 14.5x linker (`test_gw_no_incremental_guard`); the delete-before-archive step and the LNK1235 retry launcher (D45) removed (D50).
- Minimal reproduction for a Microsoft report: `tools/repro/lnk1235/`.
- Tests: Windows 1394, Linux 1389.

## m11 (2026-12-29)

- Indicator kriging: service kind `indicator_kriger` with `native.ik3d` (default) and `gslib.ik3d` behind one request; one probability band per cutoff; Analysis > Indicator kriging…, `gwb ik` (D46).
- Coordinate reference systems on datasets and grids, as a label: import, export, inheritance by results, Set CRS…, `gwb data set-crs` (D47).
- Surfer-compatible options in the gs_gridding copy (RBF, minimum curvature, natural-neighbour blanking, search boundary and ties); natural-neighbour cell clipping, DXF and BLN readers fixed by default; block drift row with the Surfer rule; `gs.min_curvature` `use_outside_data` removed (D48).
- GSLIB outputs outside GeoEAS imported where the layout is determined: dual3d, fluvsim, anneal (D49).
- LNK1235 mitigation: `/INCREMENTAL:NO` for MSVC links (D50).
- Deterministic parallel_for cancel test, load-tolerant perf tests; locale-independent run notes.
- Tests: Windows 1394, Linux 1390 (C and de_DE locales).

## m10 (2026-12-28)

- Linux port: GCC 13 + gfortran 13 on Ubuntu 24.04 (WSL 2), `linux-gcc` and `asan` presets, `.tar.gz` package, USGS DEM reader, cokb3d `nsec = 0` fix ([docs/dev/linux.md](docs/dev/linux.md)).
- Leftovers round 1 (D28–D37): `.par` import, GDAL vector and grid import, Gridding Studio 2D methods as interpolator services, `gwb vario` / `gwb fit`, Studio worker threads, user-guide screenshots, stress label.
- Leftovers round 2 (D38–D45): GSLIB grid inputs, `when` in `.par` sequences, external drift and LVM kriging, staged simulations, LMC and cokriging (`native.cokrige3d` / `gslib.cokb3d`, `gwb cokrige`, `gwb lmc fit`).
- Tests: Windows 1330, Linux 1326 (C and de_DE locales).

## m9 (2026-12-28)

- Fixes for the external Gemini Neon bug review of m8: 76 findings fixed in rounds n1 (GSLIB/CLI/binder), n2 (engines/estimation) and n3 (model/UI); one locale-independent number formatter (N-18) ([docs/review/](docs/review/README.md)).

## m8 (2026-12-28)

- Fixes for the Fable integration review of m7: round A (GSLIB importers, exporters and exchange rules), B (`gslib.*` engine services, project settings), C (per-part dependencies, re-run, Studio runs); D27 (kb2d refuses dipping models).
- Tests: 1138.

## m7 (2026-12-28)

- Decisions D21–D26 applied: GPL accepted for Qt Charts and CGAL, FLUVSIM under the GSLIB licence, Qt licence texts in the package, no push until tested.
- Product gaps: CSV import, CrossValidation view, GSLIB postsim import as grids, `.gwpz` menu entries, re-run of stale results, GSLIB binding options.
- Surfer block-kriging rule in the Krige dialog and `gwb krige --block-rule`.

## m6 (2026-12-28)

- All waves (0–4) merged: wave-4 validation report, Surfer three-way comparison, packaging, user and developer guides.
- Clean `msvc-local` build, 1052 tests; ZIP package smoke test 5/5 on a clean `PATH`; provenance 711 entries, 0 problems.

## Integration milestones (2026-12-28)

- `i3` (`contracts-v4`): wave 3 (native SGSIM/SISIM, reproduction checks, 3D view); all four links.
- `i2` (`contracts-v3`): wave 2 (WS7b, WS8, WS9, WS10); links 1 and 3 in GUI and headless, link 2 for gamv/varmap; 990 tests.
- `i1` (`contracts-v2`): wave 1 merged; 910 tests.
- `contracts-v1`: wave 0, contracts C1–C7 and the skeleton.
