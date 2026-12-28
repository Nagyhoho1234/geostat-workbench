# Integration review: data types and formats

Scope: local `main` at tag m7. Read-only review of how point datasets, grids, experimental variograms,
variogram models, search neighbourhoods, angle conventions and file formats pass between the three heritage
code bases (`gs_*`, `vw_*`, `wg_*`), the GSLIB programs and the shared types in `gw_model`.

Method: code reading with file:line checks, plus one run of `gamv.exe` in a scratch directory (finding D-01).
No repository code was changed. Findings marked "by reading" were not executed.

Severity:

- **High**: wrong numbers reach the user without a message, on a path a normal session takes.
- **Medium**: wrong or lost data in a less common case, or a design gap that will produce such a case as soon
  as the missing piece is wired.
- **Low**: duplication, undocumented behaviour, or a round trip that is not exact but harmless today.

| Severity | Count | Findings |
|---|---|---|
| High | 2 | D-01, D-02 |
| Medium | 10 | D-03 to D-12 |
| Low | 9 | D-13 to D-21 |

Several items touch decisions already recorded in `docs/open-decisions.md`. Each finding names the decision
and says what is new.

## What was checked and is consistent

These were verified and need no action:

- One model type. `gw::VariogramModel` is the only model stored in a project. The rotation in
  `libs/gw_model/src/variogram.cpp` matches GSLIB `setrot.f` and VarioWin's 3D evaluation.
- Practical-range factors (exponential 3, Gaussian √3) are the same in `to_gslib`, `from_variowin` and the
  Studio's displayed range.
- Trimming in native code is `v < tmin || v >= tmax` everywhere (gs bridge, vw adapters, krige3d, simulation,
  gridded variogram, GeoEAS reader).
- Missing values are NaN in every `gw_model` object. The JSON codec writes non-finite numbers as `null` and
  reads `null` as NaN.
- Node order is x fastest, then y, then z in `GridDef`, in the GeoEAS grid reader and writer, and in the
  export to `gs::core::Grid2D`. The GDAL writers shift by half a cell, so cell-centre registration is kept.
- gamv import: tail and head means are in the right order, and omnidirectional pair counts are halved for
  every type except the cross semivariogram, as `gamv.f` requires.
- The UI adapters to WinGslib's `GeoEasData` (charts) and VarioWin's `vw::Grid2D` (pixel map) convert at the
  widget boundary only. Neither heritage type is stored or passed on.

---

## High

### D-01 (High) Missing values written as 1e21 are not trimmed by GSLIB code that tests `.gt.tmax`

**Where**

- `libs/gw_gslib/src/binder.cpp:261-265`: binds `tmin = -1e21`, `tmax = 1e21`, with the note "missing values
  are written as 1e21 and trimmed by tmax".
- `libs/gw_gslib/src/orchestrator.cpp:429` and `libs/gw_gslib/src/services.cpp:105,174`: `wo.unest = 1.0e21`.
- `third_party/gslib/gamv/gamv.f:630-633`: the pair loop rejects a value only if it is `.gt.tmax`.
- Same comparison in `gamv.f:322` (indicator transform), `ik3d/ik3d.f:629,786`, `bivplt/bivplt.f:292-293`,
  `sasim/sasim.f:1327`, `sisim_gs/sisim_gs.f:486`.

**What is inconsistent**

Decision WS8-2 exports NaN as exactly 1e21 and relies on `tmax = 1e21` to trim it. Most GSLIB programs test
`value .ge. tmax`, which works. The places listed above test `value .gt. tmax`, and 1e21 is not greater than
1e21. In gamv the row filter (`gamv.f:260,274`) keeps a row when any selected variable is valid, so with two
or more variables a row with one missing variable stays in memory and the pair loop uses 1e21 as a datum.

**Failure scenario (run, confirmed)**

Toolbox gamv form with `nvar = 2` (the schema field `column` repeats `nvar` times). Dataset with variables A
and B, B missing in two of 60 rows. The exported file has `1e+21` in those rows. Result from
`C:\gw\build\i1-gslib\bin\gamv.exe`:

```
Semivariogram           tail:B            head:B             direction  1
   2        0.334      1.40210       28        0.30700        0.30700
   3        1.064     Infinity      216 **************        0.07739
   4        2.034     Infinity      321 ************** **************
```

The variogram of A in the same run is correct. Any data set where variables are not all sampled at the same
points (the usual case for cross variograms) gives this. A NaN coordinate is exported as 1e21 too
(`binder.cpp` exports every column with the same rule), which places a datum 1e21 units away.

**Suggested fix**

Keep one export rule in `geoeas::from_dataset`/`WriteOptions`, but separate the sentinel from the limit:
write missing values as a number strictly above the bound `tmax` (for example sentinel 1e21 with
`tmax = 1e20`, or sentinel 1e30 with `tmax = 1e21`). Both `.ge.` and `.gt.` then trim it. Change it once in
the binder and let `gslib.gamv`/`gslib.varmap` use the same export (see D-15). Add a link test with two
variables and one missing value. Amend WS8-2.

**Resolution (fix/a-gslib-exchange):** fixed. One export rule in `gw/gslib/exchange.hpp` (`point_table`, `write_points`, `auto_shift`, constants) used by the orchestrator and both `gslib.*` engines: NaN in point data is written as 1e30 with bound `tmin/tmax = ∓1e21`, so `.ge.` and `.gt.` both trim it; a GridStack written as GSLIB input uses -1e30, because postsim tests only `< tmin` (with -999 its missing cells were used as values). Checked every program that reads trimming limits (`grep` over `third_party/gslib`): `.gt. tmax` in gamv, ik3d, bivplt, sasim, sisim_gs; postsim/postsim2 `tmin` only; pfsim had limits but no `trim` binding (added). Programs with no limits (bootavg, bootcorr, maps, rotcoord, scatsmth) are documented. WS8-2 amended in open-decisions.md. Tests: unit (file text, binder limits for 7 schemas, realizations sentinel), live (gamv with two variables, missing values in the second: values finite and equal to a run without those rows).

**Resolution (m8 merge):** the `gslib.kt3d`/`sgsim`/`sisim` services of fix round B export through the same orchestrator path. Their request trimming limits were silently replaced by the binder's ±1e21; a narrower limit is now pinned and a wider one clamped to ±`kTrimLimit` with a note, so the 1e30 sentinel is always trimmed. Test: `test_m8_interactions` ("B x A").

### D-02 (High) The Krige and Simulate dialogs drop the search radii when the GSLIB engine is chosen

**Where**

- `libs/gw_ui/src/krige/krige_dialog.cpp:469-497`: `runGslib()` writes only `ktype`, `skmean`, `ndmin`,
  `ndmax`, `noct`, `nxdis`, `nydis`, `nzdis` into the kt3d form.
- `libs/gw_ui/src/sim/simulate_dialog.cpp:465-505`: same pattern for sgsim/sisim (`nsim`, `ndmax`, `nodmax`,
  `noct`, `sstrat`, `mults`, `nmult`, `seed`, `ndmin`, `ktype`, `ivtype`).
- `libs/gw_gslib/src/binder.cpp:631-669`: `bind_search` fills radii and angles from the model's longest
  structure. The alternative `SearchSource::SessionEllipsoid` reads `ctx_.session_search`
  (`libs/gw_gslib/include/gw/gslib/binder.hpp:97`), which nothing in the repository ever sets.
- Four hand-written copies of "search from the model": `krige_dialog.cpp:371-382`,
  `simulate_dialog.cpp:48-59`, `libs/gw_app/src/native_ops.cpp:375-392` (`fill_search_from_model`),
  `binder.cpp:645-657`.

**What is inconsistent**

`engines::SearchParams` is the shared search type. The native engines receive it complete. The GSLIB path
does not receive it at all: the dialog copies a few scalar fields by hand into form values, and the radii and
angles come from a different rule inside the binder. The dialog's three radius fields and the standard
deviation option have no effect on the GSLIB run.

The four copies also differ:

- The dialogs and `native_ops` pick the longest structure with `practical_range(i) > practical_range(longest)`.
  `practical_range` returns NaN for Power, Linear and Logarithmic (`variogram.cpp:196-199`). If structure 0 is
  one of these, every comparison is false, and the radii stay at 1e21 even when a later bounded structure
  exists. The binder skips power structures and finds the bounded one.
- `native_ops` keeps the caller's angles when any radius is given; the dialogs always overwrite the angles
  with the model's.

**Failure scenario**

Model range 300 m. The user enters search radii 60, 60, 10 in the Krige dialog and runs it once with "Native
3D" and once with "GSLIB kt3d" to compare. The native run searches 60 m. The kt3d run searches 300 m, because
the form gets the binder's model-derived radii. The grids differ and no note says why. Decision E-WS12-7 lists
the fields that are copied; it does not say the user's radii are ignored.

**Suggested fix**

Give the binder the search as data: have the dialogs fill `BindContext::session_search` from the same
`SearchParams` they build for the native engines (radii, angles, min/max data, octants), and bind
`ndmin`/`ndmax`/`noct` there too, so no dialog writes GSLIB field names. Keep one function for "search from
model" (`gw::app::fill_search_from_model`), fix its NaN comparison, and call it from both dialogs and from the
binder.

**Resolution (fix round B):** Fixed with services H3: the GSLIB services receive the request's search as `session_search`; radii typed in the dialogs reach kt3d/sgsim/sisim. Tests: `kt3dThroughToolbox`, `gslibSgsimHonoursRadiiAndSillPolicy`, `test_fix_b_requests` kt3d case.

---

## Medium

### D-03 (Medium) Two separate VarioWin-to-unified converters that disagree

**Where**

- `libs/gw_model/src/import/vwproj.cpp:76-105` (`to_gslib_structure`) and `:227-241`: `.vwproj` JSON →
  `GslibStructure` → `convention::from_gslib`.
- `libs/gw_engines/src/convention/convert_variowin.cpp:47-115` (`from_variowin`): `vw::VariogramModel` →
  unified. Used by the `vw.lm` fitter (`libs/gw_engines/src/vw/lm_fitter.cpp:195`).

**What is inconsistent**

The same VarioWin model gives different unified models depending on the path:

| Case | `.vwproj` import | `from_variowin` |
|---|---|---|
| Structure of type `nugget` | sill added to the nugget (`vwproj.cpp:81-84`) | ignored with a warning, because VarioWin evaluates it as 0 (`convert_variowin.cpp:57-62`; decision E22) |
| `rangeMinor <= 0`, `rangeVert > 0` | anis1 = 1, anis2 = vert/major (`vwproj.cpp:97-100`) | both ratios 1 (`:72-77`) |
| `rangeVert <= 0`, `rangeMinor > 0` | anis1 = minor/major, anis2 = 1 | both ratios 1 |
| 2D file | `vertical_defined = false` | `vertical_defined = true` always (`:53`) |
| Conversion notes | dropped (`vwproj.cpp:239-241` keeps only "imported from…") | returned to the caller |

The cause is layering: `gw_model` cannot include `vw_core`, so the importer re-implements the rules.

**Failure scenario**

A `.vwproj` whose structure list holds a `nugget` entry with sill 2 (VarioWin accepts this, see
`libs/imported/vw_gui/src/Project.cpp:23,33`). VarioWin draws and kriges with that entry as 0. The Workbench
import gives a model with 2 more nugget than VarioWin used. Fitting the imported model once with `vw.lm` then
flips `vertical_defined` from false to true.

**Suggested fix**

One rule set. Either move the model part of the `.vwproj` import to a layer that can call `from_variowin`
(`gw_engines` or `gw_app`), or move the pure rules of `from_variowin` into `gw_model` as a function over plain
numbers and have both the importer and the `vw::VariogramModel` overload call it. Carry the conversion notes
into `VariogramModel::notes`.

**Resolution (fix/c-project-integrity):** Fixed. One rule set in `gw_model` (`convention::from_variowin` / `to_variowin` on plain VarioWin structures); the `gw_engines` overloads and the `.vwproj` importer are thin translators onto it. Tests: converter agreement and round trip in `test_vw_lm_fitter.cpp`, `.vwproj` cases in `test_model_vwproj.cpp`.

### D-04 (Medium) gamv import stores lag centres one lag too far; the type cannot describe the bin layout

**Where**

- `libs/gw_gslib/src/importers.cpp:277-280`: `lag_index = r[0] - 1.0; lag_center = lag_index * xlag`.
- `third_party/gslib/gamv/gamv.f:544-548`: printed lag `il` (2…nlag+2) is centred at `xlag·(il − 2)`; lag 1
  is h = 0.
- `libs/gw_engines/src/vw/directional_engine.cpp:141`: `lag_center = k · lag_spacing`, k = 0…nlags.
- `libs/gw_engines/src/gs/polar_grid_engine.cpp:95`: bins `[k·lag, (k+1)·lag)`, centre `(k + ½)·lag`.
- `libs/gw_ui/src/checks/reproduction_panel.cpp:59-65`: `drop_zero_lags` removes bins with
  `lag_center <= 1e-12`.

**What is inconsistent**

For the same request (lag 1.0), the bin holding pairs at distance about 1.0 has `lag_center` 1.0 from
`vw.directional`, 1.5 from `gs.polar_grid` and 2.0 from the gamv importer. The first two are documented
layouts (E27, E34). The gamv value is an off-by-one: in the run for D-01, printed lag 3 has mean distance
1.063 and the importer would store centre 2.0.

`ExperimentalVariogram` has `lag_spacing` and `nlags` but no field that says which layout the bins follow, and
`lags.size()` is `nlags` (polar), `nlags + 1` (directional) or variable (gamv, empty bins dropped). Consumers
must guess.

**Failure scenario**

The reproduction panel drops the "zero lag" by testing `lag_center`. For a `vw.directional` curve it removes
the bin centred at 0 (pairs closer than the lag tolerance). For the same data computed by gamv, that bin has
`lag_center = xlag` and is kept, so coverage statistics differ by engine for identical data. Any future
consumer that uses `lag_center` as the x value (the chart already falls back to it for empty bins,
`libs/gw_ui/src/charts/session_data.cpp:154`) plots gamv curves shifted by one lag.

**Suggested fix**

Fix the importer to `(r[0] − 2)·xlag`. Add a small enum to `ExperimentalVariogram` (for example
`BinLayout { CentredOnMultiples, HalfOpenFromZero }`) set by each engine and stored in `.gwproj`, and add a
helper `is_zero_lag(const LagBin&)` in `gw_model` for the panel and the link test
(`tests/links/ws12/test_link2_realization_reproduction.cpp:145` repeats the same test by hand).

**Resolution (fix/a-gslib-exchange):** fixed: importer off-by-one (`(il − 2)·xlag`), `BinLayout { CentredOnMultiples, HalfOpenFromZero, GridSteps }` on `ExperimentalVariogram` set by every engine (polar, directional, gridded, reproduction, gamv, gam) and stored in `.gwproj` (older files get the engine's layout), `gw::is_zero_lag` used by the reproduction panel and the link test. Tests in gw_model, engines, gw_gslib unit and live (see services M1).

### D-05 (Medium) Indicator coding at the cutoff differs between variogram engines and the simulators

**Where**

- `libs/gw_engines/src/vw/directional_engine.cpp:96-97` and `gamv.f:326`: `v < cut → 0, else 1`.
- `libs/gw_engines/src/gridded/gridded_variogram.cpp:60`: `x <= cutoff ? 1 : 0`.
- `libs/gw_estim/src/sim/sisim.cpp:112`: `z <= cut[k]`; GSLIB ik3d/sisim use the same.
- `libs/gw_gslib/src/importers.cpp:178-179`: gamv types 9 and 10 both become `Estimator::Indicator`.

**What is inconsistent**

An indicator variogram is the same for an indicator and its complement, so the only difference is where
values equal to the cutoff go. The experimental engines put them with the values above (class `v >= c`); the
gridded engine, sisim and ik3d put them with the values below (class `v <= c`). Decision E35 accepted the
`<` rule for parity with gamv, without the simulator side in view. The estimator enum also cannot say whether
a curve is a continuous or a categorical indicator.

**Failure scenario**

A data set where 30 % of the assays sit at the detection limit 0.05, and the lowest cutoff of the indicator
model set is 0.05. In the Studio (`vw.directional`) no value is below the cutoff, so every indicator is 1 and
the experimental indicator variogram is zero at every lag: there is nothing to fit. sisim and ik3d code the
same cutoff with `v <= 0.05`, proportion 0.30, and need a model with sill 0.21. The reproduction check
computes the realization indicators with `<=` and compares them with the flat data curve. The same happens,
less visibly, for any cutoff that coincides with rounded data values.

**Suggested fix**

One function in `gw_model`, for example `indicator_code(value, cutoff, IndicatorKind)`, used by
`vw.directional`, `native.gridded`, the reproduction check and sisim. Use the cdf convention `v <= c`
everywhere, and state in conventions.md that gamv results differ at ties. Split the estimator into continuous
and categorical indicator (or add a flag on `DirectionalCurve`) so the gamv type survives import.

**Resolution (fix/a-gslib-exchange):** fixed with the GSLIB cdf convention of ik3d/sisim/postik, i = 1 if z <= c: `gw::indicator_code` in `experimental.hpp`, used by `vw.directional` (was `v < c → 0`), `native.gridded` and `native.sisim`; GSLIB ik3d/sisim already code `<=`. The gamv path cannot run indicator types (ivtype 9/10 are not representable in the gamv/gam/varmap schemas and `gslib.gamv` refuses them), so gamv's complement coding is documented in conventions.md (same variogram without ties, means 1 − F). `DirectionalCurve::categorical` keeps ivtype 10 apart on import. Tests: tie at the detection limit in `vw.directional` and `native.gridded`; the gamv parity test now compares indicator means as 1 − F.

### D-06 (Medium) The variogram map tab treats every map as a polar raster

**Where**

- `libs/gw_ui/src/vario/variogram_map_tab.cpp:174-178`: `lagSpacing = 2·xsiz`, `nlags = (nx − 1)/4`.
- `:122-145`: Compute always uses the default map engine and replaces the selected `VariogramMap` object.
- `:121`: passes the Studio's weight set; `libs/gw_engines/src/gs/polar_grid_engine.cpp:39` refuses weights.
- `:153-166`: shows the first `nx·ny` values only.
- `libs/gw_gslib/src/importers.cpp:326-342`: a GSLIB varmap has `nx = 2·nxlag + 1`, cell = one lag, and
  `(2·nzlag + 1)` layers.

**What is inconsistent**

`VariogramMap` carries a `lag_grid` but not which engine layout produced it. The tab assumes the polar raster
of `rasterize_sector_curves` (half-lag cells, `4·nlags + 1` per axis).

**Failure scenarios**

1. Select a map made by GSLIB varmap with `nxlag = 10`, `dxlag = 5`. The tab shows lag 10 and 5 lags. Pressing
   Compute replaces that object, which is an output of a GSLIB run record, with a polar-grid map of different
   extent. The run record now points at data the run did not produce.
2. Choose a declustering weight set in the Studio toolbar and press Compute on the map tab: the engine returns
   "not implemented", although the same toolbar works on the experimental tab with `vw.directional`.
3. A 3D varmap (`nzlag > 0`): the picture is layer 0, which is vertical lag −nzlag·dzlag, not the horizontal
   plane.

**Suggested fix**

Store the lag spacing and lag count (and the producing service id) in `VariogramMap`, as
`ExperimentalVariogram` already does, and read them back instead of deriving them. Compute should replace an
object only when it was made by the same service, otherwise add a new one. Show the layer with vertical lag 0.
Do not send the weight set to an engine that cannot use it; say so in the status line.

**Resolution (fix/a-gslib-exchange):** partly fixed (see services M4): `VariogramMap::lag_spacing/nlags` recorded and read back by the tab; 3D maps show the vertical-lag-0 layer. Replacing only same-service objects and the weight-set handling are Studio UI work, not changed.

**Resolution (fix/leftovers):** Fixed. The map tab has an engine combo from the registry (`gslib.varmap` selectable; an engine whose program is missing is listed disabled); an engine that refuses weights computes without the weight set, with a note and `requested_weight_set` in the record (D33); Compute replaces only an object made by the same engine in the Studio. Lag controls of GSLIB varmap maps come from the stored `lag_spacing`/`nlags`. Test `test_gw_ui_vario_jobs`.

### D-07 (Medium) Weights of trimmed rows: NaN from the native declusterers, −999 from GSLIB declus

**Where** (by reading)

- `libs/gw_engines/src/vw/declusterers.cpp:41-48`: `WeightSet` gets NaN for rows that were not used.
- `third_party/gslib/declus/declus.f:416-417`: trimmed rows get weight −999.
- `schemas/gslib/declus.json:38`: the points output has no `unest`, so
  `libs/gw_gslib/src/importers.cpp:367-372` keeps −999 as a value (`orchestrator.cpp:650-654` stores the last
  column as the `WeightSet`).
- `libs/gw_engines/src/vw/vw_common.cpp:78`: a row is dropped only if `w <= min_weight`, default −1e300.
- `libs/gw_estim/src/sim/sim_common.cpp:168-169`: a negative weight is an error.

**What is inconsistent**

The same concept, "this row has no weight", has two encodings in `Dataset::weights` depending on which
declustering engine ran. Only the NaN form is understood downstream.

**Failure scenario**

Variable A is missing in some rows where variable B is present. Run GSLIB declus on A, then use that weight
set for a weighted variogram or normal-score transform of B. `vw.directional` uses −999 as a weight for those
rows; native sgsim stops with "invalid weight". With the native cell declustering the same rows are skipped.

**Suggested fix**

Add `"unest": -999.0` to the declus output in `schemas/gslib/declus.json` (and check nscore, which writes
−999 for trimmed rows at `nscore.f:306-307`). Document in conventions.md §1 that a `WeightSet` uses NaN for
"no weight".

**Resolution (fix/a-gslib-exchange):** fixed: `"unest": -999.0` on the declus and nscore `points` outputs, so a trimmed row has a NaN weight / score; conventions.md §6 states that a `WeightSet` uses NaN for "no weight". Test: unit (schemas and a declus file with -999).

### D-08 (Medium) `max_per_octant` has two meanings and the agreed documentation is missing

**Where**

- `libs/gw_engines/src/gs/gs_kriging_adapter.cpp:107-110`: `sectors = 8`, `max_per_sector = max_per_octant`
  (eight 45° sectors in the ellipse frame).
- `libs/gw_estim/include/gw/estim/search.hpp:13-15`: GSLIB octants, four x/y quadrants split by the sign of
  dz, unrotated frame. For 2D data only four are ever used.
- `libs/gw_ui/src/krige/krige_dialog.cpp:111-118`: one spin box, no tooltip. `:494` writes the same number to
  kt3d `noct`.

**What is inconsistent**

Decision E-V-5 accepted the two meanings on condition that they are documented in conventions.md and in the
Krige dialog tooltip. Neither exists: conventions.md does not contain the word "octant", and the spin box has
no tooltip.

**Failure scenario**

2D data, "per octant" = 2, max data 32. `gs.kriging2d` keeps up to 16 neighbours (8 sectors), `native.krige3d`
and kt3d up to 8 (4 quadrants). A user comparing the engines sees different estimates and has no text
explaining it.

**Suggested fix**

Write the paragraph and the tooltip that E-V-5 asks for. Better: add `sector_count` (or an enum
`Sectors { GslibOctants, Angular8 }`) to `SearchParams`, so the difference is a value in the run record and
not an implicit property of the service.

**Resolution (fix round B):** Fixed: conventions.md §4.1 (E-V-5 paragraph), tooltips on "per octant" in the Krige and Simulate dialogs, `SearchParams::max_per_octant` comment. The suggested `sector_count` field was not added (a contract change beyond E-V-5). Test: `test_gw_ui_checks:krigeDialogNative` checks the tooltip.

### D-09 (Medium) GSLIB-to-unified model conversion exists but no component uses it

**Where**

- `libs/gw_model/src/convention/convert.cpp:28-110` (`from_gslib`) is called only from
  `libs/gw_model/src/import/vwproj.cpp:237`.
- `par::from_values`, `indicator_from_values`, `coreg_from_values`, `read_lines`
  (`libs/gw_model/include/gw/model/convention/par_variogram.hpp`) are called only from tests.
- No `gw_*` library calls WinGslib's `readParFile`.

**What is inconsistent**

Models go unified → GSLIB on every Toolbox run, but nothing comes back. A `.par` file from WinGslib or from a
colleague, and the `par_text` stored in every GSLIB run record, cannot give a `VariogramModel`. The open item
".par file import into a Toolbox form" (E-G-10) covers the form values; it does not mention extracting the
model, the search or the grid definition from them.

**Failure scenario**

A user has a tuned `kt3d.par`. There is no way to get its nested model into the project to plot it against an
experimental variogram, so they retype ranges and angles by hand, converting practical ranges (exponential
÷ 3) themselves.

**Suggested fix**

When the `.par` import is done, route it through the existing pieces: `wg readParFile` → form values →
`par::from_values` (per `VariogramShape` of the schema) → `from_gslib` → `add_object`. The same call can
rebuild the model of an old run record from its stored parameters.

### D-10 (Medium) Grids can be exported to five formats and imported from none

**Where**

- `libs/gw_app/src/grid_export.cpp:42-78`: GeoEAS, Surfer GRD, GeoTIFF, Esri ASCII, VTK out.
- `libs/gw_model/src/geoeas.cpp:310` (`read_grid`): called only by the GSLIB output importers.
- `libs/gw_model/src/grid.cpp:65-75` (`GridDef::from_gs2d`): no caller outside tests.
- `libs/imported/gs_io/src/surfer_grd.hpp:122` (`load_surfer_grd`) and `gdal_grids.hpp:180` (`load_grid`):
  built, not called by any `gw_*` code.
- GUI import actions: GeoEAS points, CSV points, VarioWin project
  (`libs/gw_ui/src/shell/main_window.cpp:132-137`). CLI: `gwb data import-csv` only.

**What is inconsistent**

`Grid` and `GridDef` have a full outward conversion and no inward one. A grid made in Gridding Studio or
Surfer cannot enter a project. `KrigeParams::drift_grid` and the secondary-grid inputs of the GSLIB programs
can only take grids produced inside the Workbench.

`from_gs2d` is also not the inverse of `to_gs2d`: for a grid with one column or one row it sets the cell size
to 1.0 (`grid.cpp:71-73`), because `GridGeometry::dx()` is 0 there. The z origin and the 2D rule `z = zmn`
have no counterpart in the GS type, so a round trip resets `zmn` to 0.

**Failure scenario**

Export a kriged grid to `.grd`, edit or blank it in Gridding Studio, and try to use it as an external drift or
to compare it with a simulation mean: there is no import. A 1 × ny profile grid exported and re-imported
through `from_gs2d` would come back with `xsiz = 1`.

**Suggested fix**

Add `gw::app::import_grid(path, format)` next to `export_grid`: `gs::io::load_grid`/`load_surfer_grd` →
`GridDef::from_gs2d` + blank value (1.70141e38) → NaN, and GeoEAS through `geoeas::read_grid` with a chosen
`GridDef`. Let `from_gs2d` take the missing cell size and `zmn` as arguments.

**Resolution (fix/a-gslib-exchange):** partly fixed: `GridDef::from_gs2d(geometry, single_xsiz, single_ysiz, zmn)` is the exact inverse of `to_gs2d` for profile grids and keeps `zmn` (test in `test_model_exchange_types.cpp`). The grid import feature (`gw::app::import_grid`, GUI/CLI actions) is new functionality outside the exchange layer and is not done here.

**Resolution (fix/leftovers):** Fixed. `gw::app::import_grid` reads Surfer .grd, GeoTIFF, ESRI ASCII, VTK and GeoEAS (with a GridDef) into a Grid, blanks/no-data as NaN, geometry via `GridDef::from_gs2d` (Data > Import grid…, `gwb data import-grid --band --add-griddef`). Round trip tested against `export_grid` for every format; VTK blanks come back as 0 because gs_io's VTK writer stores 0 (user docs). Tests `test_import_exchange`, `test_links_import`, `test_gui_import`.

### D-11 (Medium) The two variogram fitters treat the same inputs differently

**Where**

- `libs/gw_engines/src/vw/lm_fitter.cpp:116-128`: a unified curve becomes a VarioWin direction with azimuth
  and dip only. `az_tol`, `dip_tol` and the bandwidths are dropped.
- `:195-199`: the result comes back through `from_variowin`, then `nugget_error = 0`.
- `libs/gw_engines/src/convention/convert_variowin.cpp:53`: `vertical_defined = true`. `to_variowin` turns
  Linear into Power with exponent 1, and it stays Power on the way back.
- `libs/gw_engines/src/gs/powell_fitter.cpp:97-101,196-212`: an omnidirectional curve is recognised by
  `az_tol >= 90`; `nugget_error` is held; structure types never change.

**What is inconsistent**

Both services implement `IVariogramFitter` on the same `ExperimentalVariogram` and `VariogramModel`. Powell
preserves the fields it does not fit. LM rewrites them as a side effect of the round trip through
`vw::VariogramModel`.

**Failure scenario**

Start model: nugget_error 0.2 (measurement error), nugget_micro 0.1, one Linear structure, 2D
(`vertical_defined = false`). Fit with `vw.lm`. The result has nugget_error 0, the whole nugget in
nugget_micro, a Power structure, and `vertical_defined = true`. Kriging with it now honours the data exactly
and reports a different variance, because `native.krige3d` treats the two nugget parts differently
(`libs/gw_estim/src/krige3d.cpp:201,358,447`). With an omnidirectional curve plus one directional curve, LM
takes the omnidirectional curve as direction azimuth 0.

**Suggested fix**

After the LM fit, copy back onto the start model only what LM fitted (total nugget split in the start
proportions, sills, ranges, angles) and keep `nugget_error`, `vertical_defined` and the structure types. Treat
`az_tol >= 90` curves as isotropic in `to_vw_dir`, or refuse the mix with a clear message.

**Resolution (fix/c-project-integrity):** Fixed with services M3 (see there).

### D-12 (Medium) VarioWin settings are stored in `.gwproj` in VarioWin's own vocabulary

**Where**

- `libs/gw_model/src/import/vwproj.cpp:107-113,168-224,251`: `ParameterSet` objects with operations
  `native.declus.cell`, `native.declus.polygon`, `native.transform.log`, `native.transform.normal_score`,
  `native.vario.directional`, `native.variowin.session`, values copied from the VarioWin JSON (`cellParams`,
  `lagSpacing`, `lagTolerance`, `numLags`, `directionDeg`, `angleToleranceDeg`, `dipDeg`) plus
  `_source: "vwproj"`.

**What is inconsistent**

Decision E31 accepted storing the settings instead of recomputing. What it did not settle is the format: the
values keep VarioWin's field names and conventions inside the project file. `directionDeg` is counter-clockwise
from east while every other angle in a `.gwproj` is an azimuth. `numLags` counts one more than
`ExpVarParams::nlags` (`directional_engine.cpp` uses `numLags = nlags + 1`). The operation ids match no
registered service (`vw.directional`, `vw.declus.cell`, `vw.nscore`) and no schema (`schemas/native` does not
exist; known open item). No code reads these parameter sets.

**Failure scenario**

When native operations get schemas and a "run this parameter set" action, an imported set with
`directionDeg: 30, numLags: 10` will either be rejected or be read as azimuth 30° with 10 lags, which is a
different direction (azimuth 60°) and one lag short.

**Suggested fix**

Convert at import into the service parameter types and store those: `ExpVarParams` (azimuth,
`nlags = numLags − 1`), `DeclusParams`, `NscoreParams`, with the registered service id as operation. Use the
JSON image that `gw_app` already writes for run records, so a stored set and a run record have the same shape.

---

**Resolution (fix/c-project-integrity):** Not changed: storage vocabulary of VarioWin settings would need a schema migration; no data is lost today. Left open.

**Resolution (fix/leftovers):** Fixed. `.vwproj` settings are stored in Workbench vocabulary (service ids `vw.declus.cell`/`vw.declus.polygon`/`vw.nscore`/`vw.directional`, `native.transform.log` with `shift`, run-record keys, GSLIB azimuths, `nlags = numLags − 1`); `parameter_set` schema_version 2, and version-1 sets from `.vwproj` are migrated on load (decision D32, docs/gwproj-v1.md §3, §8). Test `test_gw_model_session` "D-12".

## Low

### D-13 (Low) kb2d binding refuses dipping models although the exact horizontal section exists

**Where**: `libs/gw_model/src/convention/convert.cpp:118-125` (`kNot2D` for a 2D target with dip or plunge);
`libs/gw_engines/src/convention/convert_gs2d.cpp:93-138` (`horizontal_section`, private to that file).

**Inconsistent**: the same 3D model can be used by `gs.kriging2d` (section taken) but not by GSLIB kb2d
(refused), although both are 2D estimators of the horizontal plane.

**Scenario**: a model fitted in 3D with dip 10° kriges a 2D grid with Gridding Studio's engine; the kb2d form
shows a binding refusal for the same selection.

**Fix**: move `horizontal_section` into `gw_model` (it needs no heritage type) and use it in `to_gslib` for
`target_2d`, with a conversion note.

**Resolution (fix/a-gslib-exchange):** not changed: the kb2d refusal of dipping models is a documented convention (conventions.md §3.5, refusal `gw.convert.not_2d`, binder test). Replacing it with an automatic horizontal section changes a recorded decision; left for a decision.

**Resolution (m8 merge):** closed by decision D27 ([decisions.md](../decisions.md), Round 5): the user accepted the refusal as is on 2026-12-28.

### D-14 (Low) Coordinate-column detection and missing-value defaults are written twice

**Where**: `libs/gw_ui/src/shell/geoeas_import.cpp:41-54` and `libs/gw_model/src/csv.cpp:396-414`. The CSV
list also knows "easting", "northing", "x(", "y(", "z(". Missing codes: GeoEAS dialog default `-999`
(`geoeas_import.cpp:137`); CSV tokens NA, N/A, NaN, null, −999 (`libs/gw_model/include/gw/model/csv.hpp:56`);
`.vwproj` import none (`vwproj.cpp:151`).

**Scenario**: a file with columns `Easting, Northing, Au` is detected as coordinates by the CSV import and not
by the GeoEAS import. A VarioWin project whose data file uses −999 imports those as real values. Both
detectors make a column named `z`, `elev…` or `depth…` a Z coordinate, so a Surfer-style x, y, elevation file
becomes a 3D dataset whose only variable is gone (`gwb data import-csv` needs `--z none`).

**Fix**: the GeoEAS dialog should call `csv::detect_coordinates`. Use one default list of missing codes for the
three importers. When the detected Z column is the only remaining numeric column, keep it as the variable.

**Resolution (fix/a-gslib-exchange):** fixed for GeoEAS/CSV: the GeoEAS dialog's `detectCoordinateColumns` now calls `csv::detect_coordinates` (one list, with "x(", "easting", …), and a Z-named column that is the only non-coordinate column stays a variable. Note: "Easting/Northing" was already detected by the old GeoEAS list ("east"/"north" prefixes); the differences were "x(" style names and the lone-Z case. The `.vwproj` missing-value default belongs to the VarioWin import (agent C) and is not changed. Tests: `test_model_csv.cpp`, `test_shell.cpp`.

### D-15 (Low) Origin shift and GeoEAS export are repeated inside the gslib services

**Where**: `libs/gw_gslib/src/services.cpp:31-51` (`shifted_copy`) against `binder.cpp:35-50` (`auto_shift`);
`services.cpp:102-106,171-175` against `orchestrator.cpp:420-432`.

**Scenario**: the fix for D-01, or a change of the 1e5 shift threshold, made in the binder leaves `gslib.gamv`
and `gslib.varmap` with the old rule; the same dataset is then exported differently by the Studio's gamv
engine and by the Toolbox gamv form.

**Fix**: export through one function (`gw::gslib::export_dataset(ds, columns, shift)`) used by the
orchestrator and by both services.

**Resolution (fix/a-gslib-exchange):** fixed with D-01: `gw::gslib::exchange` holds the shift and export rule; `services.cpp` lost `shifted_copy` and its own write options, the binder uses `exchange::auto_shift`.

### D-16 (Low) The angle conversion "90° − angle" is implemented in seven places

**Where**: `libs/gw_engines/src/gs/gs_bridge.cpp:19,68-69`; `libs/gw_engines/src/vw/vw_common.cpp:19,25`;
`libs/gw_engines/src/convention/convert_variowin.cpp:36,68`; `convert_gs2d.cpp:41`;
`libs/gw_model/src/variogram.cpp:122`; `libs/gw_model/src/import/vwproj.cpp:56`;
`libs/gw_ui/src/vario/vario_common.hpp:21` with `variogram_studio.cpp:254-259`.

**Inconsistent**: the copies wrap to different intervals (±180, [0, 360), [0, 180)). All are correct for their
use today.

**Fix**: two public functions in `gw/model/convention` (`azimuth_from_math_angle`, `math_angle_from_azimuth`)
plus one `wrap` helper; delete the copies.

### D-17 (Low) Text round trips are not exact

**Where**: `libs/gw_model/src/geoeas.cpp` writes with 10 significant digits; `write_trn` in
`libs/gw_gslib/src/importers.cpp` uses `%16.9g`; `GridStack` stores float32; `importers::trn` reads only the
table, so tails, limits and source variable come back only when the orchestrator can fill them from the form
(`orchestrator.cpp:670-687`).

**Scenario**: the origin shift applies only above 1e5 per axis, so an easting of 99 999.123456 is written as
99999.12346. Export of a dataset to GeoEAS and import again is not the identity in the last digits. A
back-transform with a re-imported `.trn` differs from the native one in the ninth digit. Neither changes a
result visibly today.

**Fix**: write coordinates with 17 significant digits (GSLIB reads them into its own precision anyway), or
state the precision in conventions.md §6.

**Resolution (fix/a-gslib-exchange):** fixed: `geoeas::WriteOptions::precision` defaults to 0 = shortest exact round trip (`std::to_chars`), and `write_trn` writes the shortest exact text. Tests: GeoEAS round trip of 99999.123456 and 1/3; `.trn` round trip equality.

### D-18 (Low) `gslib.gamv` has no default direction

**Where**: `libs/gw_gslib/src/services.cpp:90-95` writes `ndir = directions.size()`. `gs.polar_grid` and
`vw.directional` compute one omnidirectional curve when `directions` is empty.

**Scenario**: a caller that relies on the default (the CLI or a test with empty directions) gets a curve from
two engines and a failed or empty GSLIB run from the third.

**Fix**: put the default in one place, for example `ExpVarParams::effective_directions()`, and use it in all
three engines.

**Resolution (fix/a-gslib-exchange):** fixed in `gslib.gamv` (empty `directions` = one omnidirectional direction). Live test.

### D-19 (Low) `VariogramModel::vertical_defined` is set by converters only and read by one note

**Where**: set to true in `convert_variowin.cpp:53`, false in `convert_gs2d.cpp` and in `from_gslib(is_2d)`;
stored in `.gwproj` (`json_codec.cpp:396,406`, default true); read in `libs/gw_estim/src/krige3d.cpp:435` and
`libs/gw_ui/src/charts/session_chart_view.cpp:321`. No UI control changes it.

**Scenario**: a model typed in the Studio for 3D data and a model imported from a 2D VarioWin file look the
same in the model tab but differ in the flag; only a run note of krige3d reveals it, and the user cannot
change it.

**Fix**: either derive it (anis2 edited by the user or fitted on dipping curves) or show it as a checkbox in
the model tab.

**Resolution (fix/c-project-integrity):** Partly: `vw.lm` now keeps `vertical_defined` from the start model. The Model tab still hides 3D columns by dataset dimensionality (open, UI L6 item 3).

**Resolution (fix/leftovers):** Fixed. The Model tab shows the 3D columns by `model.vertical_defined` and has a "3D model" checkbox that edits it as one undo step; a new model follows the dataset. Test `test_gw_ui_vario_leftovers:verticalColumnsFollowTheModel`.

### D-20 (Low) Native run parameters are written and parsed by two separate hand-written codecs

**Where**: `libs/gw_app/src/native_ops.cpp:395-415` (`krige_parameters_json`) and
`libs/gw_app/src/rerun.cpp:238-260`. The writer omits `drift_terms`, `external_drift_variable` and the drift
grid; the reader refuses those kriging types (`rerun.cpp:247`).

**Scenario**: not reachable from the GUI today (the dialog offers Ordinary and Simple only). When drift
kriging is exposed, its run records will not hold what is needed to repeat the run.

**Fix**: one `to_json`/`from_json` pair per parameter struct (`SearchParams`, `KrigeParams`, `SimParams`,
`ExpVarParams`) in `gw_engines`, used by `native_ops`, `rerun` and the parameter sets of D-12.

**Resolution (fix round B):** Partly fixed: the writer now records `drift_terms` (universal drift) and `fold_error_nugget`, and the reader parses them; GUI and `gwb` share the writer (UI L2). The single `to_json`/`from_json` pair per struct in `gw_engines` was not done.

**Resolution (fix/leftovers):** Closed by decision D36, not changed: the writer and reader stay in gw_app (one each, shared by GUI, `gwb` and re-run); a write-then-parse test (`test_leftovers_app`) fails when a field is added to one side only.

### D-21 (Low) Gridding Studio engines refuse any dataset with a Z role; the dialog and the document say otherwise

**Where**: `libs/gw_engines/src/gs/gs_bridge.cpp:28-30` (`kNot2D`); `libs/gw_ui/src/krige/krige_dialog.cpp:250-262`
offers `gs.kriging2d` whenever the grid is 2D; `docs/conventions.md:108` says "`gs.kriging2d` and the 2D
engines ignore z".

**Inconsistent**: the refusal is decision E27. The dialog does not look at the dataset, and the sentence in
conventions.md reads as if a Z column were ignored.

**Scenario**: a drill-hole composite file with a Z column and a 2D grid: the dialog lets the user pick
Gridding Studio kriging and the run then fails with "has a Z column".

**Fix**: disable the engine in the dialog when `dataset.is3d()`, with the reason in the tooltip, and reword
the sentence in conventions.md §4.

**Resolution (fix round B):** Fixed: the Krige dialog disables `gs.kriging2d` for datasets with a Z column (tooltip gives the reason) as for 3D grids, and conventions.md §4 says the 2D engines refuse such data.
