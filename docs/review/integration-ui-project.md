# Integration review: UI / Project / persistence wiring

Scope: how the windows that came from the three programs (Variogram Studio from VarioWin, GSLIB
toolbox forms from WinGslib, Krige / Simulate dialogs, charts, 3D view, imports) read and write
the same `gw::Project` objects. Reviewed at local `main` (tag m7, HEAD 4b5db57). No repo code was
changed; this file is the only addition.

## How the findings were checked

Each finding says how it was verified:

- **Executed (probe Pn)**: a throwaway offscreen Qt program linked against the built libraries in
  `C:\gw\build\decisions\msvc-local\lib`, run through `tools/run_noerrbox.ps1` with
  `QT_QPA_PLATFORM=offscreen`. Source:
  `C:\Users\admin\AppData\Local\Temp\claude\s\825953667422\scratchpad\probe.cpp` (not in the repo).
  It drives `MainWindow`, the Studio tabs, the Krige / Simulate dialogs and the toolbox panels
  through their public API and prints what the Project holds afterwards.
- **Executed (gwb)**: the built `gwb.exe` on a sample project made by `gw_make_sample_project.exe`
  from `third_party/gslib/data/cluster.dat`.
- **Code reading**: not executed; the cited lines are the evidence.

No GSLIB executables were available to the probe (`GW_GSLIB_BIN_DIR` pointed to an empty folder),
so GSLIB paths were checked up to the bound form and the refusal, not through a real run.

## Summary

| Severity | Count |
|---|---|
| High | 5 |
| Medium | 10 |
| Low | 6 |

What works: the basic Link 1 path is in place. GSLIB forms bind the active dataset, grid, model,
indicator set and transform table through `gw::gslib::Binder` with convention conversion, pins and
refusals. The JSON codec covers every payload field of all 15 object kinds. Native and GSLIB runs
write their results through undoable commands with dependencies and a RunRecord. Chart and 3D
views read project snapshots, redraw on project events and are dropped when the project is
replaced. The schema loader rejects unknown field names, and every field name the Krige and
Simulate dialogs write into the kt3d / sgsim / sisim forms exists in those schemas.

---

# High

## H1. Whole-dataset staleness plus in-place dataset updates: unrelated results go stale and "Re-run all stale" never converges

**Verified:** Executed (gwb).

**Where**
- `libs/gw_app/src/native_ops.cpp:131-200` (`prepare_declustering`, `replace_object` of the dataset at 192)
- `libs/gw_app/src/native_ops.cpp:204-270` (`prepare_normal_score`, `replace_object` at 266)
- `libs/gw_gslib/src/orchestrator.cpp:734-779` (`touches_dataset`; dataset replaced at 779)
- `libs/gw_gslib/src/orchestrator.cpp:646-652, 749` (GSLIB `points` outputs become dataset columns or a `declus` weight set)
- `libs/gw_model/src/project.cpp:177` (`is_stale`: a direct dependency's stored revision differs from the current one)
- `libs/gw_app/src/rerun.cpp:197-222` (`stale_runs`)

**What is inconsistent**
Declustering weights, normal-score columns, transform-table references and GSLIB point outputs are
all stored inside the `Dataset` object, so each of these operations bumps the dataset revision.
Dependencies are recorded per object, not per column, weight set or transform. Every result that
depends on the dataset therefore becomes stale after any of these operations, including results
that never used the changed part. A GSLIB `sgsim` run with `itrans = 1` also bumps the dataset
(its `transfl` output is appended to `Dataset::transforms`), so running a simulation marks the
kriged grids and variograms of the same dataset stale.

**Failure scenario (reproduced)**
1. `gwb krige --variable Primary --service gs.kriging2d` on the sample project.
2. `gwb declus --variable Primary` → `gwb project stale` lists the kriged grid as stale, although
   kriging used no weights.
3. `gwb nscore --variable Primary --weights declus` → the DeclusterResult is stale as well.
4. `gwb project rerun-stale`, three times in a row: each pass ends with "2 object(s) still stale".
   Re-running declus bumps the dataset and stales the normal-score table; re-running nscore bumps
   it again and stales the DeclusterResult; the kriged grid is stale after every pass.

The GUI action "Re-run all stale" (`libs/gw_ui/src/rerun/rerun_tools.cpp:122-127`) makes one pass
over the same `app::stale_runs` list, so it shows the same behaviour: objects remain stale after
every click.

**Suggested fix**
- Give dependencies a part: `Dependency{id, rev, part}` with per-column, per-weight-set and
  per-transform sub-revisions, or move weight sets and derived columns into their own objects.
- Until then: do not bump the dataset when only a transform reference is appended; skip the
  replace when a re-run produces identical values; in `stale_runs`, stop after one pass over runs
  that write to their own input and report them instead of looping.

**Resolution (fix/c-project-integrity):** Fixed. Dependencies can name a part of a dataset (`column:<name>`, `weights:<name>`, roles, transforms, origin shift) with per-part revisions saved in `.gwproj`; native operations, the GSLIB orchestrator and the Krige/Simulate runners depend only on the parts they read. Re-run-stale orders runs after the producers of their parts and `gwb rerun-stale` repeats while the stale count drops. Tests: `test_model_integrity.cpp` (H1), `test_gw_app.cpp` ("rerun-stale converges"), `test_gslib_rerun.cpp`.

## H2. GridStack keeps a dangling storage path in the undo stack after the first Save As: realizations become unreadable and Save fails

**Verified:** Executed (probe P4).

**Where**
- `libs/gw_model/src/project_io.cpp:89-99, 129` (`save_to` copies the stack to `grids/<id>.gwgrid` and repoints only `m.objects`)
- `libs/gw_model/src/project_io.cpp:202-229` (`save_as`; `remove_all(scratch_root)` at 229)
- `libs/gw_model/src/commands.cpp:25-64` (`AddObject` keeps its original `value_` and re-inserts it on redo), `70-123` (`ReplaceObject` likewise)
- `libs/gw_ui/src/sim/sim_runner.cpp:173-176` (storage = `runs_root()/<run>/realizations.gwgrid`)

**What is inconsistent**
In an unsaved project the realizations are written to
`%TEMP%\geostat-workbench\unsaved-<id>\runs\<run>\realizations.gwgrid`. The first Save As copies
the file into the project, repoints the live object and deletes the scratch folder. The commands
on the undo stack still hold the old `GridStack` value with the scratch path.

**Failure scenario (reproduced)**
New project → simulate → Save As → Undo → Redo. Probe output:

```
[P4] save as: ok
[P4] storage after save: ...\p4.gwproj\grids\547e14ef-....gwgrid
[P4] after undo+redo: storage ...\Temp\geostat-workbench\unsaved-022a87fe-...\runs\probe-run\realizations.gwgrid exists=NO
[P4] read realization: .../realizations.gwgrid: not found
[P4] save: Save failed: .../realizations.gwgrid: cannot open file (gw.persist.io)
```

The stack is listed in the tree but cannot be read, and the project cannot be saved again until
the object is deleted. The same applies to undoing a re-run that replaced a stack (the old value
in `ReplaceObject` points into the removed scratch folder).

**Suggested fix**
Keep the storage path out of the value held by commands: store it relative to a root that the
Project resolves at read time (project folder or scratch root), or let `save_as` repoint the
values held by the undo stack too. As a guard, `save_to` should detect a missing storage file and
fall back to `grids/<id>.gwgrid` if it already exists. The realization file is also stored twice
after saving (`runs/<run>/` and `grids/`); one of the two should be a reference.

**Resolution (fix/c-project-integrity):** Fixed. Save As records the relocation of the scratch root and copied stack files; `ProjectAccess::insert/update` repoint GridStack storage on undo/redo, and save repoints instead of copying when the file was already moved. Test: `test_model_integrity.cpp` (H2 Save As / Undo / Redo).

## H3. Krige and Simulate dialogs silently drop the search radii (and other settings) when the engine is a GSLIB program

**Verified:** Executed (probe P6) up to the bound form; code reading for the Simulate dialog.

**Where**
- `libs/gw_ui/src/krige/krige_dialog.cpp:468-498` (`runGslib`: writes only `ktype, skmean, ndmin, ndmax, noct, nxdis, nydis, nzdis`)
- `libs/gw_ui/src/sim/simulate_dialog.cpp:465-505` (`runGslib`: `nsim, ndmax, nodmax, noct, sstrat, mults, nmult, seed, ndmin, ktype, ivtype`)
- `schemas/gslib/kt3d.json:114`, `schemas/gslib/sgsim.json:119` (`search.from = "variogram-major-structure"`)
- `libs/gw_gslib/src/binder.cpp:637-642` (`session_search` is honoured only if the context sets it)
- `libs/gw_ui/src/toolbox/gslib_toolbox_services.hpp:82` (`setContextHook` is never called in the GUI)

**What is inconsistent**
The same dialog drives three engines. With the native engines the search radii typed in the
dialog are used. With kt3d / sgsim / sisim the dialog does not forward them; the form keeps the
radii bound from the model's longest structure. The simple-kriging mean is not forwarded on the
simulation path either. The dialog also changes the project's active selection and edits the
toolbox form as side effects, and leaves earlier form values (for example `koption`) in effect.

**Failure scenario (reproduced)**
Dialog: radii 500 / 400 / 50, min 2, max 12, engine kt3d. Probe output:

```
[P6] dialog radii 500/400/50, ndmin 2, ndmax 12 -> kt3d form radius=10 radius1=10 radius2=10 ndmin=2 ndmax=12
[P6] overridden fields in the kt3d form: []
```

kt3d would run with a 10-unit search while the dialog shows 500. With sparse data most nodes stay
unestimated, or the map differs from the native result of the same dialog settings, and nothing
tells the user why.

**Suggested fix**
Put the search ellipsoid in the session (add it to `ActiveSelection` or a `SearchSettings`
object), set `BindingContext::session_search` from it (the binder already supports this), and use
`search.from = "session"` when a run is started from a dialog. Alternatively write the radii as
pinned overrides in the form and show them as such. Forward `skmean` on the simulation path.
Reset `koption` and other mode fields the dialog does not own before starting.

**Resolution (fix round B):** Fixed (services H3): one request for every engine; GSLIB runs through `gslib.kt3d`/`gslib.sgsim`/`gslib.sisim`, which map radii, angles, std-dev, tails, etc. or refuse/note them; the notes are shown in the status line. Tests: `kt3dThroughToolbox` (radii 6/4 reach kt3d), `gslibSgsimHonoursRadiiAndSillPolicy`.

## H4. "Compute" in the Variogram tab overwrites the selected variogram object with whatever variable the Studio shows now

**Verified:** Executed (probe P1).

**Where**
- `libs/gw_ui/src/vario/experimental_tab.cpp:274-360` (`compute`: variable from `studio_->variable()` at 282; `replace_object` of the selected object at 351)
- `libs/gw_ui/src/vario/experimental_tab.cpp:372-397` (`loadObject` restores lag spacing, lag count, directions, estimator, engine; not the variable, weight set or lag tolerance)

**What is inconsistent**
The object combo selects *which object is replaced*; the top bar selects *which variable is
computed*. Nothing ties the two together, and the object keeps its name. An object imported from
GSLIB `gamv` can be replaced by a native result in the same way.

**Failure scenario (reproduced)**

```
[P1] object 'Variogram Primary' head=Primary value[2]=48.8514
[P1] after variable switch: selected object still 'Variogram Primary'
[P1] after Compute: object 'Variogram Primary' head=Secondary value[2]=17.1202, objects=1
```

A model fitted to "Variogram Primary" and a reproduction check that depends on it are now marked
stale against a variogram of a different variable. The stale label tells the user to "click
Compute to refresh it", which is the action that caused the overwrite.

**Suggested fix**
Store the variable, weight set and lag tolerance in `ExperimentalVariogram` and restore them in
`loadObject`. In `compute`, replace the selected object only when dataset and variable match;
otherwise create a new object (or ask). Record the computation as a run (see M2) so that the
inputs are part of the result.

**Resolution (fix/c-project-integrity):** Fixed. Compute replaces the selected object only when its producing RunRecord has the same inputs (dataset, variable, weight set, parameters); otherwise it adds a new object. Test: `test_vario.cpp` `studioRunsRecordedAndVariableSwitch`.

## H5. Sill policy, "fold error nugget" and seed mode live in memory per program, leak across projects and disagree with the native path

**Verified:** Executed (probes P5, P18).

**Where**
- `libs/gw_ui/src/toolbox/gslib_toolbox_services.hpp:51, 91` (`BindingOptions`; `std::map<QString, BindingOptions> options_`)
- `libs/gw_ui/src/toolbox/gslib_toolbox_services.cpp:53-70`
- `libs/gw_ui/src/toolbox/toolbox_panel.cpp:66-123` (the "Binding options" group)
- `libs/gw_ui/src/toolbox/toolbox_page.cpp:22, 42-45` (one binder for the lifetime of the page; panels are dropped on project replacement, the options are not)
- `libs/gw_estim/src/sim/sgsim.cpp:83-84` (native sgsim: "used as given")
- `libs/gw_gslib/src/rerun.cpp:83-91` (a GSLIB re-run reads the policy back from RunRecord notes)

**What is inconsistent**
The sill policy is a modelling decision, but it is stored in neither the Project nor the
ParameterSet. It is kept per program name in the binder object. Three places can disagree:
the toolbox form (memory), the RunRecord notes (used by re-run) and the native engine (fixed
"as is" with a note). The Simulate dialog has no control for it.

**Failure scenarios (reproduced)**

```
[P5] project 1: sill policy 'Require a total sill of 1 (refuse otherwise)'
[P5] NEW project: sill policy 'Rescale the sills to 1 (recorded approximation)', fold error nugget=1
```

- Set "Rescale" in project A, open project B: sgsim in B rescales sills without the user having
  chosen that in B.
- Save, restart, reopen project A: the form is back at "Require"; the earlier run cannot be
  repeated from the form without setting the option again, while "Re-run" from the tree uses
  Rescale from the notes.
- Same Simulate dialog, same model (total sill 48.27, error nugget 2):

```
[P18] native.sgsim: Finished ... | notes: sgsim: total sill 48.2701 is not 1 in normal-score space; used as given
[P18] GSLIB sgsim: started=0 | ... Blocked: gw.convert.error_nugget ...
```

  The native engine runs, the GSLIB engine refuses.

**Suggested fix**
Store the options in the ParameterSet (and therefore in `.gwproj`), clear `options_` on
`projectAboutToBeReplaced`, and give native sgsim the same three-way policy with the same default.
Put the control in the Simulate dialog so that both engines use one setting.

**Resolution (fix round B):** Fixed. `ModellingSettings` in the Project (`sill_policy`, `fold_error_nugget`, `fixed_seed`, plus the two conventions), saved as the additive `settings` key of `project.json` (missing key = defaults: migration; gwproj-v1.md §2), reset by a new project. The Toolbox binding options, the new Simulate dialog controls and `gwb project settings` read/write it; `BindingContext::from_active` takes it; native sgsim applies the same three-way policy and error-nugget rule (`engines::apply_normal_score_policy`) with the same default. Tests: `test_gui_rerun:bindingOptions`/`bindingOptionsArePerProject`, `test_fix_b_requests` (settings round trip/migration, native policy), `test_gui_i3_workflow` (refusal then as-is).

---

# Medium

## M1. The Model tab does not follow the project's active model; open Krige / Simulate dialogs do not see new objects

**Verified:** Executed (probes P2, P3).

**Where**
- `libs/gw_ui/src/vario/model_tab.cpp:256-260` (`reloadCombos` follows `active().model` only on the first fill: `modelCombo_->count() <= 1`)
- `libs/gw_ui/src/vario/model_tab.cpp:210-218, 295, 500` (the tab sets `active.model` itself)
- `libs/gw_ui/src/shell/project_tree.cpp:255-277` ("Set active")
- `libs/gw_ui/src/krige/krige_dialog.cpp:184-194, 481` (`reloadChoices` at construction, on `projectReplaced` and when the dialog is opened; `runGslib` sets the active selection)
- `libs/gw_ui/src/sim/simulate_dialog.cpp:208, 482`

**What is inconsistent**
`active.model` is written by four parties (Model tab, tree, Krige dialog, Simulate dialog) but the
Model tab reads it once. The dialogs keep their own combo lists and do not listen to
`ProjectEvents::changed`.

**Failure scenario (reproduced)**

```
[P2] after tree 'Set active' B -> model tab: model A, active: model B
[P2] nugget edit in Model tab changed: A yes, B(active, bound by GSLIB forms) no
[P3] after a new model is added while the dialog stays open: 1 (project has 2); setModel(B)=not listed
```

The user sets model B active, tunes the model in the Model tab (which still edits A) and runs
kt3d from the toolbox, which binds B. Separately, a model fitted while the non-modal Krige dialog
is open cannot be chosen until the dialog is reopened.

**Suggested fix**
Make the Model tab follow `ActiveChanged` (or show clearly "editing A, active is B" with a button).
Connect both dialogs' `reloadChoices` to `ProjectEvents::changed`, keeping the current choice when
it still exists.

**Resolution (fix/c-project-integrity):** Fixed. The Model tab follows `activeChanged`; the Krige and Simulate dialogs reload their choices on object added/removed and keep the current choices. Tests: `test_vario.cpp` `modelTabFollowsActiveModel`, `test_checks.cpp` `krigeDialogListsNewObjects`.

## M2. Variogram Studio results have no RunRecord and no stored parameters

**Verified:** Executed (probe P13).

**Where**
- `libs/gw_ui/src/vario/experimental_tab.cpp:274-360`
- `libs/gw_ui/src/vario/variogram_map_tab.cpp:102-145`
- `libs/gw_ui/src/vario/model_tab.cpp:444-500` (`runAutoFit`)
- `libs/gw_app/src/rerun.cpp` (results without a producing run cannot be re-run)
- `libs/gw_ui/src/checks/reproduction_panel.cpp:440` (ReproductionCheck is added without a run as well)

**What is inconsistent**
`docs/plan.md` §2.1 says every result has provenance. Kriging, simulation, declustering, normal
score and GSLIB runs write a RunRecord; experimental variograms, variogram maps, auto-fits and
reproduction checks do not. The fit settings (weighting, maximum lag, fixed nugget, fixed angles,
fitter) exist only in the widgets.

**Failure scenario (reproduced)**
`[P13] after Compute + Auto-fit (ok): experimental=1 models=1 RunRecords=0`. After the dataset
changes, these objects are marked stale but "Re-run all stale" skips them, so a kriged grid is
re-run on a model that was fitted to the old data. After reopening the project nobody can tell
how the model was fitted.

**Suggested fix**
Route the three Studio computations through `begin_run` / `finish_run` with operations
`native.vario.directional`, `native.vario.map`, `native.vario.fit` (the `.vwproj` import already
creates ParameterSets with the first name, `libs/gw_model/src/import/vwproj.cpp:221`), and add
them to `RerunKind`.

**Resolution (fix/c-project-integrity):** Fixed. Experimental, map and fit go through `gw_app/vario_ops` (`prepare_*` + `commit_native`) with a RunRecord, bindings and stored parameters; re-run-stale repeats them; loading an object restores variable, weight set and lag tolerance from its record. Tests: `test_vario.cpp`, GUI workflow run counts.

## M3. The std-dev convention is a per-dialog choice that is not visible on the result

**Verified:** Executed (probe P15).

**Where**
- `libs/gw_ui/src/krige/krige_dialog.cpp:138-145, 274, 305-308` (`convention_box_`)
- `libs/gw_ui/src/shell/main_window.cpp:475-530` (`updateProperties` shows id, revision, stale flag, dependencies; never RunRecord `notes`, `par_text` or `parameters`)

**What is inconsistent**
The convention (Surfer: with error nugget; noise-free: without) is stored only in the RunRecord of
that run. The Grid carries band names `estimate, variance` in both cases, and the properties panel
does not show the run's parameters or notes. kt3d results are always noise-free.

**Failure scenario (reproduced)**
Two runs from the same dialog with the two conventions (model with error nugget 2):

```
[P15] grid 'Primary kriged (gs.kriging2d)' bands [estimate, variance] mean(band 2)=82.2652
[P15] grid 'Primary kriged (gs.kriging2d)' bands [estimate, variance] mean(band 2)=80.2652
```

Same name, same band names, variance differs by the error nugget. A user comparing a native grid
with a kt3d grid sees a constant offset with no explanation in the GUI.

**Suggested fix**
Make the convention a project setting (one value, shown in the dialog), record it on the Grid
(band metadata, or a band name such as `variance (incl. error nugget)`), and show RunRecord
parameters and notes in the properties panel of the run and of its outputs.

**Resolution (fix round B):** Partly fixed: the convention is one Project setting shown in the Krige dialog and used by `gwb krige`; it stays recorded per run. Band metadata on the Grid and showing RunRecord parameters in the properties panel were not done (properties panel is outside this round).

**Resolution (fix/leftovers):** Fixed. `Grid::band_notes` (band → note, stored in the .gwgrid header, additive, decision D35) carries the std-dev convention on kriged grids (GUI and `gwb`); the properties panel shows grid size, band notes and the RunRecord operation, parameters and notes for runs and their outputs. Also fixed: invalid UTF-8 in a run record no longer makes the details page throw. Tests `test_import_exchange`, `test_gui_import:runProperties`.

## M4. Native operations have no schemas and no ParameterSet; dialog settings are private state

**Verified:** Executed (probe P16) for the form part; code reading for the rest.

**Where**
- `schemas/native` does not exist (`docs/plan.md` §2.1 "one parameter grammar for everything", `docs/schema-grammar.md`)
- `libs/gw_ui/src/krige/krige_dialog.cpp`, `libs/gw_ui/src/sim/simulate_dialog.cpp`, `libs/gw_ui/src/data/data_dialogs.cpp` (search, min/max data, block discretisation, block rule, cell sizes, tails are widget values)
- `libs/gw_ui/src/toolbox/toolbox_panel.cpp:136-175` (`syncParameterSet` is called only from `run`)

**What is inconsistent**
GSLIB forms persist their values as ParameterSet objects; native dialogs do not. The dialogs are
cached for the session (`analysis_tools.cpp`), so values survive until the program closes and are
then lost. GSLIB form edits are also lost if the program is not run:
`[P16] kb2d form edited (ndmax=37), parameter sets for kb2d in the project: 0`.

**Failure scenario**
Set up a kriging search in the Krige dialog, save, reopen the project next day: the dialog shows
defaults. The earlier values exist only inside the RunRecord, which the GUI does not display (M3).

**Suggested fix**
Add native schemas (or at least a ParameterSet per native operation, written when the dialog is
applied and loaded when it opens). Create the ParameterSet for a GSLIB form on first edit, not on
Run.

## M5. GSLIB programs with gridded inputs cannot take project Grid / GridStack objects; several gridded outputs never enter the project

**Verified:** Schema audit script over all 61 files in `schemas/gslib` plus code reading.

**Where**
- Only `schemas/gslib/postsim.json:28` and `postsim2.json` bind `realizations`.
- Unbound file inputs: `gam.datafl`, `pixelplt.datafl`, `addcoord.datafile`, `trans.distin`,
  `postik.distin`, `anneal.simFile1/2`, `gtsim.infile`, `accplt.truefile/realfile`, `maps.infile`,
  `bicalib.secondaryFile`, `kt3d.extfl` and `jackfl`, `sgsim.lvmfl` / `smthfl`, `cokb3d.secfl` /
  `lvmfl`, `sisim.softfl` / `tabfl`, `sasim.histfl/secfl/datafl`, `nscore.refDistFile`, `qpplt.datafl2`.
- No output binding (stated in the schemas' `_note`): `postik`, `dual3d`, `trans`, `gtsim`,
  `anneal`, `fluvsim`, `pfsim`, `addcoord`.
- `libs/gw_gslib/src/binder.cpp:817-829` (`from_active`: `realizations_input` = the newest GridStack)
- `libs/gw_model/include/gw/model/project.hpp:115-125` (`ActiveSelection` has no Grid or GridStack)
- `libs/gw_ui/src/data/data_tools.cpp:146-185` (export exists for `Grid` only; there is no grid import in the GUI or in `gwb`)

**What is inconsistent**
Point data, models and grid definitions flow from the Project into forms; gridded results do not.
For these programs the user must export a grid to a file and type the path, and the result cannot
come back, because no import of a gridded GeoEAS file exists. A GridStack cannot be exported at
all. The postsim form always binds the most recently created stack and offers no way to choose.

**Failure scenario**
ik3d → postik: the ik3d grid is a project object, but `postik.distin` wants a file, and the postik
result is not imported. External-drift kriging (`kt3d.extfl`) with a drift grid kept in the
project needs a manual export. With two stacks in the project, the postsim form uses the newer one
even when the older one is selected in the tree.

**Suggested fix**
Add a `grid_input` / `realizations_input` binding role that writes the chosen Grid / GridStack to
the work folder; add stack and grid to `ActiveSelection` (or a picker in the form); add "Import
grid (GeoEAS, .grd)"; bind the `postik`, `gtsim`, `trans` outputs where the geometry is known from
the input object.

**Resolution (fix/a-gslib-exchange):** partly fixed (gam only): gam binds the newest GridStack as its gridded input and takes its geometry; the gam output is imported (services H1). Other gridded inputs and outputs are unchanged.

**Resolution (fix/leftovers):** Partly fixed further: gtsim, pixelplt and addcoord bind the input GridStack (Toolbox "Input GridStack" picker, newest by default) and gtsim's categorical realizations are imported as a GridStack on the stack's geometry. Still open, because they need a new C5 role for a Grid input: postik `distin`, kt3d `extfl`, sgsim `lvmfl`, cokb3d `secfl`; anneal (second input file, no geometry); outputs of postik, dual3d, trans, anneal, fluvsim, pfsim and addcoord (no geometry, or the output kind depends on the input). Tests `test_gw_gslib` [M5], `test_gw_gslib_live` [M5].

**Resolution (fix/leftovers, round 2):** Fixed (grid_inputs role, D38): kt3d extfl, sgsim/sgsim_fc lvmfl, cokb3d/newcokb3d secfl and lvmfl, postik distin, sisim_lm prmfl, sasim secfl (one layer when vertAvgFlag = 1), the anneal training image and the pfsim ccdf file take a project Grid band, GridStack realization or Dataset column (Toolbox picker, `gwb --grid-input`); the anneal/pfsim realizations and, when chosen, the trans input come from a GridStack; all are staged in grid order with a geometry check and recorded as run inputs (staleness, re-run). postik, pfsim and trans (GridStack input) results are imported on that geometry. Not imported (E18): dual3d (no header), fluvsim (stratigraphic Z), anneal (snapshot count varies). Tests: `test_gw_gslib` (test_gslib_grid_input.cpp), `test_gw_gslib_live` (cokb3d MM1, sgsim LVM, pfsim, trans), `test_toolbox_leftovers`, `test_links_leftovers_toolbox`.

## M6. Nothing in the GUI creates a CoregionalizationModel, although cokb3d / newcokb3d bind one

**Verified:** Code search (`CoregionalizationModel` is only read: tree labels, binder, `gwb --coreg`).

**Where**
- `schemas/gslib/cokb3d.json:130`, `newcokb3d.json` (`shape: "coreg-fixed"`)
- `libs/gw_gslib/src/binder.cpp:574` ("the active coregionalization model is not in the project")
- `libs/gw_ui/src/shell/project_tree.cpp:255-277` (can set one active, cannot make one)

**What is inconsistent**
The schema points to a Project type that no window can produce. The Variogram Studio fits direct
variograms only; there is no cross-variogram or LMC editor.

**Failure scenario**
A user fits primary and secondary models in the Studio and opens cokb3d: the variogram section is
unbound and all six nested structure tables must be typed by hand.

**Suggested fix**
Add a small "Coregionalization model" dialog (pick models for primary, secondary and cross terms,
check positive definiteness), like the indicator model set dialog; or hide the binding until it exists.

**Resolution (fix/leftovers, round 2):** Fixed (D42, D43): the coregionalization model is a validated LMC object (schema 2 matrices, PSD and shared-structure checks with detail codes, schema-1 migration). The Variogram Studio's Coregionalization tab computes cross variograms (`vw.directional`, `gslib.gamv`; native vs gamv rel 1.1e-6), fits the LMC (Goulard-Voltz, PSD-projected; a known 3-variable LMC recovered to 1e-4) and edits and saves sills with a PSD verdict (one undo step). Analysis > Cokriging... and `gwb cokrige` run `native.cokrige3d` / `gslib.cokb3d` (full or collocated, LMC or MM1) with re-run of stale results; `gwb lmc fit` fits from the command line. Native vs the cokb3d oracle: estimate 5.3e-5, relative variance 2.9e-6. Tests `test_model_lmc_migration`, `test_variogram_lmc`, `test_variogram_lmc_fit`, `test_parity_cokriging`, `test_gw_gslib_cokriging_live`, `test_cokrige_app`, `test_links_cokrige`, `test_gui_cokrige`.

## M7. Editing an IndicatorModelSet replaces every per-cutoff model

**Verified:** Executed (probe P8).

**Where**
- `libs/gw_ui/src/data/data_dialogs.cpp:1024-1040` (`editSet`: "rows start on the model box's choice")
- `libs/gw_ui/src/data/data_dialogs.cpp:984-1010` (`buildSet` copies model values; optional rescale to F(1−F), flag not stored)

**What is inconsistent**
The set stores copies of the models, without the ids they came from and without the rescale flag.
The edit dialog cannot show what is stored, so it shows the current combo choice in every row.

**Failure scenario (reproduced)**

```
[P8] created: per-cutoff ranges [10, 30]
[P8] after open-for-edit + OK: per-cutoff ranges [30, 30] (accepted)
```

Opening the set to look at it and pressing OK changes the models. The set records dependencies on
the models chosen in its rows (`data_dialogs.cpp:1050-1055`), so it is marked stale when a source
model changes, but the only way to refresh it is this edit dialog, which resets every row.

**Suggested fix**
Store per-row source model ids (and the rescale flag) in the set, or store references and resolve
at bind time. In edit mode keep rows as "stored model (unchanged)" unless the user picks another.

**Resolution (fix/c-project-integrity):** Fixed. Rows of an edited set start on "(stored model k)", which keeps the stored model (not rescaled again); only rows given a project model change. Test: `test_gui_w4.cpp`.

## M8. GSLIB normal-score realizations cannot be back-transformed in the Workbench

**Verified:** Code reading.

**Where**
- `libs/gw_gslib/src/orchestrator.cpp:617` (`back_transformed == false` only adds " (normal scores)" to the name)
- `libs/gw_ui/src/data/data_dialogs.cpp:742` (`BackTransformDialog` lists `ObjectKind::Grid` only)
- `libs/gw_ui/src/data/data_tools.cpp:85-89` (tree action "Back-transform…" for Grid and TransformTable, not GridStack)

**What is inconsistent**
sgsim with `itrans = 0` (or lusim) yields a GridStack in normal-score units. The unit is recorded
only in the object name, and the native back-transform accepts single grids only.

**Failure scenario**
The user renames the stack, runs Postsim on it and reads the E-type map as grades; or wants to
back-transform it and finds no dialog that accepts a stack.

**Suggested fix**
Add a `units` / `space` field (and the transform table id) to GridStack; let the back-transform
dialog accept stacks; warn in Postsim and in reproduction checks when the stack is in normal scores.

## M9. GSLIB cross-validation and jackknife results arrive as dataset columns, not as CrossValidation objects

**Verified:** Code reading.

**Where**
- `schemas/gslib/kt3d.json:115-118`, `ik3d.json` (`outfile` is `points` when `koption > 0`)
- `libs/gw_gslib/src/orchestrator.cpp:646-652, 749` (points become columns with the Variable role)
- `libs/gw_ui/src/charts/session_chart_view.cpp:363-365` (CrossValidation has charts; a column set does not)

**What is inconsistent**
Native cross-validation produces a `CrossValidation` object with its own view. The same analysis
through kt3d appends estimate / variance / error columns to the conditioning dataset, gives them
the Variable role (so they show up as variables to krige), and bumps the dataset revision (H1).

**Suggested fix**
Add an output kind `cross_validation` and map the kt3d / ik3d columns to it.

**Resolution (fix/a-gslib-exchange):** fixed: see integration-services.md H2 (output kind `cross_validation` for kt3d `koption = 1`; ik3d keeps `points` because it writes ccdf columns).

## M10. A GSLIB import that changes the dataset is two undo steps

**Verified:** Code reading.

**Where**
- `libs/gw_gslib/src/orchestrator.cpp:779` (`project.execute(replace_object(dataset))`)
- `libs/gw_gslib/src/orchestrator.cpp:833` (`project.execute(make_macro_command(label, cmds))`)

**What is inconsistent**
Native declus and nscore use one sequence command for "dataset update + result object"
(`native_ops.cpp:190-199`). The GSLIB orchestrator executes them separately.

**Failure scenario**
GSLIB nscore, then one Undo: the TransformTable object is gone but the dataset still has the
normal-score column and a `transforms` entry pointing to the removed table. One more Undo is
needed, and nothing says so.

**Suggested fix**
Put the dataset replace into the same macro (the sequence-command helper used by the native path
solves the "dependency on the new revision" problem).

---

**Resolution (fix/c-project-integrity):** Fixed. The dataset replace is pushed into the same macro as the imported results. Test: `test_gslib_rerun.cpp` ("one undo step").

# Low

## L1. Chart views ignore the project's declustering weights

**Verified:** Code reading. `libs/gw_ui/src/charts/session_chart_view.cpp:263` calls
`to_geoeas(*ds, columns_, objName)` (`charts/session_data.hpp:31`) without weights; the WinGslib
chart widgets (`libs/imported/wg_gui/src/charts/*.h`) have no weight argument.

Histogram, probability, Q-Q and P-P statistics of a dataset are unweighted even when a weight set
is active, so they differ from GSLIB `histplt` bound to the same session (which gets the weight
column) and from the declustered mean in the DeclusterResult. Fix: pass the active weight set and
use weighted statistics, or label the chart "unweighted".

## L2. Two encoders for kriging parameters; GUI and CLI differ on search angles

**Verified:** Code reading. `libs/gw_ui/src/krige/krige_runner.cpp:27, 32-51` (`params_json`: no
`"service"`, type name `"universal drift"`) versus `libs/gw_app/src/native_ops.cpp:67, 395-400`
(`krige_parameters_json`: has `"service"`, type name `"universal"`). `native_ops.cpp:375`
(`fill_search_from_model`) takes angles from the model only when no radii are given; the GUI
(`krige_dialog.cpp:357-397`) always takes them from the model.

RunRecords written by the GUI and by `gwb` for the same job differ, and re-run has to parse both
forms (`gw_app/src/rerun.cpp:247` refuses drift types). Fix: let the GUI runner call
`krige_parameters_json` and one shared search-fill function.

**Resolution (fix round B):** Fixed: `NativeKrigeRunner` writes `app::krige_parameters_json`, and the dialog uses the shared search fill (services M6). Test: `test_link4…:kt3dThroughToolbox` (`"service"` key), `test_fix_b_requests` (re-run of a request-format record).

## L3. The active selection keeps ids of deleted objects, also across save and reopen

**Verified:** Executed (probe P11).

```
[P11] after delete: active.model set=yes exists=NO
[P11] save: ok; reopen: ok; reopened active.model set=yes exists=NO
[P11] kt3d form: canRun=0 refusals=[gw.gslib.missing_source: the active variogram model is not in the project]
```

`libs/gw_model/src/project.cpp:185` (`set_active`) and the remove command do not clean
`ActiveSelection`. The form refuses with a clear message, so the effect is a blocked form until
another model is set active. Fix: clear (and restore on undo) the matching active entry inside
`remove_object`, and drop dangling ids on load.

**Resolution (fix/c-project-integrity):** Fixed. `remove_object` clears the active entries naming the object (undo restores them); `Project::open` drops dangling ids. Test: `test_model_integrity.cpp` (L3).

## L4. The angle-convention switch is an application setting that only the Studio reads

**Verified:** Code reading. `libs/gw_ui/src/vario/variogram_studio.cpp:22, 250`
(`QSettings "vario/azimuthAngles"`).

The Studio shows VarioWin angles by default (decision D26) or azimuths when toggled. The Krige
and Simulate dialogs, the GSLIB forms and the properties panel always show GSLIB azimuths. The
stored model is the same, so this is display only, but with the default setting the same model
reads 30° in one window and 60° in another, with no hint in the second one. Fix: one shared
setting read by every view that prints an angle, with the convention named next to the number.

**Resolution (fix round B):** Partly fixed: the angle convention is the Project setting `azimuth_angles` (no QSettings key), saved with the project and followed by the Studio on change. Other views still print GSLIB azimuths. Test: `test_gw_ui_vario:angleConventionToggle`.

**Resolution (fix/leftovers):** Fixed. Chart curve names, the model overlay, model axis labels and the reproduction panel follow `azimuth_angles` and name the convention ("az 30" / "angle 60 CCW from E"), redrawing on change; GSLIB forms with angle fields say they use GSLIB azimuths as written to the .par. Tests `test_session_charts:angleLabelsFollowProjectSetting`, `test_gw_ui_vario_leftovers:gslibFormsNameTheirAngleConvention`.

## L5. Several object kinds have no viewer; "Open" does nothing

**Verified:** Code reading. `libs/gw_ui/src/charts/session_chart_view.cpp:363-365`
(`create_view_for` returns `nullptr`), `libs/gw_ui/src/shell/main_window.cpp:545` (`showObject`).

DeclusterResult (its cell-size curve is saved but cannot be shown after reopening),
TransformTable, IndicatorModelSet (edit dialog only, see M7), RunRecord (parameters, `.par` text,
notes, log) and ParameterSet. Fix: a text / table view for the run and parameter kinds, the
declustering curve chart, and the transform table as a Q-Q style plot.

**Resolution (fix/c-project-integrity):** Fixed. Kinds with no chart open a read-only details page (payload, and a run's .par text and log). Test: `test_vario.cpp` (fit run record opens as details).

## L6. Smaller Studio items

**Verified:** P2 for the first item, code reading for the rest.

- `libs/gw_ui/src/vario/model_tab.cpp:280-285`: each spin-box step is wrapped in `executeMacro`,
  so `ReplaceObject` merging (`gw_model/src/commands.cpp:109-116`) never applies:
  `[P2] three nugget edits = 3 undo entries`.
- `model_tab.cpp:559`: the stale label says "run Auto-fit again or accept the model as it is", but
  there is no accept action; the model stays stale until it is edited.
- `model_tab.cpp:568`: the 3D columns are hidden by the Studio dataset's dimensionality, not by
  `model.vertical_defined`; a 3D model shown while a 2D dataset is active hides its vertical range.
- `libs/gw_ui/src/vario/variogram_map_tab.cpp:168-183`: for a map object the lag controls are
  derived as `2 * xsiz` and `(nx - 1) / 4`, which is wrong for maps imported from GSLIB `varmap`.
- `libs/gw_ui/src/vario/model_tab.cpp:512-539`: "Export to GSLIB file" remains from VarioWin; the
  forms bind the model directly, so the export is only needed for use outside the Workbench and
  could say so.

**Resolution (fix/c-project-integrity):** First item fixed: `replace_object` takes an undo label and replaces with the same label merge; the Model tab no longer wraps steps in macros (test `nuggetStepsMergeIntoOneUndo`). The other items are left open (wording and display; no data loss).

**Resolution (fix/leftovers):** Items 2-5 fixed: "Accept model" action (`accept_dependencies`, one undo step, revision kept, D31) and matching label; 3D columns by `vertical_defined` (data D-19); map lag controls already read the stored `lag_spacing`/`nlags`; the export button says "Export for external GSLIB…" with a tooltip that the forms bind the model directly. Test `test_gw_ui_vario_leftovers`.
