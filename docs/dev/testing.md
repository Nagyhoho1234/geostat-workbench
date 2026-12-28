# Testing

Tests are registered with CTest. New code uses Catch2 (`gw_add_catch2_test`, one CTest test per test case); imported Qt code keeps QtTest (`gw_add_qt_test`). Both helpers are in `cmake/gw_helpers.cmake` (contract C7). Test names follow `test_<area>_<topic>.cpp`.

The `msvc-local` build has 1059 tests (`ctest -N`).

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

Verified for this guide on `C:\gw\build\msvc-local`: `ctest -L links -j4` (15 tests passed), `ctest -L oracle` (1 passed), `ctest -R contracts` (19 passed).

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

Finer labels mark the area: `gridding`, `gs_core`, `gs_crs`, `gs_expr`, `gs_geom`, `gs_gridding`, `gs_io`, `gs_mathtext`, `charconv`, `gw_engines`, `gw_estim`, `geostat` (statistical ensemble tests). The plan also names a `stress` label; no test uses it yet.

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
cmake --preset msvc-local -DGW_GSLIB_BIN_DIR=C:/gw/build/i1-gslib/bin
```

CMake turns this into `GW_GSLIB_RUNTIME_DIR` and passes it to the tests. Without it, `oracle_gslib_live` exits with 77 (reported as skipped) and the Catch2 live tests call `SKIP("GSLIB executables not available")`. `tests/unit/gw_gslib/fake_gslib.cpp` builds a fake executable for orchestrator tests that must not depend on GSLIB.

`test_golden_par_roundtrip` is always skipped: it needs the proprietary Statios tree (E20).

## Offscreen UI tests

`gw_add_qt_test` sets `QT_QPA_PLATFORM=offscreen` on every Qt test, so UI tests need no display. `tests/unit/gw_ui/CMakeLists.txt` adds `gw_ui_add_test(<name> SOURCES ...)`, which links `gw_ui`, adds the label `ui`, defines `GW_REPO_ROOT` and `GW_TEST_WORK_DIR`, and prepends Qt's `bin` to `PATH`.

GUI tests drive the real widgets: `MainWindow` with `setInteractive(false)` (no message boxes), the project tree's context-menu actions, dialog setters, and `QWidget::grab()` to check that views paint. Examples:

- `tests/unit/gw_ui/i2/test_gui_workflow.cpp`: declus → nscore → Studio variogram and fit → kt3d on `cluster.dat` (GSLIB live).
- `tests/unit/gw_ui/i3/test_gui_i3_workflow.cpp`: declus → nscore (native, through the session) → variogram → fit → native SGSIM ×20 → reproduction check → postsim E-type → 3D view → save and reopen. Needs no GSLIB executables.

The 3D view uses QPainter, not OpenGL, so it renders offscreen.

## Schema checks

```sh
python tests/imported/wingslib/check_schema_bindings.py schemas
```

Validates every `bindings` block against `schemas/bindings.schema.json` and checks field names (CTest `wingslib_schema_bindings`; reports "skipped" with exit code 4 when the Python `jsonschema` package is missing). At `i3`: "bindings: 58 schemas checked (jsonschema + names), 0 problems".

## CI

`.github/workflows/ci.yml` defines GSLIB builds (Windows/Linux ifx, macOS gfortran), C++ builds on the three platforms, sanitizers and a provenance job ([../plan.md §6.2](../plan.md#62-ci-matrix-github-actions)). **It has not been run** (open decision E9), so Linux and macOS are untested.
