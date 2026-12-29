# Testing

Tests are registered with CTest. New code uses Catch2 (`gw_add_catch2_test`, one CTest test per test case); imported Qt code keeps QtTest (`gw_add_qt_test`). Both helpers are in `cmake/gw_helpers.cmake` (contract C7). Test names follow `test_<area>_<topic>.cpp`.

At tag `m11.1` the `msvc-local` build has 1394 tests and the Linux `linux-gcc` build 1389 (`ctest -N`; the difference is listed in [linux.md](linux.md#5-tests)), all passing.

## Running

From the build directory, with Qt's `bin` on `PATH` (UI tests prepend it themselves):

```bat
ctest --preset msvc-local                       :: everything, 8 jobs
ctest -L "unit|imported" -j8                    :: the per-PR gate of plan §8.4
ctest -L links -j4                              :: the four links
ctest -L oracle                                 :: offline oracle fixture check
ctest -LE gslib_live -j8                        :: everything that needs no GSLIB executables
ctest -R test_gui_i3_workflow --output-on-failure
```



### MSVC: no incremental linking

Executables and DLLs link with `/INCREMENTAL:NO` (`GW_LINK_NO_INCREMENTAL`, decision D50). `link.exe` 14.52 has an incremental-link bug: after a static library is re-archived and grows, an incremental relink can report `LNK1235: corrupt or invalid COFF symbol table` on a valid library, because the `.ilk` caches the old library size. The failed link deletes the `.exe` and `.ilk`, so a rebuild "fixes" it. With a 14.5x linker, configure stops if `/INCREMENTAL` is requested anywhere; `test_gw_build_graph` checks every link edge and `test_gw_no_incremental_guard` checks the guard. A build tree configured before m11.1 still links incrementally: re-run CMake. Minimal reproduction: `tools/repro/lnk1235/`.

## Labels

| Label | What |
|---|---|
| `unit` | Unit tests of new and imported code |
| `imported` | The sources' own tests (`tests/imported/`), added automatically by `gs_add_catch2_test` for Gridding Studio tests |
| `oracle` | Offline check of the GSLIB oracle fixtures (`tests/oracle`) |
| `gslib_live` | Runs the GSLIB executables |
| `parity` | Native code against GSLIB oracle fixtures or against Gridding Studio (`tests/parity/kriging`, `tests/parity/sim`) |
| `links` | End-to-end tests of the four links (`tests/links`, `tests/links/ws12`, some GUI tests) |
| `ui` | Qt Widgets tests, offscreen |
| `stress` | Long-running tests: repeated save/open cycles, large grids and data sets, many realizations (`test_gw_model_stress`, `test_gui_i3_workflow`) |
| `perf` | Wall-clock benchmarks of the imported Gridding Studio tests (T-011 Grid Math on 10M cells, T-019 batch reprojection of 1M points). They run `RUN_SERIAL` (never beside other tests of a `ctest -j` run) and their check is load-tolerant (`tests/imported/gridding/timing_budget.hpp`): best of several runs, passing within the absolute budget or within a fixed factor of a reference workload measured interleaved with them, so another build on the machine does not fail them. `ctest -LE perf` skips them; `GS_TIMING_BUDGET_SCALE` scales both limits |
| `docs` | The user-guide screenshots are generated and checked (`docs_screenshots`, `docs_screenshots_check`) |

Finer labels mark the area: `gridding`, `gs_core`, `gs_crs`, `gs_expr`, `gs_geom`, `gs_gridding`, `gs_io`, `gs_mathtext`, `charconv`, `gw_engines`, `gw_estim`, `geostat` (statistical ensemble tests).

### Stress tests

`gw_add_catch2_test(... STRESS)` and `gw_add_qt_test(... STRESS)` add the label `stress` (plan §8.5 names it among the CTest labels). Decision: stress tests stay in the default `ctest` run, so the full run before a merge exercises them, but they carry no `unit` label and are therefore outside the per-PR gate `ctest -L "unit|imported"`. Keep each one under about a minute on a release build. `ctest -LE stress` skips them; `ctest -L stress` runs only them. `test_gw_model_stress` reads `GW_STRESS_SCALE` (an integer, default 1) and multiplies its cycle count and data sizes by it, for an occasional longer soak run:

```bat
set GW_STRESS_SCALE=10
ctest -L stress --output-on-failure
```

## Test directories

| Directory | Content |
|---|---|
| `tests/contracts` | Compiles every contract header; `test_contracts_v3`, `test_contracts_v4` check the additive changes |
| `tests/unit/<lib>` | Unit tests per library: `gw_model` (session, persistence, crash safety, undo property test, variogram model and converters), `gw_engines`, `gw_engines_gs`, `gw_estim`, `gw_gslib`, `gw_ui` |
| `tests/imported/{gridding,variowin,wingslib}` | Migrated tests of the sources, including one `test_schema_<program>` per GSLIB schema and the schema-bindings check |
| `tests/oracle` | GSLIB reference outputs and their manifest |
| `tests/parity` | Native kriging and simulation against the oracle |
| `tests/links` | Links 1–4, headless and GUI |
| `tests/apps` | `--self-test` of both applications (`app_gwb_self_test*`, label `unit`; `app_gui_self_test*`, label `ui`, offscreen, one with the sample project) and `licenses_qt_attributions_current` (the committed Qt attribution file matches the Qt SBOMs) |
| `tests/data` | Small shared inputs (owned by WS2 for GSLIB data, the lead for everything else) |

## Package smoke test

After `cmake --build <build> --target package`, `tools/package_smoke.ps1 -BuildDir <build>` unpacks the ZIP and runs, on a PATH that holds only the Windows directories: `gwb services`, `gwb gslib list`, `gwb gslib run kt3d` on the sample project, `gwb self-test`, and `GeostatWorkbench.exe --self-test <copy of the sample project>` with `QT_QPA_PLATFORM=offscreen` (exit code exactly 0; every DLL it loaded, listed through `GW_SELF_TEST_MODULES`, must come from the package or `C:\Windows`). It also checks `licenses/`: the LGPL-3.0 and GPL-3.0 texts in `licenses/Qt/`, `licenses/Qt/THIRD-PARTY-ATTRIBUTIONS.txt` for the Qt version of `Qt6Core.dll`, the CGAL GPL text, and that `THIRD-PARTY-NOTICES.txt` names the GPL parts and contains no "OPEN ITEM". The exit code is the number of failed checks.

On Linux, `cpack -G TGZ` in the `linux-gcc` build makes the `.tar.gz`, and `tools/package_smoke.sh` runs the same checks under `env -i` (shared objects must come from the package or the system library directories, Qt and the libraries in `lib/` from the package); see [linux.md](linux.md#8-package-targz).

### Missing DLLs and loader dialogs

Every test gets Qt's `bin` and the vcpkg `bin` prepended to `PATH` by the build (`gw_runtime_dll_dirs` in `cmake/gw_helpers.cmake`: Catch2 discovery through `DL_PATHS`, `gw_add_qt_test`, and `gw_apply_test_runtime_env()` for every other `add_test`), so ctest does not depend on the caller's `PATH`. Without that, Windows stops a program that cannot find a DLL (for example `Qt6Charts.dll`) with a modal "System Error" dialog that blocks the run until someone clicks it. Run ctest, the applications and scripts that start them through `tools/run_noerrbox.ps1` (`powershell -File tools\run_noerrbox.ps1 ctest --test-dir <build> ...`): it calls `SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX)`, which child processes inherit, so a missing DLL ends the program with exit code `0xC0000135` (-1073741515), reported as "missing DLL". `tools/package_smoke.ps1` sets the same mode itself and names loader exit codes in its results. Such a failure is an environment error: fix the environment, never skip or disable the test.

## Oracle fixtures

`tests/oracle/v1/` holds outputs of the pinned GSLIB programs (ifx 2025.3, Windows, serial) with a manifest: the build description, the source tree hash, and per case the `.par`, inputs and outputs with SHA-256. Native code is tested against them (declustering, normal scores, back-transform, gamv, varmap, vmodel, kb2d, kt3d, cokb3d, ik3d, sgsim, sisim, postsim, lusim). See [../../tests/oracle/README.md](../../tests/oracle/README.md).

```sh
python tools/generate_gslib_oracle.py check                          # ctest -L oracle
python tools/generate_gslib_oracle.py live --bin <gslib bin dir>     # regenerate and compare
python tools/generate_gslib_oracle.py generate --bin <gslib bin dir> # rewrite fixtures (WS2 only)
```

The live comparison accepts one unit in the last printed digit and 1e-4 relative for summaries; it is also the Windows-ifx = Linux-ifx determinism gate. Fixtures are generated only by `tools/generate_gslib_oracle.py`; never edit them by hand.

Tolerances in parity tests: native kriging matches kt3d at print precision except at neighbour ties on the max-data boundary (the GSLIB tie order is available through `Krige3DOptions::tie_order` for parity tests). Native SGSIM/SISIM are compared as ensembles at statistical bounds, not value by value (decision D11).

## Live GSLIB tests

Tests that run GSLIB executables need them at configure time:

```bat
cmake --preset msvc-local -DGW_GSLIB_BIN_DIR=C:/path/to/gslib/bin
```

CMake turns this into `GW_GSLIB_RUNTIME_DIR` and passes it to the tests. Without it, `oracle_gslib_live` exits with 77 (reported as skipped) and the Catch2 live tests call `SKIP("GSLIB executables not available")`. `tests/unit/gw_gslib/fake_gslib.cpp` builds a fake executable for orchestrator tests that must not depend on GSLIB.

`test_golden_par_roundtrip` is always skipped: it needs the proprietary Statios tree (E20).

## Offscreen UI tests

`gw_add_qt_test` sets `QT_QPA_PLATFORM=offscreen` on every Qt test, so UI tests need no display. `tests/unit/gw_ui/CMakeLists.txt` adds `gw_ui_add_test(<name> SOURCES ...)`, which links `gw_ui`, adds the label `ui`, defines `GW_REPO_ROOT` and `GW_TEST_WORK_DIR`, and prepends Qt's `bin` to `PATH`.

GUI tests drive the real widgets: `MainWindow` with `setInteractive(false)` (no message boxes), the project tree's context-menu actions, dialog setters, and `QWidget::grab()` to check that views paint. Examples:

- `tests/unit/gw_ui/i2/test_gui_workflow.cpp`: declus → nscore → Studio variogram and fit → kt3d on `cluster.dat` (GSLIB live).
- `tests/unit/gw_ui/i3/test_gui_i3_workflow.cpp`: declus → nscore (native, through the session) → variogram → fit → native SGSIM ×20 → reproduction check → postsim E-type → 3D view → save and reopen. Needs no GSLIB executables.

The 3D view uses QPainter, not OpenGL, so it renders offscreen.

## User-guide screenshots

The images in `docs/user/images/` are written by `gw_doc_screenshots` (`tools/doc_screenshots/`), offscreen: it builds the main window as the application does, opens a copy of the sample project `cluster-kt3d.gwproj` (or imports `cluster.dat` when no project is given), computes the Studio variogram and map (the sample model's sills are scaled to the variogram), krigs natively, runs normal scores and a 10-realization native SGSIM, and grabs each page with `QWidget::grab()` as a palette PNG (10-30 KB each, nine images, under 200 KB in all). No GSLIB executables are needed. On Windows the tool points the offscreen platform's FreeType font database at `%WINDIR%\Fonts` (`QT_QPA_FONTDIR`) and uses Segoe UI 9 pt; without that every glyph is a box. To refresh the committed images after UI changes, build the tool and the sample project and run, from the repository root:

```bat
cmake --build <build> --target gw_doc_screenshots gw_sample_project
set QT_QPA_PLATFORM=offscreen
set PATH=<Qt>\bin;<vcpkg_installed>\x64-windows\bin;%PATH%
powershell -File tools\run_noerrbox.ps1 <build>\bin\gw_doc_screenshots.exe docs\user\images <build>\packaging\samples\cluster-kt3d.gwproj
```

The ctest `docs_screenshots` (labels `docs;ui`) runs the same tool into `<build>/tests/apps/work/doc_screenshots`, and `docs_screenshots_check` (label `docs`) checks that every PNG exists and is a non-empty PNG, so the tool does not rot: `ctest -L docs`. A new screenshot is a new `shots.save()` call in the tool, a name in `GW_DOC_SCREENSHOT_NAMES` in `tests/apps/CMakeLists.txt` and a reference from `docs/user/*.md`.

## Schema checks

```sh
python tests/imported/wingslib/check_schema_bindings.py schemas
```

Validates every `bindings` block against `schemas/bindings.schema.json` and checks field names (CTest `wingslib_schema_bindings`; reports "skipped" with exit code 4 when the Python `jsonschema` package is missing). At `i3`: "bindings: 58 schemas checked (jsonschema + names), 0 problems".

## CI

`.github/workflows/ci.yml` builds, tests, packages and smoke-tests the Workbench on Windows (MSVC, GSLIB with ifx), Linux (GCC 13, GSLIB with gfortran) and macOS (Apple clang, Homebrew gfortran), plus a provenance check. Every large input (vcpkg binaries, Qt, ifx, apt and Homebrew packages) comes from a cache; `cache-keep-warm.yml` keeps the caches from expiring. Design, cache sizes and security rules: [ci.md](ci.md). Linux and macOS are also verified locally ([linux.md](linux.md), [macos.md](macos.md)).
