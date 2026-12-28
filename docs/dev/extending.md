# Adding engines, estimators and GSLIB schemas

Read [architecture.md](architecture.md) first. Every step below follows the contracts at `contracts-v4`; anything that changes a contract file needs a contract change request ([../plan.md §8.4](../plan.md#84-coordination-rules)).

## Rules for new service code

- C++23, namespace `gw::<lib>`, files `snake_case`.
- Public boundaries return `gw::Result<T>` (from `gs_core`) and take a `JobContext&`: report progress and return `ErrorCode::Cancelled` promptly once `is_cancelled()`.
- Services are pure functions of their arguments (snapshots). They never touch a `Project` and may run on a worker thread.
- Unsupported options return `gw::not_implemented(...)` (`gw.not_implemented`), never a silent approximation. Conventions applied, options ignored and approximations go into run notes.
- Follow [../conventions.md](../conventions.md) for angles, ranges (`Structure::length` is the formula's A, not the practical range), nuggets and grid order.
- Code translated from GSLIB Fortran carries the Stanford notice (see [provenance.md](provenance.md)).

## Add an experimental engine, fitter, declusterer, transform or variogram-map engine

1. **Implement the interface** from `gw/engines/services.hpp` (`IExperimentalEngine`, `IVariogramFitter`, `IDeclusterer`, `ITransform`, `IVariogramMapEngine`) in the owning source directory, for example `libs/gw_engines/src/<area>/`. `id()` returns a stable dotted id: `gs.*` for Gridding Studio adapters, `vw.*` for VarioWin, `native.*` for new code, `gslib.*` for GSLIB runs. Experimental and map engines report conventions and unused options through `run_notes()` (as estimators do); the Variogram Studio shows them and copies them into the run record. They run on a worker thread there: poll `JobContext::is_cancelled()`.
2. **Register it** in that area's register function with `ServiceRegistry::add({id, kind, title, is_default}, factory)`. Existing functions: `register_gs_services` (`src/gs/register_gs.cpp`), `register_vw_services` (`src/vw/register_vw.cpp`), `register_gridded_services` (`src/gridded/`), all called by `register_engine_services` (`src/services.cpp`). A new register function must be called from `register_engine_services`, or, for code outside gw_engines, from `gw::app::register_all_services` (`libs/gw_app/src/services.cpp`). Only one service per kind should claim `is_default`.
3. **Id constants** in `engines::ids` are part of contract C4; a new constant is an additive contract change. A string literal id works without it.
4. **GUI:** the Variogram Studio lists every registered experimental engine (Variogram tab) and fitter (Model tab), and Tools → Settings offers them as defaults, so a new engine or fitter appears without UI changes. The Variogram Map tab lists every registered map engine (default selected). Declusterers appear in the Data → Decluster… dialog's method list only if added there (`libs/gw_ui/src/data/data_dialogs.cpp`); the Normal score and Back-transform dialogs use `vw.nscore`. The shared code path is `gw::app::prepare_declustering` / `prepare_normal_score` (`libs/gw_app`), also used by `gwb declus` / `gwb nscore`.
5. **CLI:** `gwb services` lists it.
6. **Tests:** a Catch2 test in `tests/unit/<lib>/...` with `gw_add_catch2_test(<name> SOURCES ... DEPS ... LABELS "unit;<lib>")`; a parity test against GSLIB oracle fixtures (`tests/oracle/v1`) where a GSLIB equivalent exists (label `parity`).

The variogram result type is shared (`ExperimentalVariogram`), so `LagBin::pairs` must count distinct pairs ([../conventions.md §6a](../conventions.md#6a-experimental-variograms-and-declustering-parameters-contracts-v2)).

## Add an estimator or simulator

1. Implement `IEstimator` (`run`, optionally `cross_validate` and `run_notes`) or `ISimulator` (`run`, `run_notes`). Native code belongs in `libs/gw_estim` (`src/`, `src/sim/`); adapters around copied code in `libs/gw_engines`.
2. Honour every `KrigeParams` / `SimParams` field or refuse it with `gw.not_implemented`. In particular:
   - `variance_includes_error_nugget` (default `true`, Surfer convention): add `nugget_error` to point-kriging variances; add nothing for blocks and say so in a note ([../conventions.md §3.4](../conventions.md#34-kriging-variance-and-standard-deviation-decision-std-dev));
   - 2D data (no Z column) lie on the grid's first layer `z = zmn` ([../conventions.md §4](../conventions.md#4-grids));
   - simulators: seeds from `SimParams::seed`; output must not depend on the thread count; write realizations to the given `storage` path. `estim::effective_options` shows how `SimParams` fields override simulator options.
3. Register it: `estim::register_estim_services` (`libs/gw_estim/src/krige3d.cpp`) or `estim::register_sim_services`, or a new function called from `register_all_services`.
4. **GUI:** the Krige and Simulate dialogs do *not* enumerate the registry. Their method lists are fixed (`libs/gw_ui/src/krige/krige_dialog.cpp`, `libs/gw_ui/src/sim/simulate_dialog.cpp`, enums `KrigeEngine` and `SimEngine`); a new estimator or simulator needs an entry there. The runners (`NativeKrigeRunner`, `NativeSimRunner`) create the service by id and copy `run_notes()` into the run record.
5. **Tests:** unit tests (`tests/unit/gw_estim`), parity against kt3d / GSLIB simulator fixtures (`tests/parity/kriging`, `tests/parity/sim`), and a GUI test if the dialog changes (`tests/unit/gw_ui/<area>`, label `ui`).

## Add or change a GSLIB schema binding

GSLIB programs are described by JSON schemas in `schemas/gslib/` in WinGslib's grammar plus a `bindings` block ([../schema-grammar.md](../schema-grammar.md)).

### New schema

1. Make sure the program is built: `third_party/gslib/CMakeLists.txt` lists programs as `"name|dir|sources"`. Adding one is a change to the GSLIB project.
2. Write `schemas/gslib/<program>.json`: `program`, `executable`, `title`, `invocation` (`argv` or `stdin`), `fields` and `sequence`, following the program's `readparm` routine line by line.
3. Add `bindings`: map each role to the schema's field names (`data`, `grid`, `variogram` with its `shape`, `search`, `transform`, `seed`, `count`, `cutoffs`) and declare every output under `outputs[]` with its `kind`, `grid`, `count`, `unest` and `when`. The role set, the four variogram shapes and the output kinds are closed: a new one is a change to contract C5.
4. Add a `PROVENANCE.json` entry: `schemas/gslib/` is an imported area, so every file needs one. For a schema written in the Workbench use `"source": "gslib-reborn"`, `"source_path"` = the Fortran file it was written from, empty `sha256_at_import`, `"status": "adapted"` and a note (see `schemas/gslib/iksim.json`'s entry).
5. Tests:
   - `python tests/imported/wingslib/check_schema_bindings.py schemas` validates every `bindings` block against `schemas/bindings.schema.json` and checks that every named field exists (CTest `wingslib_schema_bindings`; needs the Python `jsonschema` package, otherwise it reports "skipped").
   - Add a `test_schema_<program>.cpp` in `tests/imported/wingslib/` and the name to `_wg_live_schemas` (runs the executable) or `_wg_offline_schemas` in that directory's `CMakeLists.txt`.
   - If an output is imported, add a case to the binder/importer tests in `tests/unit/gw_gslib/`.
6. Check by hand: `gwb gslib list` shows the roles and outputs; `gwb gslib bind <program> --project <p>` prints the bound values and `.par` text; `gwb gslib run …` runs it.

### Changing an imported WinGslib schema

Edit only the `bindings` block if possible. Mark the file's provenance entry `adapted` with a `GW-ADAPT:` note (JSON has no comments, so the note in `PROVENANCE.json` is the marker).

## Add an object kind or a project-format field

Both are contract changes (C2 and C6). Within `.gwproj` version 1 only additive changes are allowed: new optional keys, or a bump of one kind's `schema_version` with a migration in `migrate_payload()` (`libs/gw_model`), as `reproduction_check` 1 → 2 did at contracts-v4.
