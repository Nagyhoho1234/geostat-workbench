# Geostatistics Workbench: plan

Repository: `geostat-workbench` (new and separate, D10). Written 2026-12-27 as the plan; the body below is kept as written. **Status: implemented**, see [Status at m11.1](#status-at-m111). Where the body differs from what was built, [decisions.md](decisions.md) (D1–D50) and [open-decisions.md](open-decisions.md) record the outcome.

## Status at m11.1

All waves (0–4) and the later rounds are done, on local `main` (nothing pushed, D25). Tests at `m11.1`: Windows 1394, Linux 1389 CTest tests, all passing.

| Step | Tag | Outcome |
|---|---|---|
| Wave 0: contracts C1–C7, skeleton | `contracts-v1` | done |
| Wave 1: WS1–WS6, WS7a | `i1` (`contracts-v2`) | done, 910 tests |
| Wave 2: WS7b, WS8, WS9, WS10 | `i2` (`contracts-v3`) | done, links 1 and 3, 990 tests |
| Wave 3: WS11, WS12 | `i3` (`contracts-v4`) | done, all four links |
| Wave 4: validation, packaging, docs | `m6` | done, 1052 tests, ZIP package |
| Decisions D21–D26 applied, product gaps | `m7` | done |
| Integration review fixes (rounds A, B, C; D27) | `m8` | done, 1138 tests |
| External bug review fixes (Neon, 76 findings) | `m9` | done |
| Linux port, leftovers rounds 1–2 (D28–D45) | `m10` | done, Windows 1330, Linux 1326 |
| Indicator kriging, CRS, Surfer options, GSLIB E18 importers, LNK1235 mitigation (D46–D50) | `m11` | done, Windows 1394, Linux 1390 |
| LNK1235 root cause proven, `/INCREMENTAL:NO` guard | `m11.1` | done, Windows 1394, Linux 1389 |

Per-milestone changes: [../CHANGELOG.md](../CHANGELOG.md). Review rounds: [review/](review/README.md).

What's next:

1. Push and CI: decide when to push and enable `.github/workflows/ci.yml` (D25, E9, E10; VS version on the runners).
2. macOS: first compile and test run (`macos-clang`, gfortran GSLIB; E15, E19, E33).
3. Windows installer tool, chosen at release (E-P-4).
4. The rest of [open-decisions.md, Still open](open-decisions.md#still-open): Surfer differences left in the Gridding Studio copy (V-F3 ties, lattice12 natural neighbour, minimum-curvature tension), gridding-software PRs (E12), unused contract types at the first breaking change, GSLIB outputs left unimported.

**Precedence.** `DECISIONS.md` is binding. This plan reuses parts of `FUSION_PLAN.md` by reference: its inventory (§1), conventions (§2.5), licensing (§4.3), testing (§5), risks (§7) and appendices. FUSION_PLAN's architecture (merging into gridding-software, gfortran, 2D first, Qt-free rewrites, no Qt Charts) is **superseded** wherever this document differs.

**Effort legend** (as in FUSION_PLAN): **S** ≤ 3 days, **M** 1–2 weeks, **L** 3–6 weeks, **XL** > 6 weeks, for one developer who knows the code.

**Pinned sources** (checked on 2026-12-27):

| Source | Path | Commit | Licence (file evidence) |
|---|---|---|---|
| gridding-software | `C:\gridding\gridding-software` | `208454d` on `review-fixes` (FUSION_PLAN pinned `346295a`; the branch has moved on since) | `LICENSE`: "LessStrict Proprietary Software License", clause 2(a) forbids redistribution |
| gslib-reborn | `C:\gridding\fusion\gslib-reborn` | `7a2f144` | Stanford 1996 notice in the program sources; Statios 2003 notice in `sgsim/sgsim2.f`, `sgsim2.inc` |
| WinGslib-heritage | `C:\gridding\fusion\WinGslib-heritage` | `766c7ec` | MIT, © 2026 Zsolt Zoltán Fehér |
| VarioWin-heritage | `C:\gridding\fusion\variowin-heritage` | `8931e6b` | MIT, © 2026 Zsolt Zoltán Fehér |

Contents: [0 Summary](#0-summary) · [1 Product](#1-product-definition) · [2 Common interface](#2-the-common-interface) · [3 Variogram model](#3-unified-variogram-model-3d) · [4 Repository and modules (D13)](#4-repository-layout-and-module-structure-proposes-d13) · [5 3D scope](#5-3d-scope) · [6 Build and CI](#6-build-ci-packaging) · [7 Phases](#7-phased-plan) · [8 Parallel implementation](#8-parallel-implementation-plan) · [9 Testing](#9-testing-and-validation) · [10 Licensing and open questions](#10-licensing-attribution-open-questions) · [11 Risks](#11-risks-updated) · [12 First two weeks](#12-first-two-weeks)

---

## 0. Summary

**What it is.** Geostatistics Workbench is a desktop application with a CLI. It covers the whole workflow, 2D and 3D: data → declustering and transforms → experimental variography → variogram modelling → kriging and gridding → simulation → checking the results. It is built from **copies** of four codebases:

- the GSLIB Fortran programs, run out of process;
- WinGslib's schema engine, its forms and its 9 Qt Charts views;
- VarioWin's variography core and workflow;
- Gridding Studio's gridding and kriging libraries.

The copied C++ is **reused, not rewritten** (D16). Each part sits behind one **common interface** so that it can see the others.

**The common interface in one paragraph.** Every component reads and writes one **session model** (`gw_model`, Qt-free C++23). The model holds:

- datasets, with weights and transforms;
- unified variogram models;
- experimental variograms;
- 2D/3D grids and realization stacks;
- run records.

Algorithms, native or GSLIB, are **operations** described by the WinGslib schema grammar, extended with **roles**. Before an operation runs, a **binder** fills every role-tagged field from the session (data file and columns, grid, variogram structures, seed, transform table). After the run, **importers** turn the declared outputs back into session objects, linked to the run that produced them. Bound fields stay linked until the user overrides them, so a model refitted in the Variogram Studio updates every open GSLIB form. All edits are undoable commands. Each change raises a typed event and marks the objects that depend on it as stale. The project is one versioned directory (`.gwproj`).

**Toolchain decision.**

- **Windows: MSVC (VS 2026, `cl.exe`) for C++.** ifx needs the MSVC `link.exe` and the MSVC runtime in any case, the user's environment is already `vcvars64.bat` + `vars.bat`, and both WinGslib and VarioWin were built with MSVC. It also removes the MSYS2 problems recorded in the memory file: the libgdal/libpodofo pseudo-relocation crash, the OpenBLAS/OpenMP start-up guard, and libgfortran hangs.
- **Linux:** GCC with ifx.
- **macOS:** AppleClang with Homebrew gfortran.
- **The Fortran runs out of process** (D1), so the C++ and Fortran toolchains never have to be ABI-compatible. They are built as two CMake projects.
- **Cost:** gridding-software has never been compiled with MSVC in CI. Phase 0 includes a compile spike.

**Phases:**

| Phase | Effort |
|---|---|
| P0 skeleton + ifx CI | M |
| P1 contracts and session model | L |
| P2 GSLIB binding | L |
| P3 application v1 | L |
| P4 3D estimation and gridding | XL |
| P5 native simulation | L–XL |
| P6 validation and release | M |

About **8–11 months for one developer**. With 6–8 parallel agents (§8) the calendar time is about 4–5 months, and review becomes the bottleneck.

---

## 1. Product definition

### 1.1 Features and where they come from

| Area | Feature | Source | How it is reused |
|---|---|---|---|
| Data | GeoEAS / CSV / GDAL vector import, 2D and 3D points, multiple variables | VarioWin `vw_io_legacy/geoeas_reader`, WinGslib `GeoEasData`, GS `gs_io` | GS `gs_io` for GDAL formats; one new GeoEAS codec in `gw_model` (both GeoEAS readers stay as references only, see §4.3) |
| Data | Location map, histogram, probability plot, Q-Q, scatter, bivariate plot | WinGslib `src/gui/charts/*` (Qt Charts) | Kept (D15), fed from the session |
| Declustering | Cell (2D and 3D), polygonal (2D) | VarioWin `vw_geometry` | As is, behind `IDeclusterer` |
| Declustering | `declus` | GSLIB | External, plus oracle |
| Transforms | Log, normal score (forward) | VarioWin `vw_transform` | As is. Back-transform with tail options is **new** |
| Experimental variography | Directional (2D/3D, tolerance, weights, 5 measures), 2D variogram surface | VarioWin `vw_variogram` | As is. Bandwidths `bandh/bandv` are added for `gamv` parity |
| Experimental variography | Polar grid, 4 estimators, cross-variograms, KD-tree, cancellable | GS `gs_gridding/variogram_exp` | As is, behind the same API (D7) |
| Experimental variography | `gamv`, `gam`, `varmap` | GSLIB | External; results open in the Variogram Studio (link 2) |
| Model | Unified 3D model, 13 structure types, error and micro nugget | New (`gw_model`) | Converters to and from GS / VarioWin / GSLIB |
| Fitting | Powell with bounds and 3 objectives (default); Levenberg–Marquardt, isotropic / 2D anisotropic / 3D with fixed angles | GS `variogram_autofit`; VarioWin `vw_model/auto_fit` | Both behind `IVariogramFitter` (D8) |
| Estimation, 2D | 14 gridding methods incl. OK/SK/UK/external drift, point/block, faults, cokriging, indicator kriging; cross-validation | GS `gs_gridding` | As is. The kriging configuration comes from the unified model (link 4) |
| Estimation, 3D | OK/SK 3D point and block kriging into block models; 3D cross-validation | **New** (`gw_estim`), validated against `kt3d` | — |
| Simulation | All 14 GSLIB simulation programs, 2D and 3D | GSLIB, external | From day one |
| Simulation | Native SGSIM, SISIM, postsim, 3D | **New** (P5), statistical parity (D11) | — |
| GSLIB Toolbox | 48 schema forms + 8 new ones, `.par` I/O, backend discovery, run console | WinGslib `src/core/*`, `ParameterFormWidget`, `schemas/` | As is, plus roles and binding |
| Checking | Variogram and histogram reproduction of realizations; cross-validation reports | New workflow composed from VarioWin views, WinGslib charts and GS `cross_val` | Link 2 |
| Grids | Grid / block model view (2D map; XY/XZ/YZ slices; 3D voxel view); GRD/GeoTIFF/GeoEAS/VTK export | GS `gs_io`; WinGslib `PixelMapChartView`; VarioWin `PixelMapWidget`; GS `gs_view3d` voxel pass (optional, later) | Link 4 |
| Project | One `.gwproj` project; `.vwproj` importer; `.par` import | New; VarioWin `gui/Project.cpp` as importer reference | — |
| Samples | GSLIB `data/*.dat`; VarioWin `GOSSAN.DAT`, `PCA.DAT`, `X1.VAR`, `MODEL.GRD` (D17: redistributable); GS `samples/` | Copied with provenance | — |

**Not in scope:** Gridding Studio's map composer, CAD, printing, contour maps, terrain/hydrology, LiDAR, OGC services and drillhole library. The Workbench is not a second Gridding Studio. GS grid operations (`gs_gridops`) are left out of v1; adding them later is possible (§4.3).

### 1.2 Platforms and toolchains

| Platform | C++ | Fortran (GSLIB) | Qt | Other dependencies |
|---|---|---|---|---|
| Windows x64 | **MSVC 19.5x (VS 2026), C++23 `/std:c++latest`** — fallback VS 2022 17.14 on CI if VS 2026 runner images are not available (unverified) | **ifx 2025.3** (`vcvars64.bat` → `compiler\2025.3\env\vars.bat intel64`), MSVC `link.exe` | Qt 6.8 LTS `msvc2022_64` official binaries (ABI-compatible with the v14x toolsets) incl. **Qt Charts** | vcpkg manifest: gdal, proj, geos, cgal, eigen3, nlohmann-json, catch2; later vtk, pybind11 |
| Linux x64 (Ubuntu 24.04) | GCC 14 | **ifx 2025.3** from Intel's apt repository | apt `qt6-base-dev`, `qt6-charts-dev` | apt packages as in GS CI |
| macOS arm64 | AppleClang (Xcode 16) | **gfortran** (Homebrew `gcc`) — only here (D3–D5, round 2) | Homebrew `qt` (contains Charts) | Homebrew |

**Why MSVC on Windows and not MinGW (decision):**

1. ifx on Windows produces MSVC-ABI objects and must link with Microsoft `link.exe` and the MSVC CRT. A MinGW C++ build would therefore need **two** complete environments on every Windows build machine and CI runner: MSYS2 plus Visual Studio.
2. The MSYS2 stack carries known, recurring defects: the libgdal-39/libpodofo pseudo-relocation crash, which needs the rebase/no-ASLR copy step in every build directory and next to the `.pyd`; OpenBLAS committing 128 MB per OpenMP thread (`cmake/OmpGuard.cmake`); and LLD import-order quirks. vcpkg's MSVC GDAL does not pull in podofo or OpenBLAS by default.
3. WinGslib and VarioWin are MSVC/Qt 6.8.3 code (their CI says so). Only the gridding-software libraries are new to MSVC.
4. Qt Charts is available as an official MSVC binary. MSYS2 also packages it, so this point is neutral.

**C++ and Fortran differ on purpose.** GSLIB executables are separate processes driven by `.par` files. No Fortran object is ever linked into a C++ target. On macOS, AppleClang C++ and gfortran-built executables coexist the same way. The only shared contract is the file formats (`.par`, GeoEAS) and the process invocation (§2.6).

**Cost of the decision:** gridding-software's 7 imported libraries have only been built with GCC and Clang. Its CMake does have `MSVC` branches (`cmake/CompilerWarnings.cmake:22`, `StandardProjectSettings.cmake:81`), but no CI job compiles with MSVC. P0 includes an MSVC compile spike on `gs_core` + `gs_expr` + `gs_geom` + `gs_gridding`. Expected work: GCC-isms, `<windows.h>` macro clashes, `std::` special-math availability (`GS_HAVE_STD_SPECIAL_MATH`), and warnings-as-errors. **Fallback** if the spike shows more than about 2 weeks of work: clang-cl, which takes the same MSVC ABI and the same environment.

---

## 2. The common interface

### 2.1 Design principles

1. **One session, many views.** No component keeps a private copy of shared state. VarioWin's `Project`, WinGslib's `MainWindow` state and GS's `GeostatSession` idea are all replaced by `gw::Project`.
2. **Reuse behind adapters.** The copied libraries keep their own types and namespaces: `gs::gridding::VariogramModel`, `vw::VariogramModel`, `vw::Dataset`, WinGslib's `ProgramSchema`/`QVariantMap`. Adapters in `gw_engines` and `gw_gslib` convert at the boundary. This is what "reused behind a common interface, not rewritten" means in code. It also keeps fixes portable back to the source repositories (D18).
3. **One parameter grammar for everything.** WinGslib's schema grammar (fields, options, help, sequence) describes GSLIB programs **and** native operations. Native operations have no `.par` sequence. As a result, `ParameterFormWidget` renders every operation, and role binding works the same way for both.
4. **Values flow by reference, not by copy-paste.** A form field bound to a role shows the session value and a link marker. Editing the field turns it into an override, and "Relink" restores the binding.
5. **Every result has a provenance.** Native and external runs both write a `RunRecord`. Derived objects store `(input id, input revision)` pairs, so staleness can be detected.

### 2.2 Shared value types (`gw_model`, Qt-free)

The sketches below are contract drafts. Names are final, details can still change in P1 review.

```cpp
// gw/model/ids.hpp
namespace gw {
using gs::core::Result;            // reused from the copied gs_core (types.hpp)
using gs::core::JobContext;        // progress + cancellation (job.hpp)

struct ObjectId { std::array<std::uint8_t,16> uuid; /* ==, <, hash, to_string */ };
using Revision = std::uint64_t;    // bumps on every committed change of an object

enum class ObjectKind : std::uint8_t {
    Dataset, VariogramModel, IndicatorModelSet, CoregionalizationModel,
    ExperimentalVariogram, VariogramMap, GridDef, Grid, GridStack,
    TransformTable, DeclusterResult, CrossValidation, RunRecord, ParameterSet };

template <class T> struct Ref { ObjectId id; };          // typed handle; resolved via Project
struct Dependency { ObjectId id; Revision rev; };        // what a derived object was built from
}
```

```cpp
// gw/model/dataset.hpp — points are always 3D-capable
namespace gw {
struct Column { std::string name; std::vector<double> values; /* NaN = missing */ };

enum class ColumnRole : std::uint8_t { X, Y, Z, Variable, Weight, Secondary, Other };

struct WeightSet {                        // e.g. cell declustering result
    std::string name; std::vector<double> w;
    std::optional<ObjectId> producer;     // DeclusterResult / RunRecord
};
struct TransformTable {                   // normal score (or other) lookup, shared with GSLIB .trn
    enum class Kind { NormalScore, Log } kind;
    std::string source_variable; std::optional<std::string> weight_set;
    std::vector<std::pair<double,double>> table;   // (z, y) sorted, as in a GSLIB .trn file
    struct Tail { int option; double param; } lower, upper; double zmin, zmax;
};
struct Dataset {
    std::string name;
    std::vector<Column> columns;
    std::map<ColumnRole, std::vector<std::size_t>> roles;   // X/Y/Z single; Variable/Weight many
    std::vector<WeightSet> weights;                          // declustering weights live with the data
    std::vector<Ref<TransformTable>> transforms;            // normal-score tables etc.
    std::optional<std::array<double,3>> origin_shift;        // set on GSLIB export (float32 safety)
    bool is3d() const;
};
}
```

```cpp
// gw/model/grid.hpp — one grid definition for 2D grids and 3D block models
namespace gw {
struct GridDef {                // GSLIB-compatible: cell centres, x fastest, then y, then z
    std::int64_t nx=1, ny=1, nz=1;
    double xmn=0, ymn=0, zmn=0;  // centre of the first cell = first node in gs::core::GridGeometry
    double xsiz=1, ysiz=1, zsiz=1;
    double azimuth = 0;          // reserved (rotated grids); must be 0 in v1, GSLIB has none
    bool is2d() const { return nz == 1; }
    gs::core::GridGeometry to_gs2d() const;        // rows=ny, cols=nx, xmin=xmn, xmax=xmn+(nx-1)xsiz
    static GridDef from_gs2d(const gs::core::GridGeometry&);
};
struct Grid {                    // estimate, variance, E-type, … one or more named float64 bands
    GridDef def; std::vector<std::string> band_names;
    std::vector<std::vector<double>> bands;   // size nx*ny*nz each, NaN = no data (UNEST mapped)
};
struct GridStack {               // realizations; memory-mapped file backend in v1
    GridDef def; std::int64_t nreal; std::filesystem::path storage; // float32, realization-major
    // running mean/variance cached; accessors return spans per realization or per node
};
}
```

```cpp
// gw/model/experimental.hpp — one result type for every engine (D7)
namespace gw {
enum class Estimator : std::uint8_t { Semivariogram, Covariance, Correlogram, Madogram,
                                      GeneralRelative, PairwiseRelative, Logarithmic, Indicator,
                                      StandardizedSemivariogram };
struct Direction3 {              // GSLIB convention: azimuth CW from north, dip positive up (§3.3)
    double azimuth=0, az_tol=90, bandh=1e21, dip=0, dip_tol=90, bandv=1e21; };
struct LagBin { double lag_center, mean_distance; std::int64_t pairs; double weight_sum;
                double value, head_mean, tail_mean, head_var, tail_var; };
struct DirectionalCurve { Direction3 dir; Estimator est; std::string head, tail; std::vector<LagBin> lags; };
struct ExperimentalVariogram {
    std::vector<DirectionalCurve> curves;
    double lag_spacing, lag_tol; int nlags;
    enum class Engine { PolarGrid, Directional, GslibGamv, GslibGam, GriddedNative } engine;
    std::vector<Dependency> inputs;     // dataset + weight set + transform revision
};
struct VariogramMap { GridDef lag_grid; Estimator est; std::vector<double> values, pairs; };
}
```

The unified variogram model is specified in §3. `IndicatorModelSet` (one model per cutoff, for ik3d/sisim) and `CoregionalizationModel` (direct + cross models, for cokb3d) are containers of it.

```cpp
// gw/model/run_record.hpp — every operation, native or GSLIB
namespace gw {
struct RunRecord {
    std::string operation;           // "gslib.sgsim", "native.declus.cell", "native.krige3d"
    enum class Backend { Native, Gslib } backend;
    std::string backend_version;     // e.g. "gslib-reborn 7a2f144 / ifx 2025.3.0 20251010 /O2"
    nlohmann::json parameters;       // final values after binding (and the written .par text)
    nlohmann::json bindings;         // field -> {role, source object id, revision, overridden?}
    std::vector<std::int64_t> seeds;
    std::filesystem::path workdir;   // runs/<id>/ inside the project
    enum class State { Pending, Running, Succeeded, Failed, Cancelled, Interrupted } state;
    std::vector<ObjectId> outputs;   // objects created by importers
    std::string log_tail; std::chrono::system_clock::time_point started, finished;
};
}
```

### 2.3 Project, change notification, undo

```cpp
// gw/model/project.hpp
namespace gw {
enum class ChangeKind { Added, Modified, Removed, StalenessChanged, RunStateChanged, ActiveChanged };
struct ChangeEvent { ObjectId id; ObjectKind kind; ChangeKind change; Revision rev; };

class Project {
public:
    // Read
    template <class T> const T* get(Ref<T>) const;
    std::vector<ObjectId> list(ObjectKind) const;
    std::string name_of(ObjectId) const;  Revision revision_of(ObjectId) const;
    bool is_stale(ObjectId) const;                 // some Dependency.rev != current revision

    // Write — only through commands, so every edit is undoable
    Result<void> execute(std::unique_ptr<gs::core::ICommand>);   // ICommand reused from gs_core
    Result<void> undo();  Result<void> redo();
    bool can_undo() const; bool can_redo() const;

    // Notification (Qt-free; gw_ui adapts it to a QObject signal)
    using Listener = std::function<void(std::span<const ChangeEvent>)>;
    int subscribe(Listener); void unsubscribe(int);

    // Run log (append-only, not part of undo)
    ObjectId begin_run(RunRecord);  void finish_run(ObjectId, RunRecord::State, std::vector<ObjectId> outputs);

    // Persistence
    static Result<Project> open(const std::filesystem::path& gwproj_dir);
    Result<void> save();  Result<void> save_as(const std::filesystem::path&);
};

// Generic commands every component uses
std::unique_ptr<gs::core::ICommand> add_object(Project&, ObjectKind, std::any value, std::string name);
std::unique_ptr<gs::core::ICommand> replace_object(Project&, ObjectId, std::any new_value);  // merges consecutive edits (slider drags)
std::unique_ptr<gs::core::ICommand> remove_object(Project&, ObjectId);
std::unique_ptr<gs::core::ICommand> set_binding_override(Project&, ObjectId paramset, std::string field, std::optional<nlohmann::json>);
}
```

- **Events are batched per command.** One `execute()` delivers one span of events. Listeners never see half-applied state.
- **Staleness:** when an object's revision bumps, every object whose `Dependency` list names it gets `StalenessChanged` (also sent when it becomes fresh again). Nothing is recomputed automatically, because a GSLIB `sgsim` with 100 realizations must not start because someone nudged a sill. The UI shows a stale badge and offers "Re-run with current inputs", which replays the RunRecord with fresh bindings.
- **Undo scope:**
  - Undoable: edits to models, datasets (column roles, weight sets), parameter sets and binding overrides; adding or removing result objects.
  - Not undoable: run execution itself. The RunRecord log and the run directories stay; undoing "add result" removes only the object from the project.
  - The undo stack is a small new class over `gs::core::ICommand`. GS's `gs_scene/command_stack.hpp` cannot be reused because it includes `document.hpp`, `cad_nodes.hpp` and `map_frame.hpp` (verified).
- **Threading:** the project is mutated on the UI thread only. Jobs get immutable snapshots (`std::shared_ptr<const T>`) of their inputs and post results back as commands.

### 2.4 Operations and the parameter-binding mechanism

**Operation descriptor.** Each operation is a schema file in WinGslib's grammar (`ProgramSchema.h`: `fields`, `sequence`, `options`, `help`, `greedy`, `itemFieldsRef` fragments) with two optional extensions that the `.par` engine ignores:

```json
{
  "program": "sgsim", "executable": "sgsim", "title": "SGSIM",
  "backend": "gslib",                       // or "native" (no "sequence"; dispatched to a C++ service)
  "fields": [ … unchanged … ],
  "sequence": [ … unchanged … ],
  "bindings": {
    "data":      { "file": "datafl", "x": "ixl", "y": "iyl", "z": "izl",
                   "variables": ["ivrl"], "weight": "iwt", "secondary": "isecvr",
                   "trim": ["tmin", "tmax"] },
    "grid":      { "x": ["nx","xmn","xsiz"], "y": ["ny","ymn","ysiz"], "z": ["nz","zmn","zsiz"] },
    "variogram": { "nst": "nst", "nugget": "c0", "structures": "structures",
                   "shape": "gslib3d-2line", "normalize_sill": true },
    "search":    { "radii": ["radius","radius1","radius2"], "angles": ["sang1","sang2","sang3"],
                   "from": "variogram-major-structure" },
    "transform": { "flag": "itrans", "table_file": "transfl", "tails": ["zmin","zmax","ltail","ltpar","utail","utpar"] },
    "seed": "seed", "count": "nsim",
    "outputs": [ { "field": "outfile", "kind": "realizations", "grid": "grid", "count": "nsim",
                   "unest": -99.0, "back_transformed": true },
                 { "field": "transfl", "kind": "transform_table", "when": "itrans==1" } ]
  }
}
```

**Role vocabulary.** This is a closed enum in `gw_gslib/roles.hpp`. A new role is a contract change (§8.4).

| Role group | Field roles | Session source | Output kinds (importers) |
|---|---|---|---|
| `data` | file, x, y, z, variables[], weight, secondary, trim | active `Dataset`, its column roles, the selected `WeightSet` | `points` (adds columns to a dataset: declus weights, nscore values, kt3d cross-validation), `transform_table` (`.trn`) |
| `grid` | x/y/z triples | the active `GridDef` (or "copy from grid object") | `grid` (kt3d, postsim E-type/variance, ik3d), `realizations` (sgsim/sisim/… → `GridStack`) |
| `variogram` | nst, nugget, structures, shape | active unified model, converted (§3.4); `IndicatorModelSet` for nested shapes; `CoregionalizationModel` for cokb3d | `experimental` (gamv/gam output → `ExperimentalVariogram`), `varmap` (→ `VariogramMap`), `model_curve` (vmodel output, used in tests and overlays) |
| `search` | radii, angles | derived from the model's longest structure, or the session search ellipsoid | — |
| `transform` | flag, table_file, tails | the dataset's `TransformTable`, written as `.trn` | `transform_table` |
| `seed` / `count` | seed, nsim | project seed sequence (odd, distinct per run, recorded) | — |
| `cutoffs` | thresholds, cdf | quantiles of the declustered distribution (ik3d/sisim/postik) | — |
| `output` | any FilePath | the run directory, short names | as declared |

**Variogram shapes** found in the 48 schemas (verified):

| Shape | Description | Schemas |
|---|---|---|
| `gslib3d-2line` | `it cc ang1 ang2 ang3` / `aa aa1 aa2` | kt3d, sgsim, sgsim_fc, lusim, sasim, bigaus, vmodel, gammabar, varscale |
| `gslib2d-1line` | `it cc ang aa a2` | kb2d |
| `indicator-nested` | per cutoff `nst c0` + structures; uses `_fragments/variogram_structure_indicator.json` | ik3d, sisim, sisim_gs, sisim_lm |
| `coreg-fixed` | two fixed top-level groups `secondaryStructures` and `residualStructures` | cokb3d |

14 schemas have an `nst` field, plus cokb3d (`secNst`/`residNst`). None has role annotations today; all are added in P2.

Item field names differ between schemas, so a `variogram` binding names them explicitly through an optional `"item_fields"` map. For example, bigaus uses `ahmax ahmin avert`, and sasim has a second, indicator structure group `iit icc iang1…`. gammabar and varscale reach the same 2-line shape through `_fragments/variogram_structure_blockavg15.json`. All of this was verified in the schemas.

**Binder API** (`gw_gslib`, Qt Core, because it uses WinGslib's `QVariantMap` values unchanged):

```cpp
namespace gw::gslib {
struct BindingContext {                 // what the user has "active" — set by the UI or the CLI
    Ref<Dataset> data; std::vector<std::string> variables; std::optional<std::string> weight_set;
    std::optional<Ref<VariogramModel>> model; std::optional<Ref<IndicatorModelSet>> indicator_models;
    std::optional<Ref<GridDef>> grid; std::optional<Ref<TransformTable>> transform;
};
struct FieldBinding { std::string field; Role role; ObjectId source; Revision rev;
                      bool overridden = false; std::vector<std::string> notes; /* conversions */ };
struct BoundParameters {
    QVariantMap values;                   // exactly what WinGslib's writeParFile() consumes
    std::vector<FieldBinding> bindings;   // shown as link markers in the form
    std::vector<std::string> warnings;    // e.g. "sills rescaled to 1 for SGSIM on normal scores"
};
class Binder {
public:
    Result<BoundParameters> bind(const ProgramSchema&, const BindingContext&, const gw::Project&,
                                 const QVariantMap& user_values,          // current form content
                                 const std::set<std::string>& overrides); // fields the user pinned
};
class RunOrchestrator {                    // wraps WinGslib ProcessRunner + BackendRegistry
public:
    // stage: run dir, GeoEAS export with origin shift, .trn export, .par (writeParFile), stdin file
    // run:   ProcessRunner::run / runViaStdin by schema.invocation, OMP_NUM_THREADS explicit
    // check: declared outputs exist and parse (never the exit code); import; RunRecord
    ObjectId start(gw::Project&, const ProgramSchema&, const BoundParameters&, JobContext&);
};
}
```

**Native operations use the same path.** For example, `native.declus.cell` has a `.json` with `fields` and `bindings` but no `sequence`. The binder fills it, and a registered C++ service consumes the values:

```cpp
namespace gw {
class IOperation {                  // gw_engines; implemented by adapters around copied code
public:
    virtual std::string_view id() const = 0;                          // "native.vario.directional"
    virtual Result<std::vector<ObjectId>> run(Project&, const nlohmann::json& bound_values,
                                              JobContext&) = 0;
};
class IExperimentalEngine { public: virtual Result<ExperimentalVariogram>
    compute(const Dataset&, const ExpVarParams&, JobContext&) = 0; };   // PolarGrid (GS), Directional (VarioWin), GslibGamv
class IVariogramFitter { public: virtual Result<FitResult>
    fit(const ExperimentalVariogram&, const VariogramModel& start, const FitSpec&, JobContext&) = 0; }; // Powell (GS), LM (VarioWin)
class IDeclusterer { public: virtual Result<WeightSet> run(const Dataset&, const DeclusParams&, JobContext&) = 0; };
class IEstimator { public: virtual Result<Grid> run(const Dataset&, const VariogramModel&, const KrigeParams&, const GridDef&, JobContext&) = 0; };
class ServiceRegistry { /* id → factory; enumerated by UI and CLI */ };
// contracts-v3 (I2, additive): IEstimator::run_notes(), cross_validate(..., const GridDef*),
// IVariogramMapEngine (gs.polar_grid.map, gslib.varmap); gw::app::register_all_services
// (libs/gw_app) is the one registration used by the GUI and gwb. See conventions.md §6b.
// contracts-v4 (I3, additive): ISimulator::run_notes(); SimParams gains max_previous_nodes,
// categorical, global_distribution, zmin/zmax, tails and weight_set (honoured by native.sgsim /
// native.sisim); ReproductionCheck::realizations (.gwproj reproduction_check schema 2). See §6c.
}
```

The fourth engine, `GslibGamv`, is the GSLIB `gamv` run through the orchestrator. Because of it, "compute the experimental variogram with GSLIB" is one menu choice and not a separate workflow.

**Form behaviour** (WinGslib's `ParameterFormWidget`, reused with a thin wrapper `BoundFormWidget` in `gw_ui`):

- Bound fields get a link icon and a tooltip naming the source, for example "Model 'Cu sph+exp' rev 7, converted: exp range ×3".
- Typing in a bound field marks it as overridden (pin icon). "Relink" clears the override.
- On a `ChangeEvent` for a source object, every open form re-binds. Values change only in fields that are still linked.
- Repeat groups (`structures`) are rebuilt from the model, so the structure count follows the model.
- Conversion refusals (§3.4) show inline on the variogram section and block "Run" until the user resolves them. The user can choose a convertible model, or accept a documented approximation that is then recorded in the RunRecord.

### 2.5 The four links end to end

**Link 1 — VarioWin-fitted model → every GSLIB form**

1. In the Variogram Studio (VarioWin's tabs) the user computes directional variograms. This runs `IExperimentalEngine::Directional`, the VarioWin `computeExperimentalVariogram` behind an adapter, and gives an `ExperimentalVariogram` with `inputs = {dataset rev, weight set}`.
2. Auto-fit runs `IVariogramFitter` (Powell by default; LM = VarioWin `autoFit3D`/`autoFitAnisotropic`). The adapter converts `vw::VariogramModel` to the unified model (§3.4.2), and `replace_object` commits it, which bumps the revision.
3. The project emits `Modified(model)`. Every open GSLIB form (kt3d, sgsim, sisim via the indicator set, …) whose `variogram` binding points at this model re-binds:
   - `nst`, `c0` and the `structures` repeat group are rewritten in GSLIB units: practical ranges, ang1/2/3, `aa/aa1/aa2`;
   - the search radii follow if `search.from` is set.
4. On Run, the RunRecord stores the model id and revision and the converted values. Later model edits mark the run's outputs stale.

**Link 2 — GSLIB outputs → VarioWin for checking**

1. A Toolbox `gamv` or `varmap` run declares `outputs: [{kind: experimental}]` or `[{kind: varmap}]`. The `gamv` importer parses GSLIB's output: per variogram a title line, then lag index, distance, value, pairs, head mean, tail mean (head/tail variances where printed). It creates an `ExperimentalVariogram` with `engine = GslibGamv`.
2. The Variogram Studio lists every `ExperimentalVariogram` in the project, whatever its engine. Opening the gamv result shows it in VarioWin's Variogram tab next to the native curve. Fitting works on it unchanged, because the result type is shared.
3. For realizations (sgsim/sisim → `GridStack`), "Check reproduction" runs the gridded variogram engine on each realization along the session's directions. That engine is new native code, written from the method; `gam` is the external alternative. It overlays the model, the data's experimental variogram and the realization envelope (P5/P50/P95), using `VariogramChartView` and VarioWin's `LineChartWidget`, and draws histogram reproduction with `HistogramChartView`. The check itself is saved as an object, so it can be re-opened.

**Link 3 — shared data and one project**

- **Declustering.** Running VarioWin cell declustering (native) or GSLIB `declus` (external, weight column imported through `points`) adds a `WeightSet` to the dataset. Every form with `data.weight` (gamv, nscore, sgsim, declus, histplt, …) gets `iwt` = the column index of that weight set in the GeoEAS file the binder exports.
- **Normal scores.** A native nscore (VarioWin forward + new back-transform) creates a `TransformTable` and a `Y_ns` column.
  - SGSIM forms bind `itrans` and `transfl` to it. The binder writes the table as a `.trn` file, and the user chooses between "let SGSIM transform with the same weights" (`itrans=1` + `iwt`) and "use my normal scores" (`itrans=0`, variable = `Y_ns`, native back-transform on import).
  - A `.trn` produced by GSLIB `nscore`/`sgsim` is imported as a `TransformTable` and linked to the run.
- **One project** holds datasets, weights, transforms, models, the VarioWin session (experimental parameters and curves, fit settings), every GSLIB parameter set (with overrides) and every RunRecord with its run directory. `.vwproj` files are imported into it.

**Link 4 — gridding with the same model; GSLIB grids are normal grids**

- "Krige" uses the active unified model.
  - **2D grid:** `gw_engines::GsKrigingAdapter` converts the model to `gs::gridding::VariogramModel` (§3.4.3, exact for any 3D anisotropy restricted to the horizontal plane) and calls the copied `grid_kriging` / `grid_kriging_stddev` unchanged. This is the Surfer-validated path; the Surfer-compatible std-dev option is §10.3.
  - **3D block model:** new `gw_estim::Krige3D`.
  - **External:** `kt3d` with the same model through link 1.
- GS's other 13 gridding methods (IDW, minimum curvature, RBF, …) are available on 2D data through the same adapter.
- Output from kt3d, postsim, ik3d and sgsim is imported as `Grid` / `GridStack`: GeoEAS grid order x→y→z→realization; UNEST −999/−99 → NaN; origin shift added back. These are the same types that native kriging produces, so viewing, comparing (difference grid), cross-plotting, exporting (GRD/GeoTIFF via `gs_io`, VTK `.vti`) and use as an external drift or secondary variable all work the same.

### 2.6 Project format `.gwproj` (version 1)

```text
MyStudy.gwproj/
├── project.json          # {"format":"gwproj","version":1,"app":"0.1.0", objects:[…], active:{…}, seeds:{…}}
├── objects/<uuid>.json   # one per object: kind, name, revision, dependencies, payload (models, params, exp. variograms)
├── data/<uuid>.gwcol     # binary column store: JSON header + little-endian float64 columns
├── grids/<uuid>.gwgrid   # JSON header (GridDef, bands) + float64 bands; GridStack = float32, memory-mappable
├── runs/<uuid>/          # par, stdin, exported inputs, outputs, console log, run.json (RunRecord)
└── undo/                 # not persisted (undo is per session)
```

- Writes are atomic: write to `*.tmp`, then rename. `project.json` is written last.
- Each object carries its own `schema_version`. Migration functions live in `gw_model/migrate.cpp`.
- A single-file `.gwpz` (zip of the directory) is offered for sharing.
- `.vwproj` is imported one way. `.par` import reads any GSLIB parameter file through `readParFile` into a parameter set.
- A run is recorded as `Running` before it starts. On reopen, `Running` becomes `Interrupted`.

---

## 3. Unified variogram model (3D)

### 3.1 Data structure

```cpp
// gw/model/variogram.hpp
namespace gw {
enum class StructureType : std::uint8_t {   // GS's 11 non-nugget types + GSLIB hole effect
    Spherical, Exponential, Gaussian, Linear, Power, Logarithmic, Quadratic,
    RationalQuadratic, Wave /* GS: 1 - sin h / h */, Cubic, Pentaspherical,
    HoleEffectCos /* GSLIB it=5: 1 - cos(pi h) */ };

struct Anisotropy3 {          // GSLIB setrot semantics, degrees
    double azimuth = 0;       // ang1: major axis, clockwise from north (+Y)
    double dip = 0;           // ang2: positive tilts the major axis upward
    double plunge = 0;        // ang3: rotation about the (tilted) major axis
    double anis1 = 1;         // minor / major   (GSLIB anis1 = a_hmin / a_hmax)
    double anis2 = 1;         // vertical / major (GSLIB anis2 = a_vert / a_hmax)
};
struct Structure {
    StructureType type = StructureType::Spherical;
    double sill = 0;          // C (partial sill); Linear: C with slope S = C/A as in GS
    double length = 1;        // A: the length parameter **as used in the formula** (GS convention)
    double power = 1.5;       // Power only, 0 < p < 2
    Anisotropy3 aniso;
};
struct VariogramModel {
    double nugget_error = 0;  // GS C_err: smooths, appears in variance only by convention (§10.3)
    double nugget_micro = 0;  // GS C_micro: exact at data; = GSLIB c0, = VarioWin nugget
    std::vector<Structure> structures;
    bool vertical_defined = true;  // false when imported from a 2D-only source (GS, kb2d)
    std::string name, notes;

    double gamma(double dx, double dy, double dz) const;      // semivariogram
    double covariance(double dx, double dy, double dz) const; // for bounded models
    double total_sill() const; bool bounded() const;
    double practical_range(std::size_t i) const;              // A·3, A·√3, A, … for display
};
}
```

**Formula.** Let `d = (dx, dy, dz)` and `R` = the rotation of `setrot.f` without the anisotropy factors. Then `h_i = ‖diag(1, 1/anis1, 1/anis2) · R(az, dip, plunge) · d‖ / A_i`, and γ is the nugget plus `Σ f_type(h_i)`, where `f` is GS's component formula (`variogram_models.cpp`), plus `1 − cos(π h)` for `HoleEffectCos`. This equals GSLIB `cova3` (h/aa, `sqdist` with `rotmat`) term for term once lengths are converted. It also equals GS's 2D `anisotropic_distance` when dip = plunge = 0, because GS uses `u` along θ and `v·ρ` across it, with ρ = 1/anis1 and θ = 90° − az.

**Why lengths follow GS (A) and angles follow GSLIB:**

- **Lengths:** the reused kriging code (`gs_gridding`, Surfer-validated) consumes A directly, so 2D gridding stays bit-identical to Gridding Studio. Five of the 12 GS types have no practical range at all.
- **Angles:** for 3D, the GSLIB triple is the de-facto standard that GSLIB, VarioWin and most 3D packages share, and `setrot.f` is the rotation both GSLIB and VarioWin already implement. The UI shows practical ranges and either angle convention through a units toggle.

### 3.2 Range factors (shared by GSLIB and VarioWin)

| Type | GSLIB / VarioWin parameter | Unified A |
|---|---|---|
| Spherical (it=1) | a (practical = exact range) | A = a |
| Exponential (it=2) | a, `1 − exp(−3h/a)` | A = a / 3 |
| Gaussian (it=3) | a, `1 − exp(−3h²/a²)` | A = a / √3 |
| Power (it=4) | `cc·h^aa`; aa is the exponent | A = 1, p = aa (VarioWin: p = rangeMajor) |
| Hole effect (it=5) | `cc·cos(πh/a)` as covariance | type HoleEffectCos, A = a |
| Linear (GS) | — | GSLIB: Power, p = 1, `cc = C/A`; VarioWin: Power, exponent 1, `sill = C/A` |

### 3.3 Angle and direction conventions

| Convention | Major axis angle | Dip / plunge | Unified |
|---|---|---|---|
| GSLIB (model, `setrot.f`) | ang1 azimuth CW from north | ang2 dip (`beta = −ang2`), ang3 plunge | identical |
| VarioWin model (`vw_types/variogram_model.cpp`) | `angleDeg` CCW from +X | `ang2`, `ang3` as GSLIB (comments say so) | az = 90° − angleDeg |
| GS 2D (`variogram_models.cpp:33`) | θ CCW from +X | — | az = 90° − θ; dip = plunge = 0 |
| Experimental directions, VarioWin (`unitVectorFromAzimuthDip`) | "azimuth" is CCW from +X (`cos az, sin az`); dip positive up | — | az_gslib = 90° − directionDeg |
| Experimental directions, gamv | azimuth CW from north; dip sign per GSLIB doc | — | identical — **dip sign to be confirmed by a gamv oracle case in P1** |
| GS polar grid | angle CCW from +X | 2D only | az = 90° − angle |

Angles are reduced to `az ∈ [0°, 360°)`. Equivalent rotations are not normalised further, because the round-trip tests compare γ values, not parameters.

### 3.4 Conversion rules

All converters live in `gw_model/convention/*` (no dependency on Qt). Each returns `Result<T>` plus a list of `ConversionNote`s, which the UI shows and the RunRecord stores.

**3.4.1 GSLIB ↔ unified.**

- GSLIB → unified: `c0 → nugget_micro`, `nugget_error = 0`. Each structure becomes `(type, sill = cc, length` by §3.2, `az = ang1, dip = ang2, plunge = ang3, anis1 = aa1/aa, anis2 = aa2/aa)`. The 2D kb2d shape gives `dip = plunge = 0`, `anis2 = 1`, `vertical_defined = false`.
- Unified → GSLIB is the inverse. It is **refused** (an error, never a silent approximation) when:
  - the model contains Logarithmic, Quadratic, RationalQuadratic, Wave, Cubic or Pentaspherical;
  - `nugget_error > 0`. The user may choose "fold error nugget into c0"; that is recorded as an approximation, because the estimate at data points changes;
  - there are more than 4 structures (`MAXNST = 4`);
  - the target is kb2d and the model has dip/plunge ≠ 0 (use the §3.4.3 section instead);
  - for SGSIM/SISIM on normal scores, nugget + sills ≠ 1: the binder offers to rescale and notes it (`normalize_sill`).

**3.4.2 VarioWin ↔ unified.** `nugget → nugget_micro`. Each structure gives `az = 90° − angleDeg`, `dip = ang2`, `plunge = ang3`, `anis1 = rangeMinor/rangeMajor`, `anis2 = rangeVert/rangeMajor`, and A from §3.2 with `a = rangeMajor`. The reverse is refused for types outside {Sph, Exp, Gau, Pow, Linear→Pow}, and for `nugget_error > 0` (fold on request). Used by the LM fitter adapter, `.vwproj` import and VarioWin's views.

**3.4.3 Unified ↔ GS 2D (`gs::gridding::VariogramModel`).**

- **GS → unified:** az = 90° − θ, anis1 = 1/ρ, anis2 = 1, `vertical_defined = false`. Nuggets map one to one; types map one to one.
- **Unified → GS:** for each structure, build the 3×3 metric `M = Rᵀ D² R / A²` and take its **horizontal 2×2 block** `M_xy`. Its eigen-decomposition gives the 2D section ellipse: `A' = 1/√λ_min`, `ρ = √(λ_max/λ_min)`, θ = the direction of the λ_min eigenvector, CCW from +X.
  - This is **exact for every pair of points with dz = 0**, which is all of 2D gridding, including dipping or plunging 3D models.
  - When dip = plunge = 0 it reduces to `θ = 90° − az`, `ρ = 1/anis1`, `A' = A` (or the swap if anis1 > 1).
  - `HoleEffectCos` is refused, because GS has no such type and adding one would modify the copied library. That decision is left to D18.

**3.4.4 Indicator and coregionalization sets.** These are the same rules applied per member. For cokb3d an additional check runs: the linear model of coregionalization must be positive semi-definite. It is reported, never auto-fixed.

### 3.5 Round-trip test strategy

| Test | Method | Pass criterion |
|---|---|---|
| Parameter round trip | Property-based: 10,000 random models per convertible type set → GSLIB → unified, VarioWin → unified, GS → unified → GS | parameters equal within 1e-12 relative (angles mod 360) |
| Value equivalence (4 independent evaluators) | Random 3D lag vectors (incl. along/against axes, dz ≠ 0): `gw::VariogramModel::gamma` vs `vw::VariogramModel::evaluate(dx,dy,dz)` after conversion vs GS `evaluate(dx,dy)` (dz = 0) vs GSLIB `vmodel` output (oracle fixtures, directions with dip) | 1e-12 relative among the C++ evaluators; GSLIB tolerance class (relative 1e-4 or half the last printed digit) against `vmodel` |
| Section exactness | Dipping/plunging models → GS 2D via §3.4.3; compare γ for dz = 0 vectors | 1e-12 relative |
| Refusals | Each refusal case returns the documented error code | exact |
| Binder end to end | Unified model → bind kt3d/sgsim/ik3d/cokb3d/kb2d schemas → `writeParFile` → `readParFile` → GSLIB → unified | γ equality as above |
| Kriging equivalence | Same model through (a) GS 2D kriging, (b) `gw_estim` 3D kriging with nz = 1, (c) kt3d | (a)=(b) within 1e-10; vs kt3d GSLIB class |

---

## 4. Repository layout and module structure (proposes D13)

### 4.1 Layout

```text
geostat-workbench/
├── CMakeLists.txt  CMakePresets.json  vcpkg.json  LICENSE  NOTICE  CITATION.cff  README.md
├── PROVENANCE.json                 # one entry per imported file (§4.4)
├── LICENSES/                       # MIT-WinGslib.txt, MIT-VarioWin.txt, GSLIB-Stanford.txt, LessStrict.txt, Qt, …
├── cmake/                          # gw_add_library, gw_add_test (Catch2 + QtTest), options, warnings (adapted from GS cmake/)
├── libs/
│   ├── imported/                   # copied code, original namespaces kept
│   │   ├── gs_core/  gs_expr/  gs_geom/  gs_gridding/  gs_io/  gs_crs/  gs_mathtext/   (gridding-software)
│   │   ├── vw_core/                # vw_types, vw_geometry, vw_variogram, vw_transform, vw_model (VarioWin)
│   │   ├── vw_io/                  # legacy (geoeas_reader, surfer_grd — test reference only), gslib export
│   │   ├── vw_gui/                 # tab widgets, LineChartWidget, PixelMapWidget (VarioWin)
│   │   ├── wg_core/                # ProgramSchema, ParFile, BackendRegistry, ProcessRunner, GeoEasData (WinGslib)
│   │   └── wg_gui/                 # ParameterFormWidget, DataPreviewWidget, charts/* (WinGslib)
│   ├── gw_model/                   # NEW, Qt-free: session types, project, commands, events, persistence, conventions
│   ├── gw_engines/                 # NEW, Qt-free: service interfaces + adapters (GS, VarioWin), new native algorithms (back-transform, gridded variograms)
│   ├── gw_estim/                   # NEW, Qt-free: 3D kriging, 3D cross-validation; later gw_sim (SGSIM/SISIM)
│   ├── gw_gslib/                   # NEW, Qt Core: roles, binder, orchestrator, importers (uses wg_core)
│   ├── gw_app/                     # I2 (contracts-v3): app-level glue, register_all_services (engines + estim + gslib)
│   └── gw_ui/                      # NEW, Qt Widgets/Charts: session-aware panels wrapping wg_gui/vw_gui
├── apps/
│   ├── workbench/                  # GUI executable "Geostatistics Workbench"
│   └── gwb/                        # CLI: gwb data|declus|nscore|vario|fit|krige|gslib|project …
├── python/                         # pybind11 `geostat_workbench` (P6, optional)
├── schemas/
│   ├── gslib/                      # 48 WinGslib schemas + 2 fragments + 8 new; with "bindings"
│   └── native/                     # native operation schemas (fields + bindings, no sequence)
├── third_party/gslib/              # separate CMake project (Fortran); NOTICE; UPSTREAM; STATIOS-REFERENCE.md
├── samples/                        # gslib/ (data/*.dat), variowin/ (GOSSAN.DAT …), gridding/ (Diablo …)
├── tests/
│   ├── unit/<lib>/                 # Catch2 for new code; QtTest kept for imported Qt modules
│   ├── imported/{wingslib,variowin,gridding}/   # migrated source tests
│   ├── oracle/                     # GSLIB fixtures (generated), manifest.json, generator
│   ├── parity/                     # native vs oracle, 2D vs GS, Surfer fixtures
│   ├── links/                      # the four end-to-end links, headless
│   └── data/                       # shared small inputs (single owner, §8.4)
├── tools/                          # check_provenance.py, import_snapshot.py, resync_upstream.py, generate_gslib_oracle.py
└── docs/                           # architecture, schema grammar (from WinGslib ARCHITECTURE.md), conventions, user guide
```

### 4.2 Libraries and dependencies (D13 proposal)

```text
gs_core ─┬─ gs_expr ─┐
         ├─ gs_geom ─┴─ gs_gridding ─┐
         ├─ gs_crs, gs_mathtext ─ gs_io ─┐
vw_core ─┼───────────────────────────────┼─ gw_engines ─┬─ gw_estim
         └─ gw_model ────────────────────┘              │
wg_core (Qt Core) ─ gw_gslib (Qt Core; gw_model, gw_engines) ┤
wg_gui, vw_gui (Qt Widgets, Charts) ─ gw_ui (all above) ─ apps/workbench
apps/gwb ─ gw_gslib, gw_estim, gw_engines (Qt Core only, no Widgets)
```

**Rules:**

- `gw_model` depends only on `gs_core` and nlohmann_json. Nothing imported depends on `gw_*`.
- Only `gw_ui` and the GUI app link Qt Widgets or Charts.
- The CLI links Qt Core, because `wg_core` uses `QString`/`QVariantMap`/`QProcess`. That is acceptable, and the alternative would be a rewrite, which D16 rules out.

**Why five new libraries and not two:**

- The session model must be buildable and testable alone. It is the contract every agent compiles against (§8).
- The Qt-free engines and the Qt Core GSLIB layer have different dependency rules.
- `gw_estim` is the largest new-code area and the one most likely to be worked on in parallel.

### 4.3 What is copied, adapted, dropped

**gridding-software (library-level, from `review-fixes` `208454d`; re-synced after PR #1 merges):**

| Library | Take | Why / notes |
|---|---|---|
| `gs_core` | Whole | `Result`, `JobContext`, `ICommand`, `GridGeometry`/`Grid2D`, number parsing. Contract-locked in GS; also frozen here |
| `gs_gridding` | Whole (19,722 lines) | Kriging, 14 methods, polar variograms, Powell AutoFit, cross-validation. Unchanged except MSVC portability fixes |
| `gs_expr` | Whole | Needed by `grid_func.cpp` (verified `#include "../../gs_expr/src/vm.hpp"`) |
| `gs_geom` | Whole | `grid_triang`/`grid_natneigh`/`pipeline_core` include `../../gs_geom/src/triangulation.hpp` (CGAL, verified) |
| `gs_io`, `gs_crs`, `gs_mathtext` | Whole | GRD 6/7, GeoTIFF, ASCII grid I/O. `gs_io` links `gs_crs` + `gs_mathtext` (verified) |
| `gs_view3d` | **Later (P4), file-level**: `voxel_pass.*` only | 3D voxel display; VTK optional |
| Not taken | `gs_scene`, `gs_render2d`, `gs_worksheet`, `gs_automation`, `gs_gridops`, `gs_drillhole`, `gs_pointcloud`, `gs_ogc`, apps, Python SDK | Map/CAD document, renderer and others are out of scope. `gs_gridops` can be added later as a whole library |
| `cmake/` | `helpers.cmake`, `CompilerWarnings.cmake`, `Options.cmake` pattern (tri-state deps) | Adapted (`gw_` prefix); `OmpGuard.cmake` dropped (MinGW only) |

**WinGslib (file-level, `766c7ec`):**

| File(s) | Destination | Status |
|---|---|---|
| `src/core/ProgramSchema.{h,cpp}`, `ParFile.{h,cpp}`, `BackendRegistry.{h,cpp}`, `ProcessRunner.{h,cpp}` | `libs/imported/wg_core/` | Verbatim, then small adaptations: an extra optional `backend`/`bindings` JSON passthrough in `loadProgramSchema` (it must keep unknown keys accessible); a process-tree kill on cancel |
| `src/data/GeoEasData.{h,cpp}` | `wg_core/` | Verbatim; used by `DataPreviewWidget`; the new GeoEAS codec in `gw_model` is the session path |
| `src/core/ConfigManager.{h,cpp}` | `wg_core/` | Adapted: the hard-coded `C:/Codename_EpicFury/...` default is replaced by the bundled `bin/gslib` |
| `src/gui/ParameterFormWidget.{h,cpp}` | `wg_gui/` | Verbatim + hooks: per-field decoration (link/pin), value-changed-by-user signal |
| `src/gui/charts/*` (ChartView + 8 views + `VariogramChartView`) | `wg_gui/charts/` | Verbatim; fed by adapters in `gw_ui` |
| `src/gui/DataPreviewWidget.*` | `wg_gui/` | Verbatim |
| `src/gui/MainWindow.*`, `SettingsDialog.*`, `src/main.cpp` | — | Dropped; reference for the Toolbox panel and the settings page |
| `schemas/*.json`, `schemas/_fragments/*` | `schemas/gslib/` | Verbatim snapshot, then `bindings` added per file |
| `tests/*` (75 files incl. 48 `test_schema_*`, fixtures) | `tests/imported/wingslib/` | QtTest kept; backend dir set by CMake to the built `third_party/gslib` output. The test reading the absent `Statios/WinGslib/p5a2.par` uses GSLIB sample `.par` files instead |
| `ARCHITECTURE.md` | `docs/schema-grammar.md` | Adapted |

**VarioWin (file-level, `8931e6b`, under `VarioWinReborn/`):**

| File(s) | Destination | Status |
|---|---|---|
| `src/core/vw_types/*` (dataset, experimental_variogram, variogram_model, grid2d, grid_rasterize) | `libs/imported/vw_core/` | Verbatim. `variogram_model.cpp` gets the **Stanford notice** (setrot.f reconstruction, D20) |
| `src/core/vw_geometry/*` (cell, polygon declustering) | `vw_core/` | Verbatim; `cell_declustering.{hpp,cpp}` get the Stanford notice ("Direct port of declus.f's per-cell-size inner loop", verified). Needs GEOS |
| `src/core/vw_variogram/*` | `vw_core/` | Adapted: add `bandh/bandv` to `DirectionalParams`, a `JobContext` hook for cancellation |
| `src/core/vw_transform/*` | `vw_core/` | Verbatim; back-transform is new in `gw_engines` |
| `src/core/vw_model/auto_fit.*`, `cross_validation.*`, `ordinary_kriging.*` | `vw_core/` | Verbatim; LM fitter via adapter; LOO kept as an independent check of GS cross-validation |
| `src/io/legacy/*`, `src/io/gslib/*` | `libs/imported/vw_io/` | Verbatim; `surfer_grd` and `geoeas_reader` used in tests only (GS `gs_io` is the product path) |
| `src/io/gdal/*` | — | Dropped (`gs_io` covers it) |
| `src/gui/*TabWidget.*`, `LineChartWidget.*`, `PixelMapWidget.*` | `libs/imported/vw_gui/` | Adapted: tabs take their data from `gw_ui` session adapters instead of `MainWindow`/`Project` |
| `src/gui/Project.*` | `gw_model/import/vwproj.*` | Adapted into a one-way importer |
| `src/gui/MainWindow.*`, `main.cpp` | — | Dropped |
| `tests/*` (29 test files + fixtures `GOSSAN.DAT`, `PCA.DAT`, `X1.VAR`, `MODEL.GRD`) | `tests/imported/variowin/`, `samples/variowin/` | QtTest kept; GDAL tests dropped |

**gslib-reborn (`7a2f144`) → `third_party/gslib/`:** the take/drop lists of FUSION_PLAN §4.2 apply, with these changes:

- **(U1)** `sgsim/sgsim2.f` and `sgsim2.inc` are **kept** in `third_party/gslib/sgsim/` as reference sources. They are not built, and `STATIOS-REFERENCE.md` states their origin and the Statios notice.
- `xgam/` also exists at the repository root (verified), next to `added/xgam`. Both are dropped.
- The ifx build scripts' flags are carried into CMake (§6.1).

### 4.4 Provenance format

`PROVENANCE.json` (machine-checked by `tools/check_provenance.py` in CI):

```json
{
  "sources": {
    "gridding-software": {"url": "github.com/Nagyhoho1234/gridding-software", "commit": "208454d", "license": "LessStrict-Proprietary"},
    "wingslib":          {"url": "github.com/Nagyhoho1234/WinGslib-heritage", "commit": "766c7ec", "license": "MIT"},
    "variowin":          {"url": "github.com/Nagyhoho1234/variowin-heritage", "commit": "8931e6b", "license": "MIT"},
    "gslib-reborn":      {"url": "github.com/Nagyhoho1234/gslib-reborn", "commit": "7a2f144", "license": "GSLIB-Stanford-1996"}
  },
  "files": [
    {"path": "libs/imported/vw_core/vw_geometry/src/cell_declustering.cpp",
     "source": "variowin", "source_path": "VarioWinReborn/src/core/vw_geometry/src/cell_declustering.cpp",
     "sha256_at_import": "…", "status": "verbatim+notice", "notices": ["stanford-gslib"],
     "note": "Direct port of declus.f inner loop (header comment)"}
  ]
}
```

- `status` is one of `verbatim | verbatim+notice | adapted | reference-only`.
- The checker verifies:
  - every file under `libs/imported/`, `schemas/gslib/`, `third_party/gslib/` and `samples/` has an entry;
  - `verbatim` hashes still match;
  - files flagged `stanford-gslib` contain the notice text;
  - no file is listed twice.
- Imports happen as **snapshot commits** (one per source, unchanged files, message carries the URL and commit), followed by separate adaptation commits. This is FUSION_PLAN §4.1's method.

---

## 5. 3D scope

| Component | What "3D" means | Exists | Must be written |
|---|---|---|---|
| Data model | xyz points; 2D = no Z role | VarioWin `DataPoint.z` optional | `gw::Dataset` (new type, trivial) |
| Variogram model | Per-structure 3D anisotropy (ang1–3, anis1–2) | VarioWin `evaluate(dx,dy,dz)`; GSLIB | Unified model + converters (§3) |
| Experimental, directional | azimuth/dip, tolerances, bandwidths | VarioWin directional engine is 3D (dip) | `bandh/bandv`, KD-tree pair search for large 3D sets |
| Experimental, map | 3D variogram volume (varmap `nxlag, nylag, nzlag`) | VarioWin surface is 2D; GS polar is 2D | 3D lag-grid map (new, small); GSLIB `varmap` external |
| Experimental, gridded | Along grid axes and diagonals (`gam`) | none native | New gridded engine (for realizations, link 2) |
| Fitting | 3D ranges and angles | VarioWin `autoFit3D` (ranges only, angles fixed); GS Powell is 2D | Powell over unified parameters (generic objective over curves in 3D directions; angles optional) — new code in `gw_engines` reusing GS's Powell routine if it is separable (to verify in P1), else a new small Powell |
| Declustering | 3D cells | VarioWin `cellWeightsForSize3D` | Nothing; polygonal stays 2D (documented) |
| Transforms | dimension-free | VarioWin forward | Back-transform + tails (new) |
| Kriging | SK/OK, point and block (discretisation nx×ny×nz), ellipsoid search, octants, max per octant, 3D cross-validation | GS kriging is 2D (`PipelinePoint{x,y,z}` = x, y, value); VarioWin OK is 2D point | **`gw_estim::Krige3D` new** (Eigen LDLT; KD-tree; JobContext; parallel over blocks). UK/external drift in 3D is P6+ |
| Simulation | 3D grids | GSLIB external (all programs are 3D) | Native SGSIM/SISIM 3D (P5) |
| Grids | `GridDef` nx·ny·nz; `GridStack` | GS `Grid2D`; viewer-only `VoxelGrid3D` | `gw::Grid`, `GridStack`, GeoEAS grid codec, VTK `.vti` writer |
| Views | Slices XY/XZ/YZ with slider; 3D voxel | WinGslib `PixelMapChartView` (2D), VarioWin `PixelMapWidget` (2D) | Slice controller in `gw_ui`; 3D voxel view (VTK, from `gs_view3d/voxel_pass`) in P4, optional build feature |
| 2D gridding | stays 2D | GS 14 methods | Adapter only |

Limits that stay in place: GS's 14 gridding methods remain 2D (no 3D IDW/RBF in v1), and polygonal declustering remains 2D.

---

## 6. Build, CI, packaging

### 6.1 Structure

- **C++ project** (root `CMakeLists.txt`, `LANGUAGES CXX C`, C++23, CMake ≥ 3.28). Presets: `msvc-release`, `msvc-debug`, `linux-gcc`, `macos-clang`, `asan` (Linux).
- **Fortran project** `third_party/gslib/CMakeLists.txt` with `project(gslib LANGUAGES Fortran)`. It is a **separate configure**, pulled in by `ExternalProject_Add` when `GW_BUILD_GSLIB=ON|AUTO`, or built standalone by CI and consumed as an artifact (`GW_GSLIB_BIN_DIR=…`). C++ developers therefore never need a Fortran compiler.
- **ifx flags** (from the user's scripts, `build_all.bat`/`build_all.sh` and `smoke_test/rebuild*.bat`):
  - Windows `/O2 /heap-arrays0 /libs:static /threads`, plus `/F17179869184` (16 GB stack reserve, as `build_all.bat`);
  - Linux `-O2 -heap-arrays 0 -static-intel`.
  - **No OpenMP** by default (`GSLIB_OPENMP=OFF`). `build_all.bat` passes only `/Qopenmp-link:static`, which links the runtime but does not enable the directives, so the user's `bin_opt` is very likely serial too (**to be confirmed**). OpenMP stays off until `/iaco/` is fixed and serial = parallel is shown (FUSION_PLAN R3).
  - Static Intel runtime: no Intel DLLs to redistribute.
- **Source fixes** in the copied Fortran, applied for all compilers (harmless for ifx):
  1. `dssim/dssim.f:428-429` tab continuation;
  2. `gslib/acorni.f` `!$OMP THREADPRIVATE(/iaco/)`;
  3. `sisim_lm` `readparm` crash (gfortran) investigated. Until fixed, `sisim_lm` is **excluded on macOS** and marked unavailable in the Toolbox there.
- **`gslib_build.json`** records compiler, version, flags and source commit. It is embedded in RunRecords and oracle manifests.

### 6.2 CI matrix (GitHub Actions)

| Job | Runner | Steps | Gates |
|---|---|---|---|
| `gslib-windows-ifx` | `windows-2025` | Restore cache `C:\Program Files (x86)\Intel\oneAPI` (key: ifx version); otherwise the oneapi-ci pattern: download the HPC Toolkit offline installer (2025.3.0.378, the URL Intel's `oneapi-src/oneapi-ci` uses), `installer.exe -s -a --silent --eula accept --components intel.oneapi.win.ifort-compiler -p=NEED_VS2022_INTEGRATION=0 -p=NEED_VS2026_INTEGRATION=0` (exact property names **to verify** against oneapi-ci); `vcvars64.bat` + `vars.bat intel64`; configure/build `third_party/gslib` with Ninja | 49 programs built; artifact `gslib-win-x64` |
| `gslib-linux-ifx` | `ubuntu-24.04` | Intel apt repo (`apt.repos.intel.com/oneapi`), `intel-oneapi-compiler-fortran-2025.3`, `source setvars.sh`; build | 49 programs; artifact; **oracle regeneration + determinism gate** (compare with committed fixtures) |
| `gslib-macos-gfortran` | `macos-15` | `brew install gcc`; `FC=gfortran-14`; build minus `sisim_lm` | 48 programs; fixture comparison at GSLIB class with a triage list |
| `build-windows-msvc` | `windows-2025` | Developer shell (`ilammy/msvc-dev-cmd`), `jurplel/install-qt-action` Qt 6.8 `msvc2022_64` + `qtcharts`, vcpkg with binary cache (GitHub Actions cache), configure/build, download `gslib-win-x64`, ctest | all labels incl. `gslib_live`, `links` |
| `build-linux-gcc` | `ubuntu-24.04` | apt deps incl. `qt6-charts-dev`, offscreen; `gslib-linux-x64` artifact | all labels |
| `build-macos` | `macos-15` | Homebrew deps; `gslib-macos-arm64` artifact | all labels; `gslib_live` excludes `sisim_lm` |
| `sanitizers` | `ubuntu-24.04` | ASan/UBSan, no GSLIB | `gslib_live` skipped |
| `provenance` | `ubuntu-24.04` | `tools/check_provenance.py`, licence header check | must pass |

- The GSLIB jobs are skipped when `third_party/gslib/**` is unchanged and the artifact cache hits (key = hash of the tree + compiler version).
- **Qt Charts** is an explicit dependency (`find_package(Qt6 REQUIRED COMPONENTS Core Widgets Charts Test)`), installed through `install-qt-action`'s `modules: qtcharts` on Windows. Licence note in §10.2.

### 6.3 Packaging

| Platform | Package | Contents |
|---|---|---|
| Windows | `windeployqt` + `cmake --install` + WiX/MSI (or Inno Setup) | App, CLI, `bin/gslib/*.exe` (static Intel runtime), `share/geostat-workbench/{schemas,samples}`, `LICENSES/`, GSLIB sources or a source link + notices |
| Linux | AppImage (`linuxdeploy-plugin-qt`) and a `.tar.gz` | Same |
| macOS | `.app` via `macdeployqt` + notarisation (later) | gfortran-built GSLIB; `libgfortran` bundled, or GSLIB linked with `-static-libgfortran -static-libgcc` |

A first-run check runs `BackendRegistry::rescan` on the bundled directory and shows the missing programs. A "custom backend directory" setting lets the user point at their own `bin_opt`.

---

## 7. Phased plan

| Phase | Content | Effort | Milestone | Depends on |
|---|---|---|---|---|
| **P0** Skeleton + toolchain | Repo, CMake + presets, vcpkg, snapshot imports with provenance, `third_party/gslib` CMake with ifx (Win/Linux) and gfortran (macOS), CI matrix, MSVC compile spike of `gs_*`, imported tests building | M | **M0**: CI green on 3 platforms; 49 GSLIB programs built with ifx on Windows and Linux; imported unit tests run | — (D19: starts now) |
| **P1** Contracts + session model | `gw_model` (ids, project, commands, events, persistence), unified model + converters + round-trip tests, engine/fitter interfaces + adapters (polar, directional, Powell, LM, cell/polygon declustering, nscore), GeoEAS codec, oracle fixtures v1 (ifx) | L | **M1**: headless decluster → nscore → directional variogram → fit → model saved in `.gwproj`; converter tests vs `vmodel` green | P0 |
| **P2** GSLIB binding | Roles in all schemas, 8 new schemas (`dual3d dssim fluvsim iksim newcokb3d backtr2 addcoord2 postsim2`), binder, orchestrator, importers, `gwb gslib …`; links 1 and 3 headless | L | **M2**: `tests/links/link1_*`, `link3_*` green; every schema with an executable runs headless with output checks | P1 contracts (can start on frozen headers in P1 week 2) |
| **P3** Application v1 | Shell, project tree, data view + charts, Variogram Studio (VarioWin tabs on the session), GSLIB Toolbox (bound forms, console, charts), undo/redo UI, save/load, `.vwproj` import; 2D grid view; link 2 for gamv/varmap | L | **M3**: on `cluster.dat` the full workflow in the GUI, incl. sgsim from the Toolbox with the fitted model; realizations shown | P1, P2 |
| **P4** 3D estimation + gridding | `Krige3D`, 3D cross-validation, 3D variogram map, Powell 3D, gridded variogram engine, GS gridding adapter (link 4), slice views, VTK voxel view (optional), exports, variogram-reproduction check (link 2 for realizations); Surfer-compatible std-dev option | XL | **M4**: kt3d parity in 3D (rotated anisotropic models); 2D kriging bit-identical to `gridding-cli` fixtures; all four links green | P1 (compute part ∥ P3) |
| **P5** Native simulation | SGSIM 3D (random path, multigrid, SK/OK, back-transform), SISIM, postsim; cancel/progress; written from Deutsch & Journel 1998 ch. V | L–XL | **M5**: ensemble statistical parity vs GSLIB (D11); 100 × 200³ realizations in the background | P4 kriging core |
| **P6** Validation + release | Three-way report (ours / Surfer / GSLIB), performance, packaging on 3 OS, docs, licence review, optional Python bindings | M | **M6**: release candidate | P5; Surfer track B–C done |

**Calendar:** single developer about 8–11 months. With §8's parallel plan (wave 1 = 7 agents, wave 2 = 6, wave 3 = 4) about 16–20 weeks, if the user's review keeps pace.

**Dependencies on the Gridding Studio tracks:**

| GS track | Effect on the Workbench |
|---|---|
| PR #1 (macOS CI fixes) | `gs_*` imports are taken from `review-fixes 208454d` now. After the merge, `tools/resync_upstream.py` re-imports from `master` once, before M1 |
| Surfer QA B–C | The 2D kriging baseline. Parity fixtures for link 4 come from it. Fixes found in phase F reach the Workbench through a resync, not by editing the copies first (D18 question) |
| Surfer block kriging (unresolved) | Workbench documents block kriging as "matches Gridding Studio; Surfer differs (open)". No Surfer parity claim |
| Quick wins (variogram model in SDK, CLI `--stddev-output`) | Useful for the Surfer harness; nothing in the Workbench waits for them |

---

## 8. Parallel implementation plan

Assumption: several AI coding agents work at the same time, each in its own git worktree and branch of `geostat-workbench`, coordinated by **one lead** (a human, or a lead agent with the human approving merges).

### 8.1 Contract-first step (wave 0)

These are frozen and merged **before** any parallel work starts. Every workstream compiles against them. Changes go through §8.4.

| # | Contract | Files | Content | Author | Review |
|---|---|---|---|---|---|
| C1 | Core types | `libs/imported/gs_core/**` (verbatim) + `libs/gw_model/include/gw/model/ids.hpp` | `Result`, `Error`, `JobContext`, `ICommand` (from GS, unchanged); `ObjectId`, `Revision`, `Ref<T>`, `Dependency`, `ObjectKind` | Lead | User signs off (short) |
| C2 | Session model | `gw/model/{dataset,grid,experimental,run_record,project}.hpp` | §2.2–2.3 types and the `Project` API (declarations + doc comments; implementation may be stubs) | Lead | User + one reviewer agent (fresh, not anchored) |
| C3 | Unified variogram model | `gw/model/variogram.hpp`, `gw/model/convention/*.hpp` | §3.1 struct, `gamma()` contract, converter signatures, the `ConversionNote` / refusal error codes | Lead | User (conventions) |
| C4 | Service interfaces | `gw/engines/services.hpp` | `IOperation`, `IExperimentalEngine`, `IVariogramFitter`, `IDeclusterer`, `ITransform`, `IEstimator`, `ISimulator`, `IVariogramMapEngine` (v3), `ServiceRegistry`, parameter structs | Lead | Reviewer agent |
| C5 | Schema grammar + roles | `docs/schema-grammar.md`, `schemas/README.md`, `gw/gslib/roles.hpp`, `schemas/bindings.schema.json` (JSON Schema for the `bindings` block) | Role enum, shapes, output kinds, `backend` key | Lead | User |
| C6 | Project format | `docs/gwproj-v1.md`, `gw/model/persistence.hpp` | §2.6 layout, file headers, versioning | Lead | Reviewer agent |
| C7 | Build conventions | `cmake/gw_helpers.cmake`, root `CMakeLists.txt` with **all** library and test directories pre-registered (`add_subdirectory` guarded by `if(EXISTS …/CMakeLists.txt)`) | `gw_add_library`, `gw_add_catch2_test`, `gw_add_qt_test`, labels | Lead | CI |

- **Duration:** about 5–7 working days, serial, including P0's skeleton.
- **Done when:** contracts compile on all three CI platforms with stub implementations, a header-only Catch2 test instantiates every type, and the user has approved C2, C3 and C5.

### 8.2 Workstreams

Ownership is exclusive: no two streams own the same file. `tests/data/` is owned by WS2 (oracle data) and the lead (everything else). Others request additions by PR.

| WS | Name | Scope | Owned directories | Consumes | Deliverables | Done = these pass | Ports (file-level) | Effort |
|---|---|---|---|---|---|---|---|---|
| **WS1** | Skeleton, CI, packaging | Presets, vcpkg, CI jobs, artifact flow, provenance checker, packaging scripts | `.github/`, `cmake/` (after C7), `tools/check_provenance.py`, `packaging/`, `vcpkg.json` | C7 | §6.2 matrix; packaging dry runs | CI green on 3 OS; provenance job fails on a planted unlisted file | GS `cmake/helpers.cmake`, `CompilerWarnings.cmake`, `Options.cmake` (adapted) | M (+ S per later wave) |
| **WS2** | GSLIB build + oracle | `third_party/gslib` import and CMake; ifx/gfortran flags; source fixes; oracle generator and fixtures | `third_party/gslib/`, `tests/oracle/`, `tools/generate_gslib_oracle.py`, `tests/data/gslib/` | C7 | 49 programs (ifx), 48 (macOS); oracle fixtures v1 with manifest | Determinism gate Win-ifx = Linux-ifx (print precision); triage list for macOS; `/iaco/` fix verified serial | gslib-reborn `gslib/*.f`, the program sources of `build_all.sh`, `data/`, `smoke_test/*.par` + inputs, `sgsim2.*` (reference, not built) | M |
| **WS3** | WinGslib core + schemas | Import `wg_core`; loader passthrough of `backend`/`bindings`; process-tree cancel; bindings for all 48 schemas + 8 new schemas; imported WinGslib tests running against WS2's binaries | `libs/imported/wg_core/`, `schemas/gslib/`, `tests/imported/wingslib/` (non-GUI tests) | C5, C7; WS2 artifact | Schemas with validated `bindings`; live tests | All `test_schema_*` + `test_parfile_*` + `test_programschema*` green, live where an executable exists; every `bindings` validates against `bindings.schema.json` | WinGslib `src/core/*`, `src/data/GeoEasData.*`, `schemas/**`, the corresponding `tests/*` | L |
| **WS4** | VarioWin core + adapters | Import `vw_core`/`vw_io`; Stanford notices; `bandh/bandv`; adapters `DirectionalEngine`, `LmFitter`, `CellDeclusterer`, `PolygonDeclusterer`, `NormalScore` (+ new back-transform with tails) | `libs/imported/vw_core/`, `libs/imported/vw_io/`, `libs/gw_engines/src/vw/`, `tests/imported/variowin/` (core tests), `tests/unit/gw_engines/vw/` | C2, C3, C4 | Adapters registered in `ServiceRegistry` | Imported VarioWin core tests green; parity vs oracle: declus, nscore, backtr, gamv (omni + 4 dirs + 3D dip, with weights) at GSLIB class | VarioWin `src/core/**`, `src/io/legacy/*`, `src/io/gslib/*`, tests for those | L |
| **WS5** | Unified model + converters | Implement C3: `gamma`, `covariance`, converters GS/VarioWin/GSLIB incl. the metric-tensor section; indicator/coregionalization sets; `.par` variogram block reader/writer helpers for the 4 shapes | `libs/gw_model/src/variogram*`, `libs/gw_model/src/convention/`, `tests/unit/gw_model/variogram/` | C3; WS2 `vmodel` fixtures | Converter library | §3.5 tests 1–4 green; vmodel parity | GSLIB `cova3.f`/`setrot.f` semantics (written fresh; the notice applies only if translated), VarioWin `variogram_model.cpp` as test evaluator | M |
| **WS6** | Session model + persistence | Implement C2 + C6: Project, commands, undo stack, events, staleness, `.gwproj` I/O, GeoEAS codec (points + grids), `GridStack` storage, `.vwproj` importer | `libs/gw_model/src/` (except variogram files), `tests/unit/gw_model/` (except variogram) | C1, C2, C6 | `gw_model` complete | Round-trip save/load of every object kind; undo/redo property test (random command sequences); crash-safe write test; `.vwproj` import of VarioWin test projects | VarioWin `src/gui/Project.*` (adapted into importer) | L |
| **WS7** | Gridding import + 2D adapter + 3D kriging | Import `gs_core`… `gs_io`; MSVC fixes; `GsKrigingAdapter`, `PolarGridEngine`, `PowellFitter` adapters; `Krige3D`; 3D cross-validation | `libs/imported/gs_*/`, `libs/gw_engines/src/gs/`, `libs/gw_estim/`, `tests/imported/gridding/`, `tests/unit/gw_estim/`, `tests/parity/kriging/` | C1–C4; WS2 kt3d fixtures; WS5 converters (from wave 2) | Adapters + `Krige3D` | GS `gs_gridding` tests green on MSVC; 2D kriging via adapter bit-identical to `gridding-cli` fixtures; kt3d 3D parity (SK/OK, rotated anisotropy, octants, block) | gridding-software `libs/gs_core`, `gs_expr`, `gs_geom`, `gs_gridding`, `gs_io`, `gs_crs`, `gs_mathtext` + their tests | XL (split: 7a import + adapters M–L in wave 1; 7b `Krige3D` L in wave 2) |
| **WS8** | GSLIB binding + orchestration | Binder, `RunOrchestrator`, importers (grid, realizations, gamv, varmap, points, trn, declus, vmodel), `gwb gslib` CLI | `libs/gw_gslib/`, `apps/gwb/src/gslib*`, `tests/unit/gw_gslib/`, `tests/links/` (headless links 1, 3) | C2–C6; WS3 schemas; WS6 project; WS5 converters | Links 1 and 3 headless | `link1_model_to_all_forms` (14 schemas + cokb3d + ik3d); `link3_weights_and_trn`; orchestrator handles stdin/argv, 40-char paths, exit-0-on-error | WinGslib `ProcessRunner` usage pattern; FUSION_PLAN §3.3 run rules | L |
| **WS9** | App shell + Variogram Studio | Main window, project tree, docks, undo UI, settings; VarioWin tabs on the session; Qt adapter for project events | `apps/workbench/`, `libs/imported/vw_gui/`, `libs/gw_ui/src/shell/`, `libs/gw_ui/src/vario/` | C2, C4; WS4, WS6 | GUI v1 part A | UI tests (offscreen): fit model → form re-binds; undo of a model edit; save/load | VarioWin `src/gui/*TabWidget.*`, `LineChartWidget.*`, `PixelMapWidget.*` | L |
| **WS10** | GSLIB Toolbox UI + charts | `BoundFormWidget` around `ParameterFormWidget`, link/pin markers, run console, 9 chart views on session data, grid slice view | `libs/imported/wg_gui/`, `libs/gw_ui/src/toolbox/`, `libs/gw_ui/src/charts/`, `tests/imported/wingslib/` (GUI tests) | C5; WS3, WS8 | GUI v1 part B | Imported `ParameterFormWidget` and chart tests green; override/relink test; results appear as objects | WinGslib `src/gui/ParameterFormWidget.*`, `DataPreviewWidget.*`, `charts/*` + tests | L |
| **WS11** | Native simulation (wave 3) | SGSIM/SISIM/postsim 3D | `libs/gw_estim/src/sim/` (`gw_sim` if split), `tests/parity/sim/` | C4; WS7b kriging core | Native simulators | Ensemble tests (FUSION_PLAN §5.2) at statistical bounds | none (written from the method) | L–XL |
| **WS12** | Reproduction checks + link 4 UI + 3D views (wave 3) | Gridded variogram engine, reproduction workflow, krige dialog, VTK voxel view | `libs/gw_engines/src/gridded/`, `libs/gw_ui/src/checks/`, `libs/gw_ui/src/view3d/` | WS7, WS8, WS9, WS10 | Links 2 (realizations) and 4 in the GUI | `link2_realization_reproduction`, `link4_krige_and_open_gslib_grid` | GS `gs_view3d/src/voxel_pass.*` | L |

### 8.3 Waves and integration milestones

```text
Wave 0 (serial, ~1 week):  lead: C1–C7 + skeleton ─► merge to main (tag contracts-v1)
                                  │
Wave 1 (parallel, ~3–4 wk): WS1  WS2  WS3  WS4  WS5  WS6  WS7a          (7 agents)
                                  │   (WS3 live tests need WS2 artifact; others need only contracts)
                     ─► Integration I1: everything merged; M0+M1 criteria; headless
                        decluster→nscore→vario→fit→save; converters vs vmodel; 2D krige = GS
Wave 2 (parallel, ~4–5 wk): WS8  WS9  WS10  WS7b  (+WS1 packaging, WS2 oracle v2: 3D cases)
                     ─► Integration I2: links 1 and 3 in GUI and headless; link 2 for gamv/varmap;
                        kt3d 3D parity; GUI workflow on cluster.dat (M2+M3)
Wave 3 (parallel, ~5–7 wk): WS11  WS12  (+WS7 cross-validation 3D, WS5 coregionalization checks)
                     ─► Integration I3: all four links incl. realization reproduction and link 4;
                        native SGSIM ensemble parity (M4+M5)
Wave 4 (~2–3 wk): validation report, Surfer three-way, packaging, docs (M6)
```

**Dependency graph (stream level):**

```text
contracts ─► WS1, WS2, WS4, WS5, WS6, WS7a
WS2 ─► WS3 (live tests), WS4/WS5/WS7 (parity fixtures)
WS3 + WS5 + WS6 ─► WS8
WS4 + WS6 ─► WS9
WS3 + WS8 ─► WS10
WS7a + WS5 ─► WS7b ─► WS11
WS7 + WS8 + WS9 + WS10 ─► WS12
```

**I3 checks (where they live).** Link 1/3: I2 tests. Link 2 for realizations: `tests/links/ws12/test_link2_realization_reproduction` (GSLIB ensembles) and `tests/links/test_links_i3` (native SGSIM ensemble of cluster.dat, check with its realizations, saved and reopened). Link 4: `tests/links/ws12/test_link4_krige_and_open_gslib_grid` (GUI) plus the zmn rule (conventions.md §4) in `test_links_i3`. Native SGSIM ensemble parity: WS11's `tests/parity/sim/test_parity_sim`. GUI: `tests/unit/gw_ui/i3/test_gui_simulate` and the cluster.dat workflow `test_gui_i3_workflow` (declus → nscore → variogram → fit → native SGSIM ×20 → reproduction check → postsim E-type → 3D view → save/reopen).

At each integration milestone the lead freezes merges for about 1–2 days, merges in the order below, runs the full matrix plus `ctest -L links`, and tags `i1`/`i2`/`i3`.

### 8.4 Coordination rules

1. **Branches:**
   - `main` is protected.
   - Streams work on `ws<N>/<topic>` in their own worktree (`git worktree add ../gw-ws4 -b ws4/vw-core`).
   - PRs are small (≤ about 1,500 changed lines excluding verbatim imports). A verbatim snapshot import is one PR of its own: no edits, provenance entries included.
2. **Merge order inside a wave:** contracts → imports (snapshot PRs) → libraries in dependency order (WS6/WS5 before WS8; WS4 before WS9) → UI. The lead merges. Streams rebase on `main` daily, and **must** rebase within 24 h after a contract tag.
3. **Contract change requests (CCR):**
   - A stream that needs a contract change opens a PR touching only contract headers/docs, labelled `contract`, describing the change and its impact on other streams.
   - The lead approves; the user also approves for C3 and C5.
   - It is merged as `contracts-vN+1`. Additive changes (new optional field, new role) are fast-tracked; breaking changes wait for the next integration milestone.
   - Streams never edit a contract header inside a feature PR. CI rejects it with a `CODEOWNERS` rule on `gw/model/*.hpp`, `gw/engines/services.hpp`, `gw/gslib/roles.hpp` and `docs/gwproj-v1.md`.
4. **CMake:**
   - The skeleton registers every library, app and test directory in the root and in `tests/CMakeLists.txt` up front (guarded `if(EXISTS)`).
   - Each stream edits only the `CMakeLists.txt` inside its owned directories. New top-level directories need a lead PR.
   - `vcpkg.json` is owned by WS1; dependency requests go through it.
5. **CI gates per PR:**
   - build on all 3 OS;
   - `ctest -L "unit|imported"`, plus `parity`/`links` for streams that own them;
   - provenance check;
   - clang-format check on new code only (imported code keeps its format);
   - no new warnings in `gw_*` (warnings as errors for new libraries, relaxed for `imported/`).
6. **Shared test data:** `tests/data/` (small, committed, provenance-listed) and `tests/oracle/` (generated by WS2 only). Large data (> 5 MB) is not committed; it is fetched by `tools/fetch_test_data.py` from a pinned release asset, or from the NAS share for the user's local runs only. Agents never use the NAS without the user providing the password (CLAUDE.md).
7. **Naming:**
   - new code: namespace `gw::<lib>`, files `snake_case`, tests `test_<area>_<topic>.cpp`, CTest labels `unit`, `imported`, `oracle`, `parity`, `links`, `gslib_live`, `ui`, `stress`;
   - imported code keeps its names and namespaces (`gs::`, `vw::`, WinGslib's global classes).
8. **Edits to imported code:** allowed only in the owning stream. Each edit is listed in the file's provenance entry (`status: adapted`, `note`) and tagged with a `// GW-ADAPT:` comment, so it can be offered back upstream (D18).
9. **Definition of done per PR:** tests listed in §8.2 for the slice delivered; docs updated; provenance updated; a summary that names deviations from contracts (should be none).

### 8.5 Agent briefs

**Template:**

```text
Role: you are workstream WS<N> (<name>) of geostat-workbench. Work only in your worktree
<path> on branch ws<N>/<topic>.
Goal: <one sentence>.
You own (may create/edit): <dirs>. You must not edit anything else; request changes to
contracts via a 'contract' PR, to vcpkg/CI via WS1, to tests/data via the lead.
Contracts to code against (read first, do not modify): <files at tag contracts-vN>.
Source to port (read-only, copy with provenance, keep namespaces): <repo@commit: files>.
Rules: C++23; Result<T>/JobContext at public boundaries of new code; Catch2 for new tests,
QtTest kept for imported Qt code; add a PROVENANCE.json entry for every imported file;
Stanford notice on files translated from GSLIB; '// GW-ADAPT:' on every edit to imported code.
Done when: <tests by name> pass on Windows-MSVC, Linux-GCC, macOS CI; <deliverables>.
Report: PR link, test summary, list of adaptations to imported files, open questions.
Build with at most -j<N> (see §8.6). Never drive Surfer. Never push to main.
```

**Wave-1 briefs:**

- **WS1 — Skeleton, CI, packaging.** Turn the wave-0 skeleton into the full CI matrix of §6.2: ifx install with cache on Windows and Linux (follow `oneapi-src/oneapi-ci`'s Windows and apt scripts, component `intel.oneapi.win.ifort-compiler`, no VS integration), Homebrew gfortran on macOS, Qt 6.8 with `qtcharts`, vcpkg binary caching, GSLIB artifacts consumed by the C++ jobs, and a provenance job. Files: `.github/`, `cmake/`, `packaging/`, `tools/check_provenance.py`, `vcpkg.json`. Contracts: C7. Done: all jobs green on a no-op PR; a cold ifx install under 15 min, a cached one under 1 min; the provenance job fails on a planted unlisted file.
- **WS2 — GSLIB build and oracle.** Import gslib-reborn `7a2f144` into `third_party/gslib/` as a verbatim snapshot (FUSION_PLAN §4.2 take list, plus `sgsim2.*` as unbuilt reference with `STATIOS-REFERENCE.md`, minus both `xgam` copies). Write the standalone Fortran CMake with the ifx flags of §6.1 and gfortran flags `-O2 -std=legacy`. Apply the `dssim.f` and `acorni.f` fixes, and investigate `sisim_lm`. Write `tools/generate_gslib_oracle.py` and the first fixtures: declus, nscore, backtr, gamv (2D/3D), varmap, vmodel (all types, rotated 3D), kb2d, kt3d (2D, 3D), cokb3d, ik3d, sgsim (1 and 100 realizations), sisim, postsim, lusim. Done: 49 programs on Win/Linux-ifx; fixtures identical between the two at print precision; macOS triage list committed.
- **WS3 — WinGslib core and schemas.** Import `src/core/*`, `src/data/GeoEasData.*` and `schemas/**` from WinGslib `766c7ec` verbatim. Then make `loadProgramSchema` keep `backend` and `bindings`, add process-tree termination to `ProcessRunner`, and replace the `ConfigManager` default path. Add a `bindings` block to all 48 schemas (shapes in §2.4), and write the 8 missing schemas from the Fortran `readparm` routines. Port the non-GUI WinGslib tests and point them at WS2's built binaries. Contracts: C5, C7. Done: all imported core tests green (live where executables exist); every `bindings` validates against `bindings.schema.json`.
- **WS4 — VarioWin core and adapters.** Import `VarioWinReborn/src/core/**`, `src/io/legacy/*` and `src/io/gslib/*` from `8931e6b` verbatim. Add the Stanford notice to `cell_declustering.*` and `variogram_model.cpp`. Add `bandh/bandv` and cancellation to the directional engine. Implement the C4 adapters `DirectionalEngine`, `LmFitter`, `CellDeclusterer`, `PolygonDeclusterer` and `NormalScore` (with a new back-transform and GSLIB tail options) in `libs/gw_engines/src/vw/`, converting through WS5's converter API (use the C3 header with a local stub until WS5 merges). Done: imported VarioWin core tests green; parity with WS2 fixtures for declus/nscore/backtr/gamv at GSLIB class.
- **WS5 — Unified model and converters.** Implement `gw/model/variogram.hpp` and `convention/*` exactly per §3: evaluation via the setrot rotation and GS component formulas, GSLIB/VarioWin/GS converters including the metric-tensor horizontal section, refusals with error codes, the indicator/coregionalization containers, and helpers that read and write the four schema variogram shapes. Write the property-based round-trip tests and the vmodel parity tests of §3.5. Done: all §3.5 rows except "Binder end to end" (owned by WS8) and "Kriging equivalence" (WS7b) green.
- **WS6 — Session model and persistence.** Implement C2 and C6:
  - `Project` with typed object storage, commands over `gs::core::ICommand`, an undo stack, batched events, staleness propagation, the run log, and atomic `.gwproj` read/write with per-object versions;
  - the GeoEAS codec for points and grids (UNEST mapping, origin shift), `GridStack` as a memory-mapped float32 file, and a one-way `.vwproj` importer adapted from VarioWin `src/gui/Project.*`.

  Done: save/load round trip for every object kind; a random command-sequence undo/redo property test; a simulated crash during save leaves a loadable project; the VarioWin test projects import.
- **WS7a — Gridding import and 2D adapters.** Import `gs_core`, `gs_expr`, `gs_geom`, `gs_gridding`, `gs_io`, `gs_crs` and `gs_mathtext` from gridding-software `208454d` as a verbatim snapshot. Make them compile with MSVC (each fix tagged `GW-ADAPT`), and port their Catch2 tests. Implement `GsKrigingAdapter` (unified model → `gs::gridding::VariogramModel` via WS5), `PolarGridEngine` and `PowellFitter`. Done: imported GS tests green on all 3 platforms; adapter-driven 2D kriging bit-identical to committed `gridding-cli` output fixtures (Diablo, lattice12 cases from `C:\gridding\surfer-compare`). Report the size of the MSVC fixes by day 3; if it exceeds 2 weeks, switch to clang-cl.

### 8.6 Cross-track constraints with Gridding Studio work

| Constraint | Rule |
|---|---|
| **Surfer is a single instance on this machine** (COM automation, one at a time; `surfer-compare/PLAN.md`) | Only the Surfer-QA agent drives Surfer. Workbench streams never start Surfer. Workbench Surfer fixtures are produced by that agent on request and committed as files. A lock file `C:\gridding\surfer-compare\.surfer.lock` must be taken by whoever runs `surfer_compare.py` |
| PR #1 (macOS CI) | WS7a imports from `review-fixes 208454d` now. After PR #1 merges, WS7a runs one resync before I1. No Workbench stream edits `C:\gridding\gridding-software` |
| Surfer QA B–C | Needed for the 2D parity baseline at I2/I3, not for wave 1. If phase F changes `gs_gridding`, WS7 resyncs at the next integration milestone |
| Quick-wins branch | Independent; no Workbench dependency |
| Surfer std-dev convention | Implemented in the Workbench adapter (not in the copied `gs_gridding`), so it does not wait for GS (§10.3) |
| **CPU** (48 hardware threads, verified with `nproc`) | At most **4 concurrent heavy builds** at `-j10` each (≈ 40 threads), leaving headroom for the Surfer agent and the UI. MSVC: `cmake --build -j10` with `/MP` off, or Ninja `-j10`. A vcpkg cold build (GDAL, CGAL) runs **once**, by WS1, into a shared binary cache (`C:\gw-vcpkg-cache`, `VCPKG_DEFAULT_BINARY_CACHE`), before wave 1 starts. ifx builds of GSLIB are small (seconds to minutes). Test runs with `ctest -j8` |
| Disk / worktrees | One worktree per stream under `C:\gw\` (short paths; GSLIB's 40-character limit is handled by run directories, but short roots help debugging). Build directories outside the worktrees (`C:\gw\build\ws<N>`) |
| Fixtures | WS2 is the only producer of GSLIB oracle data; the Surfer agent is the only producer of Surfer data |

---

## 9. Testing and validation

FUSION_PLAN §5 is reused for method and tolerance classes. The differences:

1. **Oracle = ifx builds of the pinned `third_party/gslib`, regenerated.** The committed `smoke_test/*.out` are not used (FUSION_PLAN finding 3: `kt3d.out` does not match `kt3d.f`).
   - The manifest records ifx 2025.3.0 (Build 20251010), the flags, the source tree hash and the OS.
   - Windows-ifx and Linux-ifx outputs must agree at print precision. That is the determinism gate on Linux CI.
   - macOS gfortran outputs are compared against the ifx fixtures at the GSLIB class. Known divergent candidates from FUSION_PLAN Appendix A (`sgsim_fc`, `newcokb3d`, `histsmth`, `scatsmth`) are triaged per program before a fixture is accepted.
   - The user's own `bin_opt` outputs (built locally from their scripts) serve as a one-off cross-check of the CMake build against their scripts.
2. **Surfer = second oracle for 2D gridding.**
   - The `C:\gridding\surfer-compare` harness gains a `gwb` driver.
   - Point kriging estimates must match Surfer at the "Tight" class. Std-dev matches with the Surfer-compatible option on, or with `sqrt(σ² + e)` applied.
   - Block kriging is excluded until the open question is resolved.
3. **Gridding Studio = regression oracle.** The Workbench's 2D kriging and gridding must be **bit-identical** to `gridding-cli` for the same inputs (committed fixtures). This proves the adapter changed nothing.
4. **Native vs GSLIB parity** (FUSION_PLAN §5.2 table), extended to 3D:
   - gamv with dip and bandwidths;
   - varmap 3D;
   - declus with 3D cells;
   - kt3d SK/OK with rotated anisotropic models (ang1 = 30, ang2 = 20, ang3 = 10; anis 0.5/0.2), octant search, block discretisation 3×3×3;
   - sgsim/sisim 3D ensembles (D11 statistical bounds).
5. **Converters:** §3.5.
6. **Imported tests:** all VarioWin core tests and all WinGslib tests kept as QtTest. WinGslib's 73 `QSKIP` sites now run live, because the executables are built in CI. GS's Catch2 tests for the imported libraries are kept.
7. **Links:** `tests/links/` contains one headless test per link plus one UI test per link (offscreen):
   - link 1: refit → kt3d/sgsim/ik3d/cokb3d forms re-bind; the override survives; `.par` round trip;
   - link 2: gamv output opens and fits; the realization reproduction envelope contains the model at the P5–P95 band for a known stationary case;
   - link 3: declus weights reach `iwt` in gamv/nscore/sgsim; a `.trn` written by native nscore drives SGSIM `itrans=0`, and the back-transform reproduces the data histogram;
   - link 4: the same model kriged natively (2D and 3D) and with kt3d; a GSLIB grid opens as `Grid`, exports to GRD, and re-imports identical.
8. **3D analytical tests:**
   - kriging reproduces the data at data locations (micro nugget);
   - rotation invariance (rotate data + model by the same rotation → same estimates);
   - symmetric configurations give symmetric weights;
   - a 2D model with nz = 1 gives the same result as the GS 2D adapter.
9. **Performance:** FUSION_PLAN §5.6, plus 3D: `Krige3D` 1M blocks with 32 neighbours; directional variogram on 200k 3D points.

---

## 10. Licensing, attribution, open questions

Not legal advice. FUSION_PLAN §4.3 analysis applies; additions and changes below.

### 10.1 Per source

| Source | Terms found | In the Workbench |
|---|---|---|
| gridding-software | **Proprietary**, "LessStrict Proprietary Software License", © 2026 LessStrict, clause 2(a) no redistribution; §4 lists third-party components | The Workbench contains LessStrict code, so **the Workbench itself must be licensed by LessStrict** (proprietary, or whatever LessStrict decides). Keep LessStrict's notice in the copied files; list the Workbench's own third-party components in its `LICENSE` §4 |
| WinGslib, VarioWin | MIT © 2026 Zsolt Zoltán Fehér | Keep both MIT texts in `LICENSES/`, credit in About and `NOTICE`. If LessStrict and the author are different legal persons, record the contribution |
| GSLIB (Fortran) | Stanford 1996 notice: copy/modify/redistribute if the notice stays intact | Ship as separate executables with notices and sources (or a source link); `third_party/gslib/NOTICE` covers the 38 library routines without a per-file notice; `CHANGELOG.md` lists modifications; licence exception in `LICENSE` |
| C++ translated from GSLIB | Derived from Stanford-notice code | Stanford notice in each file (D20): VarioWin `cell_declustering.{hpp,cpp}`, `variogram_model.cpp` (setrot reconstruction), and any Workbench file translated from Fortran (policy: new native SGSIM/SISIM written from the published method, so no notice is needed there unless code is translated) |
| Statios `sgsim2.f`, `sgsim2.inc` | "this code is for one developer only…" | Kept as **unbuilt reference** in `third_party/gslib/sgsim/` per U1, with `STATIOS-REFERENCE.md` naming Statios and the notice. **Not shipped** in installers or source packages (FUSION_PLAN §4.3 reasoning; the licence restricts redistribution). Whether the repository may be published or shared at all while these files are in it is an open question (§10.4 Q4) |
| VarioWin samples | User confirmed redistribution rights (D17) | `samples/variowin/` with a README stating origin (VarioWin distribution, Pannatier 1996) |
| GSLIB data | Distributed with GSLIB | `samples/gslib/` with the notice |

### 10.2 Third-party points that change with this plan

- **Qt Charts licence (important; from Qt's published licensing, not verified online today).** Qt Charts is offered under **GPL-3.0 or a commercial Qt licence**, not LGPL like Qt Core/Gui/Widgets. D15 (keep the 9 Qt Charts views) therefore means one of:
  - (a) the Workbench is GPL-3.0, which conflicts with including proprietary LessStrict code unless LessStrict relicenses it for this product;
  - (b) a commercial Qt licence;
  - (c) replacing Qt Charts later, which reverses D15.

  The views are isolated in `wg_gui/charts` and `gw_ui/charts`, so (c) stays a contained change. **Decision needed before any binary leaves the machine** (Q1).
- **CGAL:** `gs_geom/triangulation.cpp` uses CGAL 2D (constrained) Delaunay triangulation (verified includes). These packages are GPL-3.0 in open-source CGAL, and Gridding Studio's `LICENSE` already lists CGAL as LGPL/GPL. The Workbench inherits the same question; the same answer applies to both products (Q2).
- **Intel runtime:** static linking (`/libs:static`, `-static-intel`) means no Intel DLLs are shipped. Intel's compiler EULA allows distributing compiled programs.
- **GEOS** (LGPL-2.1, for VarioWin polygon declustering) and **GDAL/PROJ** (MIT): dynamic linking as in GS.

### 10.3 Surfer-compatible standard deviation

Recommendation: offer it as `KrigeParams::variance_includes_error_nugget` (default **off**), implemented **in the Workbench adapter**: `σ²_reported = σ²_GS + nugget_error` for point kriging. This reproduces Surfer exactly, as shown in `surfer-nugget-verification.md` (σ²_Surfer − σ²_GS = e at every node). It does not modify the copied `gs_gridding`, so it does not depend on D18 or on Gridding Studio adopting the switch. It applies the same way to `Krige3D`. It is **disabled for block kriging** until the block discrepancy is resolved. The UI labels it "Include error variance (Surfer convention)".

### 10.4 Open questions for the user

All answered; the answers are in [decisions.md](decisions.md) (D13, D18 = no back-flow, std-dev = Surfer by default, Q1 = D21, Q2 = proprietary, Q3 = MSVC, Q4 = private repository, Q5 = yes, Q6 = VS 2022 acceptable on CI runners, parked with CI).

| # | Question | Recommendation |
|---|---|---|
| **D13** | Library structure | Approve §4.2: imported libraries keep their namespaces under `libs/imported/`; 5 new libraries `gw_model`, `gw_engines`, `gw_estim`, `gw_gslib`, `gw_ui`; apps `workbench`, `gwb` |
| **D18** | Should fixes flow back to the four source repositories? | **Yes, by patch, not by sync:** every edit to imported code is tagged `GW-ADAPT` and listed in provenance; `tools/resync_upstream.py` produces patches in both directions. Fortran fixes (`dssim`, `acorni`, `sisim_lm`) are offered to gslib-reborn; MSVC portability fixes to gridding-software. The source repositories never depend on the Workbench |
| D-SD | Surfer-compatible std-dev option | **Yes, off by default**, adapter-level (§10.3) |
| Q1 | Qt Charts licensing (GPL-3 / commercial) vs proprietary distribution | Decide between a commercial Qt licence, GPL for the Workbench, or replacing Charts later |
| Q2 | Workbench licence | LessStrict proprietary, like Gridding Studio, unless you want otherwise; CGAL and Qt Charts follow from this |
| Q3 | MSVC for Windows C++ | Approve (§1.2); fallback clang-cl |
| Q4 | Statios files in the new repository: is `geostat-workbench` private? | Keep the repository private while `sgsim2.*` is in it; exclude them from every distributed artifact |
| Q5 | ifx 2025.3 install in CI: may CI download Intel's installer on each cache miss (Intel EULA accepted non-interactively)? | Yes, with the cache |
| Q6 | VS 2026 on CI: GitHub's images currently ship VS 2022 (unverified for 2026) | Build CI with VS 2022 17.14 (same ABI family) and use VS 2026 locally, unless you require 2026 on CI (self-hosted runner) |

---

## 11. Risks (updated)

FUSION_PLAN §7 R1, R4–R7, R9, R11, R13 still apply. The table below lists changed and new risks.

| # | Risk | Mitigation |
|---|---|---|
| W1 | **gridding-software does not compile with MSVC** without substantial work | P0 spike by day 3; fixes tagged `GW-ADAPT` and offered upstream; fallback clang-cl; worst case MinGW for C++ only (accepting §1.2 costs) |
| W2 | **Qt Charts licence** incompatible with proprietary distribution | Q1 decision before the first external build; chart code isolated in two directories |
| W3 | **Contract churn** during parallel work | Wave 0 reviewed by the user; CCR process; additive-only changes between milestones |
| W4 | **Adapters leak types**: the copied code's types spread into new code and the "common interface" erodes | Rule: `gw_*` public headers may only expose `gw::` and `gs::core` types; enforced by a header-include check in CI |
| W5 | **3D kriging correctness** (new code) | kt3d oracle with rotated 3D models; analytical invariance tests; the 2D special case must equal GS bit for bit within 1e-10 |
| W6 | **ifx availability on CI** (installer URL changes, licence prompt, runner image changes) | Cache the install; pin the installer URL in one script; fall back to a self-hosted Windows runner on this machine if needed |
| W7 | **macOS GSLIB differs** (gfortran) | Triage per program; `sisim_lm` excluded; Toolbox shows "built with gfortran" in the backend info; fixtures remain ifx |
| W8 | **Divergence from Gridding Studio** after the snapshot (fixes made in one place only) | `resync_upstream.py` at every integration milestone; provenance hashes show drift |
| W9 | **Binding mistakes** (wrong column index, wrong units, silent conversion) | Binder writes every binding with source and conversion notes into the RunRecord; `.par` round-trip tests; link tests on all variogram shapes |
| W10 | **Review bandwidth** with 7 parallel agents | Small PRs; one fresh reviewer agent per PR for non-contract code; the user only reviews contracts, CCRs and integration milestones |
| W11 | **Resource contention** on one 48-thread machine (builds, Surfer) | §8.6 limits; shared vcpkg binary cache; the Surfer lock |
| W12 | **Scope** (3D + native simulation + GUI) | Long-tail simulation stays external; native SGSIM/SISIM in wave 3 only after I2; 3D UK/external drift deferred |

---

## 12. First two weeks

| Day | Task | Who |
|---|---|---|
| 1 | User answers Q1–Q4, D13 (or accepts the defaults). Create private repository `geostat-workbench`. Lead writes C7 (root CMake with pre-registered directories, presets, `gw_helpers.cmake`) and `PROVENANCE.json` skeleton + `tools/check_provenance.py` + `tools/import_snapshot.py` (copies files, writes entries with SHA-256) | Lead |
| 1–2 | Snapshot import PRs (verbatim, one per source): gslib-reborn → `third_party/gslib`; WinGslib core + schemas + GUI; VarioWin core + io + gui; GS 7 libraries. No edits | Lead (scripted) |
| 2 | WS1 cold-builds the vcpkg dependencies once into the shared binary cache; Qt 6.8 msvc2022_64 + Charts installed locally via `aqt` | WS1 (single agent) |
| 2–3 | MSVC compile spike: `gs_core`, `gs_expr`, `gs_geom`, `gs_gridding` → list of errors with an estimate | Lead or WS7a |
| 2–4 | `third_party/gslib/CMakeLists.txt` with ifx (Windows, local) → 49 executables; the same on Linux via WSL with ifx apt; `dssim`/`acorni` fixes | WS2 |
| 3–5 | Contracts C1–C6 drafted as headers + docs; stubs compile; review by the user (C2, C3, C5) and a fresh reviewer agent | Lead |
| 4–6 | CI: `gslib-windows-ifx` (cached install), `gslib-linux-ifx`, `gslib-macos-gfortran`; `build-windows-msvc` with imported WinGslib/VarioWin libraries and tests | WS1 |
| 6 | Tag `contracts-v1`; create worktrees `C:\gw\ws1…ws7a`; hand out the §8.5 briefs | Lead |
| 6–10 | Wave 1 starts. First targets: WS2 oracle v1 (declus, nscore, gamv, vmodel, kt3d 2D/3D); WS3 loader passthrough + 10 schemas with bindings; WS4 imported core tests green + `DirectionalEngine` adapter; WS5 `gamma()` + GSLIB converter + vmodel parity; WS6 `Project` + commands + events; WS7a MSVC fixes + GS tests green | Agents |
| 10 | Checkpoint: CI green on 3 OS; 49 GSLIB programs (ifx, Win + Linux); first parity test (native gamv vs oracle) and first converter parity (vmodel) green; resync plan for PR #1 | Lead + user |

**Not verified in this plan** (marked where it appears):

- the exact oneapi-ci installer property names and the URL for 2025.3.0.378;
- the availability of VS 2026 on GitHub runners;
- the Qt Charts licence terms (stated from Qt's published policy, not fetched today);
- whether the user's `bin_opt` executables are OpenMP-enabled;
- the gamv dip sign convention (to be settled by an oracle case);
- whether GS's Powell routine can be reused for 3D parameters;
- the effort of MSVC portability for the `gs_*` libraries.
