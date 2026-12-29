# GSLIB Toolbox

The GSLIB Toolbox is the second central page. It runs the GSLIB Fortran programs (`third_party/gslib`, built with Intel ifx) as separate processes. Each program has a form generated from its schema in `schemas/gslib/`. Fields tagged with a *role* are filled from the project; outputs are imported back as project objects.

## GSLIB executables

The Toolbox looks for the executables in this order:

1. the environment variable `GW_GSLIB_BIN_DIR`;
2. `gslibPath` in the Toolbox config file `<GenericConfigLocation>/GeostatWorkbench/gslib-toolbox.json` (on Windows `%LOCALAPPDATA%\GeostatWorkbench\gslib-toolbox.json`; the variable `GW_GSLIB_TOOLBOX_CONFIG` names another file), for example `{"gslibPath": "C:/gw/gslib/bin"}`;
3. `<application directory>/gslib`.

**Tools → Settings… → GSLIB executables folder** edits item 2 (wave 4). A program whose executable is missing fails to start with `gw.gslib.no_executable`.

The schemas are read from `GW_SCHEMAS_DIR`, else `<application directory>/schemas`, else the source tree's `schemas/` (compiled in).

The Windows `%LOCALAPPDATA%` location is what Qt's `GenericConfigLocation` usually resolves to; it was not checked on this machine.

## The page

![GSLIB Toolbox page with the kt3d panel](images/gslib-toolbox.png)

- **Program list** (left): the GSLIB programs that have a schema. Choose one to open its panel. Each program keeps its own panel and console; different programs can run at the same time.
- **Form**: the program's parameters, in `.par` order. Repeat groups (variogram structures, cutoffs) grow and shrink with their count field.
- **Run / Cancel**, a status line, the **console** (stdout and stderr, live), and a **Results** list. Activating a result opens it in a chart page.

The form values are stored in a *parameter set* object for the program (tree group "Parameter sets"). The panel reopens with the program's latest parameter set.

## Bound fields: linked, overridden, pinned

A field with a role is bound to a project object. Its marker and tooltip say which:

| State | Meaning | How you get there |
|---|---|---|
| **Linked** | Shows the current value of the source object (for example "Model 'Cu sph+exp' rev 7, converted: exp range ×3"). Follows every change of the source | Default for a bound field |
| **Overridden** | Your value is kept; the source no longer controls the field | Type in the field |
| **Pinned** | Frozen at the source's current value; it does not follow later changes | Right-click → Pin current value |

Right-click → **Relink to source** returns a field to Linked. **Relink all** drops every override in the form. The first override and each relink are undo steps; later typing in an already overridden field is saved with the parameter set when you run.

What is bound (see [../schema-grammar.md §5](../schema-grammar.md#5-bindings) for the full list):

| Role | Source | Example fields |
|---|---|---|
| data | active dataset, exported as a GeoEAS file; columns of the X/Y/Z roles, the selected variables, the selected weight set, trimming limits | `datafl`, `ixl iyl izl`, `ivrl`, `iwt`, `tmin tmax` |
| grid | active grid definition | `nx xmn xsiz` … |
| variogram | active model, converted to GSLIB units (practical ranges, `ang1..3`, `c0`) | `nst`, `c0`, structures |
| search | longest structure of the model (practical ranges and angles) | `radius radius1 radius2`, `sang1..3` |
| transform | the dataset's transform table, written as a `.trn` file | `itrans`, `transfl`, tails |
| seed, count | the project seed sequence (odd, distinct per run); realization count | `seed`, `nsim` |
| cutoffs | quantiles of the declustered distribution, or the indicator set's cutoffs | `thresholds`, `cdf` |
| output | the run directory, short file names | `outfl` |

Column numbers in the form are 1-based indices of the exported GeoEAS file, not of the dataset in memory.

Some details of the binding:

- **2D data on a grid at `zmn ≠ 0`.** For programs with a data Z column and a grid Z axis (kt3d, sgsim, sisim, ik3d, cokb3d, …), when the dataset has no Z column and the exported `zmn` is not 0, the export gets an extra column "z (grid zmn)" and the Z field binds to it ([conventions.md §4](../conventions.md#4-grids)).
- **Large coordinates.** When any coordinate exceeds 1e5 in magnitude, the export subtracts an origin shift (a multiple of 1000 below the data minimum) so that GSLIB's single-precision reads stay exact; imports add it back.
- **Missing values** in point data are exported as 1e30 and the trimming limits are bound to `tmin = -1e21`, `tmax = 1e21`, so the sentinel lies strictly above `tmax` and is trimmed both by programs that test `value >= tmax` and by those that test `value > tmax` (gamv's pair loop, ik3d, bivplt, sasim, sisim_gs). A GridStack written for postsim or gam has missing cells as -1e30, below `tmin` (postsim tests only `value < tmin`). Programs without trimming limits (bootavg, bootcorr, maps, rotcoord, scatsmth) read the sentinel as a value; leave missing rows out of their data.
- **Standardised sills** (`isill`) default to 0 in gamv, gam, varmap and newvarmap, as in the native engines. With `isill = 1` the imported variogram is marked "standardized" and the run notes say so: a model fitted to it has a total sill near 1.
- **Indicator programs** (ik3d, sisim, …) without an indicator model set get the active model copied to every cutoff, with a warning.
- **cokb3d** with a coregionalization model fills the secondary and residual blocks from it; without one, the active model fills both (recorded as an approximation).

### Refusals

When the model cannot be written exactly in the program's format, the form shows a refusal and **Run** is blocked. Examples:

- the model has an error nugget (`gw.convert.error_nugget`);
- a structure type GSLIB does not have (`gw.convert.unsupported_type`);
- more than 4 structures (`gw.convert.too_many_structures`);
- a normal-score program (sgsim, sgsim_fc, …) and a total sill ≠ 1 (`gw.convert.sill_not_normalized`).

A refusal stops blocking Run once every field it names is overridden, or when a binding option resolves it: the sill and error-nugget refusals end with a pointer to the switch below ("set Sill policy to Rescale (or As is) under Binding options …", "tick Fold error nugget under Binding options …"). The full list of refusal codes is in [conventions.md §3.5](../conventions.md#35-refusals).

### Binding options

Programs with a variogram or a seed have a **Binding options** box above the form:

| Control | Programs | Meaning |
|---|---|---|
| Sill policy | normal-score programs (sgsim, sgsim_fc, …) | **Require a total sill of 1** (default: refuse otherwise), **Rescale the sills to 1** (c0 and every cc divided by the total sill; recorded as an approximation), **As is** (sills written unchanged; recorded as a warning) |
| Fold error nugget | every program with a variogram | Adds the model's error nugget to `c0`; kriging then becomes exact at the data points (recorded as an approximation) |
| Seed | programs with a seed | **Project seed sequence** (default: drawn from the project at run time) or **Fixed** (the value given) |

The options are kept per program for the session (not saved with the project). A change re-binds the form at once. Non-default options are written to the run notes as "binding option: sill policy rescale", "binding option: fold error nugget", so a [re-run](getting-started.md#re-running-stale-results) repeats them. `gwb gslib run` has the same switches: `--sill-policy require|rescale|as-is` (or `--rescale-sill`, `--sill-as-is`), `--fold-error-nugget`, `--seed N`.

## Loading a .par file

**Load .par...** (next to Run) reads a GSLIB parameter file of the program into the form:

- fields that are bound become **overridden** (📌; 🔒 when the value equals the source): grid, variogram, search, cutoffs, seed, trimming limits;
- the **data file and its columns** (and a realizations input with its `nx`, `ny`, `nz`, and an input transform table) **stay linked** while the project binds them, because the file's column numbers describe its own data file, not the exported one. Type in such a field afterwards to override it as usual; without an active dataset the file's values are used;
- unbound fields and output file names take the file's values. A relative input file name that exists next to the `.par` file becomes that full path (it is copied into the run directory at run time);
- the change is one undoable edit of the program's parameter set. The console lists what was overridden and what stayed linked.

The file is refused, and the form left alone, when its title names another program ("Parameters for SGSIM" in the kt3d form; family titles such as SGSIM for `sgsim_fc` or VARMAP for `newvarmap` are accepted), when it ends before the program's last parameter line or a line has too few values, or when a number field holds text (the message gives the line). Lines after the last parameter are ignored with a console note, as GSLIB ignores them (gtsim's proportion-curve block). An `Int` field written as `10.0` is read as 10. A block that the program reads only for some values is skipped as the program skips it: cokb3d with model type MM1 (`imodel = 1`) has no residual variogram block, and its file reads and is written back the same way. `gwb gslib bind|run <program> --par FILE` does the same: the file's values are pinned, except the project inputs above and the output names.

## Running

**Run** re-binds the form with your overrides kept, writes the `.par` file, runs the executable in a short staging directory (`<temp>/gwr/<8 hex>`, because GSLIB reads file names into 40-character variables), and then copies everything into `runs/<run id>/` in the project.

A run **succeeds when every declared output exists and parses**. The exit code is recorded but not used to decide success, because many GSLIB programs exit with 0 after an error.

The run record (tree group "Runs") keeps the operation, the parameters after binding, the `.par` text, the bindings (field → source object and revision, overridden or not), the seed, the console tail, the exit code and notes (conversions, approximations, binding options).

When an input changes, the results of a run turn stale. Right-click one → **Re-run** repeats the run through the same orchestrator with its recorded values on the current revisions of the same input objects (dataset, model, grid definition, transform table, …, the same variables and weight set, the recorded seed and binding options) and updates the results in place: the grid or table keeps its id and name, a points output overwrites the dataset column of the same name, declus overwrites the weight set its summary names. Programs that write to the dataset take two undo steps (the dataset update and the import), as any run does. See [Re-running stale results](getting-started.md#re-running-stale-results).

Running a program is not undoable. The objects it adds are: undo removes them, the run record stays.

## Results as objects

| Output kind | Becomes | Programs (examples) |
|---|---|---|
| `points` | new columns on the dataset; declus weights become a weight set (rows declus trimmed, written as -999, have no weight) | declus, nscore, kt3d jackknife (`koption = 2`), backtr |
| `cross_validation` | a cross-validation object (same view and ME/MSE/MSSE summary as the native one); the dataset is not changed, so nothing goes stale | kt3d `koption = 1` |
| `transform_table` | a transform table (`.trn`) | nscore, sgsim |
| `grid` | a grid (UNEST → missing); kt3d, kb2d and cokb3d grids get the native band names `estimate`, `variance` and a run note that the variance is the noise-free kriging variance | kt3d, kb2d, ik3d, cokb3d, postsim, postsim2 (native band names, see [Simulation](simulation.md#gslib-postsim-and-postsim2)), dual3d (`koption = 0`: the file has no header, the nx·ny·nz values are read in grid order as the band `estimate`; every node is estimated) |
| `realizations` | a realization stack | sgsim, sisim, lusim, sasim, dssim, ellipsim, gtsim (categorical realizations on the geometry of its input stack), fluvsim (facies codes; x/y from the grid, Z is the stratigraphic axis fluvsim uses: nz layers of 1/nz, a relative position in [0, 1), not an elevation, said in the run notes), anneal (the final image of each realization, see below) |
| `experimental` | an experimental variogram (opens in the Variogram Studio); lag il of gamv is centred on (il − 2)·xlag, as in `vw.directional` | gamv |
| `experimental_gridded` | an experimental variogram with one curve per grid step (azimuth and dip from `ixd, iyd, izd` and the cell sizes), lags at k·\|step\|, pairs counted once (engine `gslib_gam`). With a GridStack in the project, gam reads the newest stack and takes its geometry; `isim` picks the realization | gam |
| `varmap` | a variogram map | varmap, newvarmap |
| `model_curve` | validated only, not stored (a run note says so) | vmodel, bigaus |

`gwb gslib list` shows the roles and outputs of each schema. Programs with no output entry (plots, …) run and keep their files in the run directory, but nothing is imported. Output files that cannot be read honestly are named above the form in amber ("… is not imported, it stays in the run directory: …") and in the run notes: the dual3d jackknife output (`koption > 0`), the fluvsim geometry, proportion and well files.

`anneal` writes a snapshot of every realization each `reportInterval` iterations and one when it stops, so the number of grids in its file depends on convergence. The Workbench counts the iterations of each realization in the console and imports only the last snapshot of each, the final image (the training image's codes). If the console does not tell the counts (and there is more than one realization and `reportInterval` < `maxIterations`), the file stays in the run directory with a run note.

A dataset change made by a run (new columns or weights) is two undo steps: the dataset update and "Import <program> results".

## Known limits

- `gamv` and `varmap` schemas: one variable per run (direct variograms only), no indicator cutoff field, no declustering weights.
- Overriding grid fields (`nx`, `xmn`, …) by hand while a grid definition is bound: since wave 4 (E-D-4) the outputs are read on the **effective** grid, the one written to the `.par`; the run log has the warning "grid fields overridden: outputs are read on the effective grid …". Without an active grid definition the typed grid fields define the output grid (realizations import too).
- Programs that read a realization stack (`postsim`, `postsim2`, `gam`, `gtsim`, `pixelplt`, `addcoord`) show an **Input GridStack** list under Binding options, newest first. Until you pick one the newest stack is used (and a newer one is followed); a pick is kept while that stack exists, then the newest is used again. Pin `datafl` (`infile`, `datafile`) to read a file of your own. `gwb gslib run` has `--stack NAME|ID`.
- Programs that read a value at every grid node (`kt3d.extfl` for ktype 2/3, `sgsim` / `sgsim_fc` `lvmfl` for ktype 2-4, `cokb3d` / `newcokb3d` `secfl` (icoloc 1) and `lvmfl` (ilvm 1), `postik.distin`, `sisim_lm.prmfl`, `sasim.secfl`, the `anneal` training image, the `pfsim` conditional distributions) show one **grid input** row per file under Binding options: pick a Grid (and its band), a GridStack (and a realization) or a Dataset whose rows are the grid nodes (and a column). The values are written as the file in GSLIB grid order and its column field is set to 1. The grid must have the program's geometry (nx, ny, nz, origin, cell size), else Run is blocked with both geometries in the message; a node without a value blocks the run too (postik: written as -9.9999, unestimated). The object is an input of the run: when it changes, the results turn stale and Re-run writes it again. Until you pick an object the form's file name is used. `postik` results are imported on the picked grid's geometry (the cutoffs must be those of the ik3d run). `gwb gslib run` has `--grid-input SLOT=NAME|ID[:BAND|REALIZATION|COLUMN]` (slots: `drift`, `secondary`, `lvm`, `ccdf`, `prior`, `training`). For `sasim` with vertical averaging (`vertAvgFlag` = 1) the grid is one layer: nx × ny × 1 with the program's x/y geometry (a Dataset: nx·ny rows).
- `pfsim` and `anneal` take their realizations (p-fields, initial images) from the input GridStack, which also gives nx, ny, nz and the realization count; a grid input must have the same size. `pfsim` results are imported as a GridStack on that geometry. `trans` transforms the dataset unless you pick a GridStack under Binding options (it starts at "(none)"); with a stack its realizations are transformed and imported as a GridStack (`gwb gslib run trans --stack NAME`).
- Not imported: the `dual3d` jackknife output, the `fluvsim` side files, `addcoord`, and `trans` with point data: find them in the run directory. `anneal` results (the final images) are imported as a GridStack on the input stack's geometry.
- Process-tree cancel is tested on Windows and Linux (process group); macOS is untested.
