# Architecture

This document is the orientation a future maintainer needs before touching
`ParFile.cpp` or `ParameterFormWidget.cpp`. The schema DSL described here is
genuinely subtle in a few places (shared count fields, nested repeat groups
with per-repetition-local count fields) — read this before editing either
file, not just the code comments in isolation.

## The core idea

**One JSON schema file per GSLIB program, under `schemas/*.json`, drives
everything**: the parameter form the user fills in, the `.par` file that gets
written to disk, the `.par` file that gets read back, and which executable
gets invoked. There is **zero per-program code anywhere in the app** — not in
`MainWindow`, not in `ParameterFormWidget`, not in `ParFile.cpp`. Adding
support for a new GSLIB program never means writing C++; it means authoring a
new `schemas/<name>.json` (see "Adding a new program" below).

Three static/executable targets (`src/CMakeLists.txt`):
- **`wingslib_core`** — headless, no Qt Widgets dependency: `ProgramSchema`
  (the schema model + JSON loader), `ParFile` (`.par` read/write), `BackendRegistry`,
  `ConfigManager`, `ProcessRunner`, `GeoEasData`. Testable without a display.
- **`wingslib_gui`** — Qt Widgets layer: `ParameterFormWidget` (the generic
  schema-driven form), `SettingsDialog`, and the `src/gui/charts/` native
  chart view classes.
- **`WinGslibQt`** — the executable (`src/main.cpp` + `MainWindow`), which
  scans `schemas/` at startup, builds a `Programs` menu from whatever loads
  successfully, and wires a `ParameterFormWidget` + Run/View Output buttons
  to whichever program the user selects.

## The schema JSON grammar

A schema (`ProgramSchema`, `src/core/ProgramSchema.h`) has:

- `program`, `executable`, `title` — identifying strings. `executable` is the
  canonical name `BackendRegistry` looks for on disk (see below) and is also
  used to derive the `.par` filename (`<executable>.par`).
- **`fields`** — the flat pool of every scalar parameter the schema uses,
  each a `ParameterField{name, type, label, defaultValue}`. `type` is one of
  `Int`, `Float`, `String`, `FilePath` (`FieldType` enum). This pool is
  looked up by name from `sequence` entries below; a field only gets a form
  widget/`.par` line if some `sequence` entry actually references it.
- **`sequence`** — the ordered list of physical `.par` file lines/blocks,
  each a `SequenceEntry` tagged by `SequenceKind`. This is what actually
  drives reading/writing/rendering, in file order. Three kinds:

### `line`

Fixed fields on one physical line, e.g.
```json
{"kind": "line", "fields": ["nx", "xmn", "xsiz"]}
```
Writes `<nx> <xmn> <xsiz>    -label1,label2,label3` on write; on read, splits
the next physical line on whitespace and assigns tokens positionally to
`nx`, `xmn`, `xsiz` in order, converting per each field's declared type.

### `countedList`

N same-typed values on one line, where N is the current value of an earlier
scalar `Int` field (the `countField`):
```json
{"kind": "countedList", "name": "colkeep", "countField": "ncolkeep",
 "itemType": "Int", "itemLabel": "columns to keep"}
```
(`schemas/draw.json`.) The list's values live in the returned `QVariantMap`
under the key `name` (`"colkeep"`), as a `QVariantList`. `countField` is
**read from `scope`, not re-derived from the list's own length**, when
writing — but when a `ParameterFormWidget` is asked for its current
`values()`, the count field's value in the returned map is derived from the
list's *actual current row count* in the UI, not read back from the (now
disabled — see below) count-field spinbox, so a user who has added/removed
rows always gets a self-consistent `.par` file.

### `repeatGroup` — flat form

N repetitions of a multi-line template, N from an earlier `countField`:
```json
{"kind": "repeatGroup", "name": "structures", "countField": "nst",
 "itemFields": [{"name": "it", "type": "Int", "label": "structure type", "default": 1}, ...],
 "itemLines": [["it", "cc", "ang1", "ang2", "ang3"], ["aa", "aa1", "aa2"]]}
```
(`schemas/vmodel.json`, the variogram-structures block used by most
kriging/simulation programs.) `itemFields` is this group's own private field
pool (scoped to one repetition — these names do **not** need to be unique
against the top-level `fields` pool, and mean nothing outside this group).
`itemLines` is the flat, single-level shorthand: each repetition is rendered
as that many `line` entries, in order, against `itemFields`. The result is
stored as a `QVariantList` of `QVariantMap`, one map per repetition.

**The `outfile` naming convention** — load-bearing, not a style preference:
every schema's primary output field, regardless of what the Fortran source
actually calls its output variable, **must be named exactly `"outfile"`** in
`fields`. `MainWindow::viewOutputFile()` reads
`m_currentForm->values()["outfile"]` unconditionally to know what file to
open, and `ParameterFormWidget::buildLineInto` checks
`fieldName == QStringLiteral("outfile")` to decide whether a `FilePath`
field's browse button should be a *save* dialog (file need not exist yet) or
an *open* dialog (file should already exist). Get this wrong and "View
Output" silently looks at the wrong file, or the browse button prompts with
the wrong dialog type — there is no compile-time or schema-load-time check
that catches a missing/misnamed `outfile` field.

### `repeatGroup` — nested form (`itemSequence`)

Some programs' repeat groups aren't flat — each repetition needs its own
locally-scoped count field driving a further nested repeat. The engine
represents this with `itemSequence` (an ordered `QVector<SequenceEntry>`,
same shape as the top-level `sequence`) **instead of** `itemLines`. When
`itemSequence` is non-empty it is used; `itemLines` remains the flat
shorthand every non-nested schema uses (`effectiveItemSequence()`, duplicated
identically in `ParFile.cpp` and `ParameterFormWidget.cpp`, translates
`itemLines` into an equivalent one-`line`-entry-per-row `itemSequence` at
read/write/render time — schemas are never migrated, both forms share one
recursive code path).

**Worked example: IK3D (`schemas/ik3d.json`)**, the real case this was built
for. IK3D reads `ncut` thresholds; each threshold has its own nested
variogram model with its own number of structures. In `ik3d.f` (see the
`_note` fields in the schema JSON, which cite the exact Fortran source
lines):
```
do i=1,ncut
    read(lin,*) nst(i), c0(i)
    do j=1,nst(i)
        read(lin,*) it(index), cc(index), ang1..ang3
        read(lin,*) aa, aa1, aa2
    end do
end do
```
This is genuinely two-level nesting: the outer loop (count = the top-level
`ncut` field) reads its own per-iteration `nst`/`c0` pair, then an **inner**
loop whose count is `nst` — a field that only exists *within that one
iteration's own scope*, not anywhere in the top-level `fields` pool. The
schema models this as:
```json
{"kind": "repeatGroup", "name": "thresholds", "countField": "ncut",
 "itemFields": [{"name": "nst", ...}, {"name": "c0", ...}],
 "itemSequence": [
     {"kind": "line", "fields": ["nst", "c0"]},
     {"kind": "repeatGroup", "name": "structures", "countField": "nst",
      "itemFields": [...it/cc/ang1/ang2/ang3/aa/aa1/aa2...],
      "itemLines": [["it","cc","ang1","ang2","ang3"], ["aa","aa1","aa2"]]}
 ]}
```
The inner `repeatGroup`'s `countField` (`"nst"`) resolves against the
*outer* repetition's own `itemFields`/values, not the schema's top-level
`fields` — i.e. `countField` lookup is always scoped to whichever level of
nesting is currently being read/written/rendered, not global.

**Why this needed a genuine engine extension**, not just a bigger JSON shape:
the original flat engine's `writeSequence`/`readSequence` (`ParFile.cpp`) and
form-building code took a single flat field-name-to-`ParameterField` map and
a single flat value map as given. Representing "this count field is local to
one repetition of an outer loop" requires recursing with a **fresh** field
index and value scope per repetition, not just a bigger flat one. The fix,
present in the current code, is a recursive `(sequence, fieldIndex, scope)`
design:

- `ParFile.cpp`: `writeSequence(sequence, fieldIndex, scope, out, errorOut)`
  and `readSequence(sequence, fieldIndex, lines, idx, scope, errorOut)`
  (anonymous-namespace free functions). Hitting a `RepeatGroup` entry builds
  a **child** field index from that entry's own `itemFields` and a **child**
  scope from `scope.value(entry.repeatGroupName)`'s per-item `QVariantMap`,
  then recurses — so a nested `repeatGroup`'s `countField` lookup
  (`scope.value(entry.countField)`) resolves against the *child* scope built
  for that one repetition, never the parent's.
- `ParameterFormWidget.cpp`: mirrors this exactly with a `RowScope` struct
  (`ParameterFormWidget.h`) — `fieldsByName`, `fieldWidgets`,
  `countedLists`/`repeatGroups` (`ListState`), and `countFieldOwners`, all
  scoped to one level of nesting. `buildRepeatGroupInto` gives each row its
  own `std::shared_ptr<RowScope>` and recurses into
  `buildSequenceInto(state.itemSequence, *rowScope, rowLayout)` — so IK3D's
  per-threshold `nst` field gets its own spinbox and its own inner
  Add/Remove-button-driven row list, independent of every other threshold's
  `nst`. `scopeValues`/`setScopeValues` recurse the same way for
  extraction/population. Row removal deletes the row's container
  **synchronously**, not via `deleteLater()` — a nested group's own
  Add/Remove buttons hold a raw `RowScope*` in their click-lambda capture, and
  deferred deletion would leave those buttons clickable against a
  freshly-dangling scope until the next event-loop iteration (see the comment
  at `ParameterFormWidget::removeRepeatGroupRow`).

### Multiple lists sharing one count field

Some programs read several *separate* physical lines, all the same length,
all driven by the same count field — not one repeat group of paired lines,
but N independent parallel lists. Two real examples:

- **IK3D**: `thres` (thresholds) and `gcdf` (global cdf/pdf) are two
  `countedList` entries, both with `"countField": "ncut"` — and the
  `thresholds` repeat group *further down the same schema* is **also** keyed
  on `ncut`. All three must stay the same length as each other and as
  whatever the user sets `ncut` to.
- **MAPS** (`schemas/maps.json`): `categories`, `targetProportions`, and
  `targetFactors` are three `countedList` entries all sharing
  `"countField": "ncat"` — confirmed against `p5a2.par`'s three separate
  lines (category codes / target proportions / target-proportion factors),
  not the two the original task brief anticipated (see that schema's
  `_note` field for the correction).

`ParameterFormWidget` keeps these synchronized via `RowScope::countFieldOwners`
(`QMap<QString, QVector<QString>>`): every `CountedList`/`RepeatGroup` entry
bound to a given `countField`, within one scope, registers itself as an
owner of that field. The count field's own spinbox is disabled once
*anything* is bound to it (`buildSequenceInto`'s post-loop pass) — the row
list(s) become the source of truth. A single synchronized
`addRowForCountField(countField)` / `removeRowForCountField(countField)` pair
(not one per list) is what every Add/Remove button for **any** entry sharing
that count field actually calls, so `thres`/`gcdf`/`thresholds` (or MAPS's
three lists) can never drift to different lengths from each other. Reading
the count field's value back out (`scopeValues`) reads the row count from
whichever owner registered *first*, trusting that the synchronized add/remove
path has already kept every other owner equal.

## The read/write round-trip contract

`writeParFile`/`readParFile` (`src/core/ParFile.h/.cpp`) are the only two
entry points. Both:
1. Locate the `START OF PARAMETERS:` marker — GSLIB's own executables scan
   for a line whose **first 4 characters** are `STAR` and ignore everything
   before it (a header/comment convention from the original tool); `readParFile`
   replicates this by skipping to the first such line before reading anything.
2. Delegate to the recursive `writeSequence`/`readSequence` described above,
   walking `schema.sequence` (not the vestigial `ProgramSchema::lines`
   member, which is still parsed from JSON if a schema happens to use a
   `"lines"` key but is not read by anything — `sequence` is the only
   mechanism actually in use by every current schema).

**Known limitation — multi-word `String`/`FilePath` fields.** `readSequence`'s
`Line` case splits the physical line on whitespace
(`split(QRegularExpression("\\s+"), Qt::SkipEmptyParts)`) and assigns tokens
to `entry.lineFields` **positionally, one token per field, in order**. There
is no quoting and no "consume the rest of the line" field flag in the current
code (grep confirms no `greedy` concept exists anywhere in `ProgramSchema.h`,
`ParFile.cpp`, or any schema). A `String`/`FilePath` field whose real value
contains an embedded space would both write as more than one token (breaking
every field's positional alignment on write, since `formatValue` for
`String`/`FilePath` just returns the value as-is and the caller joins tokens
with a single space) and, symmetrically, mis-align every field that follows
it on the same physical line when read back. In practice this hasn't bitten
any of the 48 authored schemas because GSLIB filenames/labels are
conventionally single tokens — but it is a real gap, not a theoretical one,
and should be the first thing checked if a future program's schema needs a
field like a free-text title.

## `BackendRegistry`'s naming convention

`BackendRegistry` (`src/core/BackendRegistry.h/.cpp`) takes a fixed list of
canonical program names (built by `MainWindow` from every successfully-loaded
schema's `executable` field) and, on `rescan(backendDir)`, checks for
`<backendDir>/<name>.exe` on Windows (`Q_OS_WIN`) or `<backendDir>/<name>`
everywhere else. It does not search `PATH`, does not cache across `rescan`
calls (each call clears and rebuilds `m_resolvedPaths` from scratch), and
treats "exists and is a file" as the only availability check — it never
actually runs the executable to confirm it works.

## Adding a new program: recipe

1. **Read the program's Fortran source's parameter-reading section** (in the
   separate GSLIB Reborn source tree, e.g. `<gslib-src>/<program>/<program>.f`)
   — specifically the `read(lin,...)` calls in order, starting right after
   the `STAR`-marker skip. This is ground truth; never guess a field's
   meaning or grouping from a `.par` file's trailing comment alone if the
   source disagrees.
2. **Cross-reference `Statios/WinGslib/p5a2.par`** — the bundled reference
   parameter file covering (nearly) every WinGslib program — for realistic
   default values and human-readable labels (the trailing `-comment` text
   after each value). If a working `.par` example exists elsewhere for that
   program, cross-check field count/grouping against it too.
3. **Author `schemas/<executable>.json`**: `fields` for every scalar
   (including every `repeatGroup`'s own `itemFields`, scoped separately), and
   `sequence` walking the physical file in order using `line`/`countedList`/
   `repeatGroup` (nested `itemSequence` only if the source genuinely needs
   it — check for a per-iteration-local count field before assuming one
   level of nesting suffices). The primary output field must be named
   `outfile` (see above) even if the Fortran variable is called something
   else — the schema's field *names* are yours to choose, only the `.par`
   file's line order/values have to match the real format.
4. **Write `tests/test_schema_<executable>.cpp`**: load the schema, assert
   `program`/`executable`/`title` and a few specific field names/types/
   defaults, assert `sequence.size()` and each entry's `kind`. If the
   program has a real compiled `.exe`, add a round-trip + real-executable
   integration test in the same file, following the existing pattern in any
   of the 31 tier-1 `test_schema_*.cpp` files: write known-good values via
   `writeParFile`, run the real executable via `ProcessRunner`, assert exit
   code 0 **and** a concrete success artifact (see gotcha #2 below) —
   `QSKIP` if the executable isn't present. If there's no `.exe`, write a
   schema-load + write/read round-trip test only, no process execution.
5. **Register the new test** in `tests/CMakeLists.txt`
   (`add_wingslib_test(test_schema_<executable> test_schema_<executable>.cpp)`).
   No `MainWindow` changes are needed — it picks up any schema dropped into
   `schemas/` automatically by scanning the directory at startup.

**Gotchas that came up repeatedly** (from
`docs/superpowers/plans/2026-07-22-wingslib-qt-full-coverage.md`'s Schema
Task Template — still worth re-reading in full before a large batch of new
schemas):

- **`FilePath` fields are read via a fixed `(a40)` Fortran format** — only
  the first 40 characters of the line are transferred into the filename
  variable, regardless of the variable's declared length in the Fortran
  source. Long absolute paths silently truncate mid-string. Integration
  tests must copy referenced input files into an isolated working directory
  under short local names (`data.dat`, not
  `C:\...\some\long\nested\path\data.dat`) and run with that directory as
  the process's working directory — never pass a long absolute path as a
  `.par` field value in a test.
- **GSLIB's error paths use a bare Fortran `stop`, which still exits with
  code 0.** Exit code 0 alone is never sufficient evidence a run succeeded —
  every integration test must additionally assert on a concrete success
  artifact, at minimum the primary output file's existence (stronger: a
  non-trivial size or specific content check).
- **Not every program takes its `.par` filename as a CLI argument.** Some
  (ADDCOORD, BACKTR) do, via `getarg(1,str)` with a stdin-prompt fallback.
  Others (ANNEAL) don't — they unconditionally read the filename from stdin
  via `read(*,'(a40)') str`, with no `getarg` call anywhere in the source at
  all. Grep the target program's `.f` source for `getarg` before assuming
  CLI-argument invocation works; if it's absent, invoke via
  `QProcess::setStandardInputFile()` pointed at a small text file containing
  the `.par` filename plus a newline, with `setWorkingDirectory` set so a
  short relative filename resolves — an anonymous pipe does not reliably
  satisfy a Fortran unit-5 read; it needs to be a real file.
