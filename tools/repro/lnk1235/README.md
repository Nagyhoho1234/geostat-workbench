# LNK1235 on a valid library after an incremental relink (link.exe 14.52)

A minimal, self-contained reproduction of a defect in the incremental-link path of
MSVC `link.exe` 14.52.37032 (toolset 14.52.37025). It needs only Visual Studio:
no CMake, no Qt and no project code. It runs in about 10 seconds and writes only
into the work folder named on the command line. Workbench decision D50 / E45.

## Symptom

An incremental relink of an executable fails with

    L.lib : fatal error LNK1235: corrupt or invalid COFF symbol table

although the library is valid: `lib /list` reads it, and a full link of the same
files succeeds. The failed link deletes the `.exe` and the `.ilk`, so running the
same command again is a full link and succeeds. In a large build this looks
intermittent: only some executables fail, each one once per library change.

## Cause

The `.ilk` records, for every library member the executable loaded, the size of
the library file at the time of that link. On the next incremental link, if the
library has been re-archived and has grown, and the linker re-reads an
**unchanged** member whose COFF symbol/string table now ends beyond the **old**
library size, it reports LNK1235. Patching the cached old size in the `.ilk` to
the new size makes the same incremental link succeed.

All four conditions are needed:

1. `/INCREMENTAL` and an existing `.ilk` from an earlier successful link.
2. A static library used by the executable was re-archived since then and is larger.
3. The linker re-reads an unchanged member of that library that ends beyond the
   old size (in practice one of the last members: `lib.exe` stores members in
   reverse command-line order).
4. The executable's own objects changed enough to make the linker re-read
   unchanged members (here: one new string literal).

It is deterministic. Load, concurrency, the file cache, antivirus, PDB sharing
and in-place rewriting of the `.lib` play no part; deleting the `.lib` before
archiving (`set GW_DELETE_FIRST=1`) still fails.

## What the script does

`L.lib` = `a.obj b.obj c.obj`; `t.exe` = `main.obj` + `L.lib` and uses only
`fa` (a.obj) and `fb` (b.obj). `c.obj` is never linked in.

1. Compile, archive, full link (creates `t.ilk`).
2. `c.obj` grows (c1.cpp -> c2.cpp), so `a.obj` and `b.obj` move inside the
   re-archived, larger `L.lib` with their bytes unchanged; `main.obj` gains one
   string literal (main1.cpp -> main2.cpp). Re-archive and relink incrementally.
3. The same link command once more.

## Running it

From a plain `cmd` in this folder (the script finds `vcvars64.bat` with
`vswhere`, or set `VCVARS` to its full path):

    repro.bat w1 /INCREMENTAL
    repro.bat w2 /INCREMENTAL:NO
    set GW_VCVER=-vcvars_ver=14.44
    repro.bat w3 /INCREMENTAL

| Toolset (`link.exe`) | Flag | Step 2 | Step 3 |
|---|---|---|---|
| 14.52.37032 | `/INCREMENTAL` | `L.lib : fatal error LNK1235`, exit 1235, `t.ilk` is gone | exit 0 |
| 14.52.37032 | `/INCREMENTAL:NO` | exit 0 | exit 0 |
| 14.44.35230 | `/INCREMENTAL` | exit 0 | exit 0 |

Affected: `link.exe` 14.52.37032. Not affected: 14.44.35230. Releases between
14.44 and 14.52 were not tested.

## Workaround

Link executables and DLLs with `/INCREMENTAL:NO`. The Workbench does this for
every MSVC configuration (`GW_LINK_NO_INCREMENTAL`, `cmake/gw_helpers.cmake`) and
refuses to configure with incremental linking on a 14.5x linker. Re-test with
this script after each toolset update; incremental linking can come back once
step 2 passes.
