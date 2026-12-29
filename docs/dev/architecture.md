# Architecture

The design is in [../plan.md](../plan.md) §2–§5. This page was written at tag `i3` (contracts `contracts-v4`) and updated for `m11.1`; the decisions after I3 (D27–D50 in [../decisions.md](../decisions.md)) give the detail of later changes.

## Libraries and dependency order

```text
libs/imported/
  gs_core ─┬─ gs_expr ─┐
           ├─ gs_geom ─┴─ gs_gridding           (Gridding Studio, namespace gs::)
           └─ gs_crs, gs_mathtext ─ gs_io
  vw_core, vw_io, vw_gui                         (VarioWin, namespace vw::)
  wg_core (Qt Core), wg_gui (Qt Widgets/Charts)  (WinGslib, global classes)

libs/gw_model    gs_core, nlohmann_json              Qt-free
libs/gw_engines  gw_model (+ gs_gridding, vw_core)   Qt-free
libs/gw_estim    gw_engines, gw_model, Eigen         Qt-free
libs/gw_gslib    gw_model, gw_engines, wg_core       Qt Core
libs/gw_app      gw_model, gw_engines (+ gw_estim, gw_gslib when built)
libs/gw_ui       gw_model, gw_engines, Qt Widgets/Charts (+ wg_gui, vw_gui, gw_gslib, gw_estim, gw_app)

apps/gwb         gw_app, gw_gslib                    Qt Core only (gw_app links gs_io → GDAL, E-G-8)
apps/workbench   gw_ui
```

`libs/CMakeLists.txt` adds them in this order. Rules:

- `gw_model` depends only on `gs_core` and nlohmann_json. Nothing under `libs/imported` depends on a `gw_*` library.
- Only `gw_ui` and the GUI link Qt Widgets or Charts. `gwb` links Qt Core because `wg_core` uses `QString`, `QVariantMap` and `QProcess`.
- `gw_engines` cannot call `gw_estim` or `gw_gslib`. That is why `gw_app` exists: it registers every service in one call.
- Copied code keeps its namespaces and types. Adapters in `gw_engines` and `gw_gslib` convert at the boundary; callers never see `gs::gridding::VariogramModel` or `vw::Dataset`.

What each library holds:

| Library | Content |
|---|---|
| `gw_model` | Object ids, `Dataset`, `GridDef`/`Grid`/`GridStack`, experimental variograms, `VariogramModel` and its containers, results (`DeclusterResult`, `CrossValidation`, `ReproductionCheck`), `RunRecord`, `Project` (commands, undo, events, staleness, run log), `.gwproj` persistence, GeoEAS codec, CSV point import (`csv.hpp`, m7), converters to/from GSLIB, `.par` variogram blocks, `.vwproj` import, `model_curve` |
| `gw_engines` | `services.hpp` (contract C4), the `ServiceRegistry`, adapters `gs.*` (polar grid, Powell, 2D kriging) and `vw.*` (directional, LM, declustering, normal score + back-transform), `native.gridded` and reproduction checks (`src/gridded`), GS/VarioWin model converters |
| `gw_estim` | `native.krige3d` (incl. drift, external drift, LVM), `native.cokrige3d`, `native.ik3d`, neighbour search, covariance, `native.sgsim`, `native.sisim`, `postsim` (`src/sim`) |
| `gw_gslib` | Roles (contract C5, incl. `grid_inputs`), operation loading, `Binder`, `RunOrchestrator`, output importers, `gslib.*` services (gamv, varmap, kt3d, cokb3d, ik3d, sgsim, sisim) |
| `gw_app` | `register_all_services`; wave 4: `grid_builder.hpp` (GridDef from a data extent), `native_ops.hpp` (declustering, normal score, back-transform, kriging, cross-validation and grid definitions as single undoable commands + `commit_native` run records), `grid_export.hpp` (GeoEAS, Surfer .grd, GeoTIFF, .asc, .vtk through gs_io); `rerun.hpp` (producing run of a stale object, re-run plans, recorded parameters → jobs, synchronous re-run for gwb; the GUI's `gw_ui/src/rerun/` drives the threaded runners and `gslib::prepare_rerun`) |
| `gw_ui` | Shell (`MainWindow`, `Session`, project tree, settings incl. the GSLIB folder, GeoEAS import), Variogram Studio, GSLIB Toolbox, chart views, Krige dialog (std-dev convention, cross-validation), Simulate/Postsim dialogs, reproduction panel, 3D view; wave 4 `src/data/`: `DataTools` (Data menu) with the grid definition, declustering, normal-score, back-transform and indicator-model-set dialogs and grid export; m7: CSV import dialog (`data/csv_import`), `charts/cross_validation_view` (CrossValidation objects), File → .gwpz open / packed copy |

## Contracts C1–C7

The contracts are the headers and documents every workstream compiles against. They are tagged together; the last tag is **`contracts-v4`** (I3). Later changes were additive and are named in the code and docs without a tag: contracts-v5 (dependency parts, review UI H1, [../gwproj-v1.md](../gwproj-v1.md)), the leftovers-round additions (`Interpolator`, `Cokriger` service kinds, `run_notes()` on variogram engines, D29, D43) and `IndicatorKriger` (D46); `.gwproj` object schemas bumped with migrations (for example `dataset` and `grid` schema 2 for the CRS, D47). Changes go through a contract change request ([../plan.md §8.4](../plan.md#84-coordination-rules)): additive changes get a new tag at once, breaking changes wait for an integration milestone.

| # | Contract | Files |
|---|---|---|
| C1 | Core types | `libs/imported/gs_core/**` (`Result`, `Error`, `JobContext`, `ICommand`), `libs/gw_model/include/gw/model/ids.hpp` |
| C2 | Session model | `gw/model/dataset.hpp`, `grid.hpp`, `experimental.hpp`, `results.hpp`, `run_record.hpp`, `project.hpp`, `geoeas.hpp`, `model_curve.hpp` |
| C3 | Unified variogram model | `gw/model/variogram.hpp`, `gw/model/convention/convert.hpp`, `gw/model/convention/par_variogram.hpp` |
| C4 | Service interfaces | `libs/gw_engines/include/gw/engines/services.hpp` |
| C5 | Schema grammar and roles | [../schema-grammar.md](../schema-grammar.md), `schemas/README.md`, `schemas/bindings.schema.json`, `libs/gw_gslib/include/gw/gslib/roles.hpp` |
| C6 | Project format | [../gwproj-v1.md](../gwproj-v1.md), `gw/model/persistence.hpp` |
| C7 | Build conventions | `cmake/gw_helpers.cmake`, root `CMakeLists.txt`, `tests/CMakeLists.txt` |

Contract history:

| Tag | Milestone | Main changes |
|---|---|---|
| `contracts-v1` | wave 0 | First version of C1–C7 |
| `contracts-v2` | I1 | `par_variogram.hpp` public; `require_unit_sill` / `rescale_to_unit_sill`; `StalenessChanged`; `runs_root()` for unsaved projects; `LagBin::pairs` = distinct pairs |
| `contracts-v3` | I2 | Events after undo-stack update; `finish_run(RunCompletion)` with exit code and notes; `IEstimator::run_notes()`; `cross_validate(..., const GridDef*)`; `IVariogramMapEngine`; `model_curve`; `gw_app` |
| `contracts-v4` | I3 | `ISimulator::run_notes()`; new `SimParams` fields; `ReproductionCheck::realizations` (`.gwproj` `reproduction_check` schema 2) |

Details per version: [../conventions.md §6b, §6c](../conventions.md#6b-runs-services-and-curves-contracts-v3-i2). `tests/contracts/` compiles every contract header and instantiates the types (`test_contracts_headers`, `test_contracts_v3`, `test_contracts_v4`).

Two public headers live outside an `include/` directory: `libs/gw_engines/src/gridded/include/gw/engines/gridded.hpp` and `reproduction.hpp` (exported by `libs/gw_engines/CMakeLists.txt`; open decision E-WS12-2).

## The project model

`gw::Project` (`gw/model/project.hpp`) is the only shared state.

- **Objects** have a random UUID, a kind (`ObjectKind`), a name, a revision and a list of dependencies `(id, revision)`. An object is stale when a dependency's revision has moved on.
- **Writes go through commands** (`add_object`, `replace_object`, `remove_object`, `rename_object`, `set_binding_override`, macros) executed by `Project::execute`, so every edit is undoable. One command delivers one batch of `ChangeEvent`s, after the undo stack is updated.
- **Runs** are an append-only log: `begin_run` → `finish_run(RunCompletion)`. They are not undoable.
- **Threading:** the project is changed on the UI thread only. Jobs take snapshots of their inputs and post results back as commands. Services never touch a `Project`; `IOperation` is split into prepare (UI) → compute (worker) → commit (UI).
- **Seeds:** `Project::next_seed()` gives odd, distinct seeds; they are stored with the project and in each run record.

The GUI wraps the project in `gw::ui::Session` and adapts its events to a Qt signal (`ProjectEvents`).

## Services registry

`gw::engines::ServiceRegistry` maps a stable id to a factory. Kinds: `ExperimentalEngine`, `VariogramMapEngine`, `VariogramFitter`, `Declusterer`, `Transform`, `Estimator`, `Cokriger`, `IndicatorKriger`, `Interpolator`, `Simulator`, `Operation` (no implementation, D28). Each service has a title and may be the default of its kind.

`gw::app::register_all_services(registry, options)` (`libs/gw_app`) calls:

| Function | Library | Registers |
|---|---|---|
| `engines::register_engine_services` | gw_engines | `gs.polar_grid`, `gs.polar_grid.map`*, `gs.powell`*, `gs.kriging2d`, `vw.directional`*, `vw.lm`, `vw.declus.cell`*, `vw.declus.polygon` (with GEOS), `vw.nscore`*, `native.gridded`; interpolators `gs.idw`*, `gs.shepard`, `gs.min_curvature`, `gs.rbf`, `gs.natural_neighbour`, `gs.nearest_neighbour`, `gs.moving_average`, `gs.polynomial`, `gs.local_polynomial`, `gs.triangulation` |
| `estim::register_estim_services` | gw_estim | `native.krige3d`*, `native.cokrige3d`*, `native.ik3d`* |
| `estim::register_sim_services` | gw_estim | `native.sgsim`*, `native.sisim` |
| `gslib::register_gslib_services` | gw_gslib | `gslib.gamv`, `gslib.varmap`, `gslib.kt3d`, `gslib.cokb3d`, `gslib.ik3d`, `gslib.sgsim`, `gslib.sisim` |

`*` = default. Since wave 4 `vw.directional` and `native.krige3d` are the defaults of their kinds too (E-G-1); the Variogram Studio still starts from the `vario/engine` setting. Registering twice is harmless. `gwb services` prints the result.

No `IOperation` is implemented yet and `schemas/native/` does not exist: native algorithms are reached through the typed interfaces (by the GUI dialogs and tests), not through schema-described operations.

## GSLIB path

`gw_gslib` turns a schema into a run:

1. `load_operation` / `find_operation` read a schema (WinGslib grammar plus `backend` and `bindings`).
2. `Binder::bind` fills role fields from a `BindingContext` (normally `BindingContext::from_active(project)`), converting the model with `gw/model/convention/convert.hpp`. It returns values, bindings, warnings and refusals.
3. `RunOrchestrator::prepare` (UI thread) stages a short directory, exports GeoEAS data and `.trn` tables, writes the `.par` and calls `begin_run`. `execute` runs the process on any thread (stdout and stderr merged). `complete` (UI thread) checks and imports the declared outputs and calls `finish_run`. `run()` does all three.
4. Importers turn outputs into objects (`points`, `transform_table`, `grid`, `realizations`, `experimental`, `varmap`, `model_curve`).

Inputs other than the dataset and the `.trn` table: since m7 a `realizations` binding writes a `GridStack` (`BindingContext::realizations_input`, from `from_active`: the newest stack) as the GSLIB realizations file of `postsim` / `postsim2`; the stack's `GridDef` is the geometry of their grid output, whose bands get the native postsim names (`importers::postsim_band_names`).

A run succeeds when every declared output exists and parses; the exit code is informative.

## The four links

The fusion's requirement (decision "Links") is that the parts pass values to each other directly.

| Link | What | Where it happens | Test |
|---|---|---|---|
| 1 | A model fitted in the Variogram Studio fills the variogram section of every GSLIB form, and forms re-bind when it changes | `Binder` (variogram role, four shapes), `BoundFormWidget` re-binding on `ProjectEvents` | `tests/links/test_links_ws8*.cpp`, `tests/unit/gw_ui/i2` |
| 2 | GSLIB outputs (gamv, varmap, realizations) open in the Variogram Studio and in checks | importers → `ExperimentalVariogram` / `VariogramMap` / `GridStack`; reproduction checks with `native.gridded` | `tests/links/ws12/test_link2_realization_reproduction.cpp`, `tests/links/test_links_i3.cpp` |
| 3 | Shared data: declustering weights and normal-score tables are used by every form; one project holds the Studio session and the GSLIB runs | `WeightSet` and `TransformTable` on the dataset; data and transform roles | `tests/links/test_links_i1.cpp`, `test_links_ws8` |
| 4 | Gridding uses the same model; GSLIB grids are normal grids | `gs.kriging2d` (exact horizontal section), `native.krige3d`, kt3d through link 1; importers produce `Grid` | `tests/links/ws12/test_link4_krige_and_open_gslib_grid.cpp`, `test_links_i3` |

All 15 tests with label `links` pass on the `msvc-local` build (checked for this guide).
