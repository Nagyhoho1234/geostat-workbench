# Developer guide

For people working on the Workbench code. State: tag `m11.1` (last contract tag `contracts-v4`, with additive changes after it, see [architecture.md](architecture.md#contracts-c1c7)). Tests: 1394 on Windows, 1389 on Linux at `m11.1`; on `port/macos` 1395 on Windows, 1390 on Linux and macOS.

1. [Architecture](architecture.md): libraries and dependency order, contracts C1–C7, the project model, the services registry, the GSLIB path, the four links.
2. [Extending](extending.md): adding an engine, fitter, estimator, simulator or GSLIB schema binding.
3. [Provenance and imported code](provenance.md): `PROVENANCE.json`, `GW-ADAPT`, notices, `check_provenance.py`.
4. [Testing](testing.md): labels, oracle fixtures, live GSLIB tests, offscreen UI tests.
5. [Windows](windows.md): MSVC + ifx build, presets, `/INCREMENTAL:NO`, the ZIP package.
6. [Linux](linux.md): dependencies (apt + Qt 6.8.3 from aqtinstall), the `linux-gcc` and `asan` presets, gfortran GSLIB, tests, the `.tar.gz` package.
7. [macOS](macos.md): dependencies (Homebrew + Qt 6.8.3 from aqtinstall), the `macos-clang` preset, gfortran GSLIB, the application bundle, tests, arm64 numerical notes, the `.tar.gz` package.

Background documents: [../plan.md](../plan.md) (design and parallel plan), [../decisions.md](../decisions.md) (the user's decisions), [../open-decisions.md](../open-decisions.md) (the lead's decisions and the [Still open](../open-decisions.md#still-open) list), [../validation/](../validation/README.md), [../review/](../review/README.md), [../schema-grammar.md](../schema-grammar.md), [../gwproj-v1.md](../gwproj-v1.md).

Build instructions: [windows.md](windows.md), [linux.md](linux.md), [macos.md](macos.md). GSLIB build: [../../third_party/gslib/README.md](../../third_party/gslib/README.md).

## Conventions summary

[../conventions.md](../conventions.md) is binding for all new code; this is a reminder, not a replacement.

| Topic | Rule | conventions.md |
|---|---|---|
| Coordinates | Cartesian, x east, y north, z up, data units; no unit conversion. A dataset without a Z role is 2D | §1 |
| Missing values | NaN in memory and in files; GSLIB UNEST values and trimming limits become NaN on import | §1 |
| Angles | Degrees. Model and search: GSLIB `setrot` (azimuth clockwise from north, dip positive up, plunge). Directions: GSLIB `gamv`, dip positive up (oracle `gamv_dipsign`). VarioWin and Gridding Studio angles (counter-clockwise from east) convert as `azimuth = 90° − angle` at the adapter | §2 |
| Ranges | `Structure::length` is A in the formula, not the practical range (exponential A = a/3, Gaussian A = a/√3). The UI shows practical ranges | §3.1 |
| Anisotropy | `anis1 = a_hmin/a_hmax`, `anis2 = a_vert/a_hmax` | §3.2 |
| Nuggets | `nugget_micro` (exact kriging, GSLIB `c0`) and `nugget_error` (smoothing; no GSLIB equivalent) | §3.3 |
| Std-dev | Surfer convention by default: reported point-kriging variance includes `nugget_error` (`variance_includes_error_nugget = true`); blocks add nothing (note) | §3.4 |
| Refusals | A conversion that cannot be exact returns an error with a `gw.convert.*` code, never a silent approximation | §3.5 |
| Grids | `GridDef` is GSLIB's: `(xmn, ymn, zmn)` is the center of the first cell; order x fastest, then y, z, realization; 2D = `nz = 1`; `azimuth` must be 0. 2D data lie at `z = zmn` | §4 |
| GSLIB columns | 1-based indices of the exported GeoEAS file, 0 = unused | §5 |
| Weights, transforms, seeds | Declustering weights normalized to mean 1; `TransformTable` = a `.trn` file; seeds from `Project::next_seed()` (odd, distinct, recorded) | §6 |
| Pair counts | `LagBin::pairs` = distinct pairs for every engine | §6a |
| Errors and ids | `gs::core::Error` with a dotted lower-case detail code (`gw.convert.error_nugget: …`); unimplemented = `gw.not_implemented`. Object ids are random UUID v4 | §7 |

Code and process rules ([../plan.md §8.4](../plan.md#84-coordination-rules)):

- C++23; new code in namespace `gw::<lib>`, files `snake_case`, tests `test_<area>_<topic>.cpp`.
- `Result<T>` and `JobContext` at public boundaries of new code.
- No warnings in `gw_*` code; imported code keeps its own format and warning level.
- Edits to imported code only by the owning stream, each marked `GW-ADAPT` and recorded in `PROVENANCE.json`.
- Contract headers change only through a contract change request, never inside a feature change. `.github/CODEOWNERS` names the owner of the contract files (effective once pushed, E-G-6).
- Each stream edits only the `CMakeLists.txt` files in its own directories; `vcpkg.json` belongs to WS1.
