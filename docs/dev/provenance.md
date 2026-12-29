# Provenance and imported code

The Workbench is built from copies of Gridding Studio, VarioWin, WinGslib and gslib-reborn (decision D10). The copies are reused, not rewritten (D16), and there is no back-flow to the sources (D18). Every imported file is recorded so the license obligations can be checked.

## Where imported code lives

| Area | Source |
|---|---|
| `libs/imported/gs_*` | gridding-software (`gs::` namespaces) |
| `libs/imported/vw_core`, `vw_io`, `vw_gui` | VarioWin (`vw::`) |
| `libs/imported/wg_core`, `wg_gui` | WinGslib (global classes) |
| `schemas/gslib/` | WinGslib schemas, plus schemas written in the Workbench from GSLIB `readparm` routines |
| `third_party/gslib/` | gslib-reborn Fortran sources, data and smoke-test files |
| `tests/imported/` | the sources' own tests |

Imported code keeps its names, namespaces and formatting. Some imported files live elsewhere: for example `libs/gw_model/src/import/vwproj.cpp` is VarioWin's `Project.cpp` reworked into an importer, and it has an entry too.

## `PROVENANCE.json`

One entry per imported file (716 entries at `m11.1`):

```json
{"path": "libs/imported/vw_core/vw_geometry/include/vw/geometry/cell_declustering.hpp",
 "source": "variowin",
 "source_path": "VarioWinReborn/src/core/vw_geometry/include/vw/geometry/cell_declustering.hpp",
 "sha256_at_import": "e5b17713…",
 "status": "verbatim+notice",
 "notices": ["stanford-gslib"],
 "note": "Stanford notice added (D20): cellWeightsForSize is a direct port of declus.f's per-cell-size inner loop"}
```

`sources` names each source repository with its URL, commit and license: `gridding-software`, `wingslib`, `variowin`, `gslib-reborn`, and `geostat-workbench` for files written here but kept in an imported area.

| `status` | Meaning |
|---|---|
| `verbatim` | Unchanged since import; the SHA-256 must still match |
| `verbatim+notice` | Unchanged except for an added notice (Stanford, D20) |
| `adapted` | Changed in the Workbench; needs a `note` describing the change |
| `reference-only` | Kept for reference, never built or packaged (Statios `sgsim2.f`, `sgsim2.inc`) |

## Changing imported code: `GW-ADAPT`

Allowed only in the stream that owns the directory. For every change:

1. Mark each edit in the code with a `// GW-ADAPT:` comment (`c GW-ADAPT:` in fixed-form Fortran) that says what and why.
2. Set the file's `status` to `adapted` and describe the change in `note`. For JSON schemas, which cannot hold comments, the note is the only marker.
3. Keep the change small. If a large rework is needed, put new code in a `gw_*` library and leave the copy alone (as the Variogram Studio does with VarioWin's tab widgets, E-WS9-1).

## Notices

- **Stanford (GSLIB).** Any C++ translated from GSLIB Fortran carries the Stanford notice (D20). Examples: `libs/gw_estim/src/gslib_order.cpp`, `libs/gw_engines/src/vw/back_transform.cpp`, VarioWin's `cell_declustering.*` and `variogram_model.cpp`. Files in imported areas flagged `"notices": ["stanford-gslib"]` must contain the text "Stanford Center for Reservoir Forecasting"; the checker verifies it. Code written from the method (as `native.sgsim`, `native.sisim`, `native.gridded` were) needs no notice. New Workbench files outside the imported areas are not listed in `PROVENANCE.json`, so the checker does not see their notices: add the notice by hand when you translate.
- **Statios.** `third_party/gslib/sgsim/sgsim2.*` are kept per decision U1, never built, and excluded from installers. See `third_party/gslib/STATIOS-REFERENCE.md`.
- **MIT** (WinGslib, VarioWin) and **GPL-3.0-or-later** (Gridding Studio copy, relicensed by its owner, D52; upstream is separately licensed): the license files stay in `libs/imported/wg_core/LICENSE`, `vw_core/LICENSE`, `gs_core/LICENSE`.

## Licence texts in the package

The install step (`packaging/collect_licenses.cmake`, called from `cmake/gw_install.cmake`) fills `licenses/` and writes `THIRD-PARTY-NOTICES.txt` from `packaging/THIRD-PARTY-NOTICES.header.txt` plus an inventory of the files in the package.

- `LICENSES/<SPDX-ID>.txt` (repository root) holds the canonical texts from the SPDX licence list (`https://raw.githubusercontent.com/spdx/license-list-data/main/text/<SPDX-ID>.txt`): `LGPL-3.0-only`, `GPL-3.0-only` (Qt), `GPL-3.0-or-later`, `LGPL-3.0-or-later` (CGAL), and every id used by the shipped Qt attributions.
- `LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt` is generated from the Qt SBOMs (`<Qt>/sbom/{qtbase,qtsvg,qtcharts}-<version>.spdx.json`) by `python tools/qt_attributions.py --qt-dir <Qt prefix>`. It lists the shipped Qt modules and plugins, the bundled libraries and the `qt_attribution.json` entries of those modules (name, version, SPDX licence, copyright), and the `LicenseRef-*` texts. Its first line is `Qt version: <x.y.z>`. The shipped scopes are listed in `SHIPPED_SCOPES` in the script; if windeployqt starts shipping another Qt DLL, the install step warns.
- After a Qt upgrade: run `python tools/qt_attributions.py --qt-dir <new Qt prefix> --fetch` (`--fetch` downloads texts for new SPDX ids) and commit the result. Until then configure warns, the install step stops (`GW_QT_ATTRIBUTION_CHECK=OFF` turns that into a warning), and the ctest `licenses_qt_attributions_current` fails.
- The package gets `licenses/Qt/` (the attribution file, every SPDX text it names, including `LGPL-3.0-only.txt` and `GPL-3.0-only.txt`, and the SBOMs), `licenses/CGAL/` (`GPL-3.0-or-later.txt`, `LGPL-3.0-or-later.txt`; CGAL's own notice is in `licenses/vcpkg/cgal/copyright`), `licenses/GSLIB/`, `licenses/vcpkg/<port>/copyright` and the Workbench's own licence files.
- The GPL-3.0 parts (Qt Charts in the GUI's chart views, CGAL's 2D triangulation packages compiled in through `gs_geom`) are listed in the header's "Parts of this program used under the GNU General Public License" section, with the Workbench components that use them and the upstream source locations. If a new component uses Qt Charts or `gs_geom` triangulation, add it there.

## Tools

```sh
python tools/check_provenance.py
```

Checks that every file under `libs/imported`, `schemas/gslib`, `third_party/gslib`, `samples` and `tests/imported` has exactly one entry (build glue such as `CMakeLists.txt`, `README.md`, `NOTICE`, `STATIOS-REFERENCE.md` and `gw_external.cmake` is ignored), that listed files exist, that `verbatim` hashes match, that `adapted` entries have a note, that Stanford-flagged files contain the notice, and that the status and source are valid. Exit code 1 on any problem. At `i3`: "provenance: 711 entries, 0 problems".

```sh
python tools/import_snapshot.py tools/import_specs/<source>.json [--source-repo PATH]
```

Imports a verbatim snapshot of a source repository from a spec (`tools/import_specs/`: `gridding-software.json`, `gridding-software-tests.json`, `variowin.json`, `wingslib.json`, `gslib-reborn.json`). Files are read with `git show <commit>:<path>` and get `verbatim` entries. Re-running replaces unchanged `verbatim` entries and stops at adapted files. Imports are committed as snapshot commits (one per source, unchanged files), followed by separate adaptation commits. The script's docstring refers to `docs/provenance.md`; this page is that document.
