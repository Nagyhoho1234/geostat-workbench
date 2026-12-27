# GSLIB programs (`third_party/gslib`)

This directory holds the GSLIB Fortran programs used by the Geostatistics Workbench. They are a snapshot of [gslib-reborn](https://github.com/Nagyhoho1234/gslib-reborn) at commit `7a2f144`, a 64-bit Intel ifx rebuild of GSLIB 2 (Deutsch & Journel). The Workbench runs them as separate executables driven by `.par` files (decision D1) and never links Fortran into the application.

The directory is a standalone CMake project, separate from the C++ build, so C++ developers do not need a Fortran compiler.

## Contents

| Path | What it is |
|---|---|
| `gslib/` | The 38 GSLIB library routines, built into the static library `gs` |
| `<program>/` | The sources of the 49 programs (`.f`, `.inc`, `.f90`) |
| `sgsim/sgsim2.f`, `sgsim/sgsim2.inc` | Statios reference sources. **Never built and never packaged.** See `STATIOS-REFERENCE.md` |
| `data/` | The GSLIB sample data sets |
| `smoke_test/` | gslib-reborn's smoke-test `.par` files and their inputs |
| `<plot program>/<name>.par` | Sample `.par` files for the plot programs, which have no smoke-test `.par` |
| `upstream/` | gslib-reborn's `README.md`, `CHANGELOG.md`, `WORKFLOWS.md` and `CITATION.cff` |
| `NOTICE` | The Stanford GSLIB notices, including the routines that have no notice of their own |
| `CMakeLists.txt`, `README.md`, `NOTICE`, `STATIOS-REFERENCE.md` | Written in the Workbench, not imported |

Every imported file is listed in `/PROVENANCE.json`. Source changes made in the Workbench are marked `GW-ADAPT:` in the code and have status `adapted` in `PROVENANCE.json` (see [Source changes](#source-changes)).

## Programs (49)

These are the programs of gslib-reborn's `build_all.sh` / `build_all.bat`, built from the same source files:

- **Kriging:** `kt3d kb2d ik3d dual3d cokb3d newcokb3d`
- **Simulation:** `sgsim sgsim_fc sisim sisim_gs sisim_lm dssim lusim gtsim pfsim sasim ellipsim fluvsim iksim anneal`
- **Transforms:** `backtr backtr2 nscore trans histsmth bicalib bigaus`
- **Variography:** `gamv gam varmap newvarmap vmodel`
- **Post-processing and coordinates:** `declus postik postsim postsim2 addcoord addcoord2 rotcoord scatsmth draw`
- **PostScript plots:** `histplt probplt qpplt scatplt locmap pixelplt vargplt bivplt`

A few programs share a source directory: `cokb3d` is built from `cokb3d/newcokb3d.f`, `backtr2` from `backtr/backtr2.f`, `postsim2` from `postsim/postsim2.f` and `addcoord2` from `addcoord/addcoord2.f`. `iksim` and `anneal` each compile a Fortran 90 module first; CMake orders this itself.

## Building

The build writes all executables and `gslib_build.json` into one directory, `<build>/bin` by default. Use the Ninja generator.

### Windows, Intel ifx 2025.3

Run this from a `cmd` prompt:

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
call "C:\Program Files (x86)\Intel\oneAPI\compiler\2025.3\env\vars.bat" intel64
cmake -S third_party\gslib -B C:\gw\build\gslib -G Ninja -DCMAKE_Fortran_COMPILER=ifx -DCMAKE_BUILD_TYPE=Release
cmake --build C:\gw\build\gslib -j 10
```

Visual Studio's bundled CMake and Ninja work. They are in `Common7\IDE\CommonExtensions\Microsoft\CMake\{CMake\bin,Ninja}`.

The executables link the Intel runtime statically (`/libs:static /threads`) and depend only on `KERNEL32.dll` and `imagehlp.dll`, so no Intel DLLs have to be redistributed. The exception is `GSLIB_OPENMP=ON`: that build needs `libiomp5md.dll`.

### Linux, Intel ifx

```sh
source /opt/intel/oneapi/setvars.sh
cmake -S third_party/gslib -B build/gslib -G Ninja -DCMAKE_Fortran_COMPILER=ifx -DCMAKE_BUILD_TYPE=Release
cmake --build build/gslib -j 10
```

Large models may need `ulimit -s unlimited`, because Linux has no link-time stack reserve.

### macOS, gfortran

```sh
brew install gcc ninja cmake
cmake -S third_party/gslib -B build/gslib -G Ninja -DCMAKE_Fortran_COMPILER=gfortran -DCMAKE_BUILD_TYPE=Release
cmake --build build/gslib -j 10
```

`sisim_lm` is no longer excluded with gfortran: its prior-mean defect is fixed in the source (see [sisim_lm](#sisim_lm)), but the fixed program has not been built with gfortran yet. The gfortran configuration has **not been built yet**: there was no gfortran on the Windows development machine. The flags come from the FUSION_PLAN appendix A probe (GNU Fortran 13.3 on WSL), which built 48 of the 49 programs, all except `dssim`. The `dssim` error is fixed here.

### Flags

| Compiler | Fortran flags | Link | Where they come from |
|---|---|---|---|
| ifx, Windows | `/nologo /O2 /heap-arrays0 /libs:static /threads` | `/STACK:17179869184` (16 GiB reserve) | `build_all.bat`: `/O2 /heap-arrays0 /F17179869184`. `/F<n>` is the compiler driver's spelling of the linker's `/STACK:<n>`. `/libs:static /threads` (static multithreaded runtime) come from `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`; `/libs:static` also appears in `smoke_test/rebuild_failing.bat`. |
| ifx, Linux | `-O2 -heap-arrays 0` | `-static-intel` | `build_all.sh`: `-O2 -heap-arrays 0`. `-static-intel` is the Linux counterpart of `/libs:static`. |
| gfortran | `-O2 -std=legacy -w` | — | FUSION_PLAN appendix A probe |
| Debug (`CMAKE_BUILD_TYPE=Debug`) | the above, with `-O0`/`/Od`, debug info, traceback and bounds checks | | |

CMake's own per-configuration flags are replaced, so the flags recorded in `gslib_build.json` are exactly the ones used. gslib-reborn's `/Qopenmp-link:static` is not carried over: it does not enable OpenMP, and ifx 2025.3 ignores it.

### Options

| Option | Default | Meaning |
|---|---|---|
| `GSLIB_OPENMP` | `OFF` | Compile the OpenMP directives. They are off because the programs have only been checked serially (see [OpenMP](#openmp)). |
| `GSLIB_EXCLUDE` | empty | Semicolon-separated list of programs not to build |
| `GSLIB_OUTPUT_DIR` | `<build>/bin` | Where executables and `gslib_build.json` go |
| `GSLIB_STACK_RESERVE` | `17179869184` | Windows stack reserve in bytes. Empty means the linker default. |
| `GSLIB_EXTRA_FLAGS` | empty | Extra Fortran flags, appended to the defaults |

`cmake --install <build> --prefix <dir>` copies the executables, `gslib_build.json` and `NOTICE` to `<dir>/bin`.

### `gslib_build.json`

CMake writes this file when it generates the build, into the output directory next to the executables. It records:

- the gslib-reborn commit, read from `PROVENANCE.json`;
- the Workbench commit, with `-dirty` if `third_party/gslib` has uncommitted changes;
- the compiler ID and version;
- the Fortran and link flags;
- whether OpenMP is on;
- the programs that were built and the ones that were excluded.

The oracle fixtures and run records embed this file. Example from the Windows build:

```json
"compiler": {"id": "IntelLLVM", "version": "2025.3.0", "executable": "ifx.exe"},
"fflags": ["/nologo", "/O2", "/heap-arrays0", "/libs:static", "/threads"],
"ldflags": ["/STACK:17179869184"],
"openmp": false
```

## Running

Most programs ask for the parameter file name on standard input:

```sh
echo kt3d.par | kt3d
```

File names inside `.par` files are read as `character*40`, so keep paths short and run from the directory that holds the inputs. **Do not trust the exit code.** Error paths end in a bare `stop`, which exits with code 0. Check instead that the declared output files exist and are not empty. Every failure in the table below exited with code 0.

## Smoke-run results (Windows, ifx 2025.3, serial build)

Each program ran in its own fresh temporary directory outside the repository. The directory held a copy of `smoke_test/` as the working directory, with `data/` next to it so that `../data/...` resolves. The plot programs used their sample `.par` file. `vargplt` is interactive: it was given `gamv.out` from the `gamv` run and answered on stdin. Before each run, the declared output files were deleted from the run directory, so a file shipped with the inputs is never counted as output.

All 49 programs **built**. 45 produced their declared outputs from the shipped inputs. The other 4 stopped with an input error caused by gslib-reborn's smoke-test data. A second run changed only the copy in the temporary directory, and then all 4 produced their outputs.

| Program | Build | `.par` | Declared output (size) | Output produced |
|---|---|---|---|---|
| kt3d | OK | `kt3d.par` | `kt3d.out` (52,615 B) | yes |
| kb2d | OK | `kb2d.par` | `kb2d.out` (47,547 B) | yes |
| ik3d | OK | `ik3d.par` | `ik3d.out` (4,417 B) | yes |
| dual3d | OK | `dual3d.par` | `dual3d.out` (1,700 B) | yes |
| cokb3d | OK | `cokb3d.par` | `cokb3d.out` (67,588 B) | yes |
| newcokb3d | OK | `newcokb3d.par` | `newcokb3d.out` (67,588 B) | yes |
| sgsim | OK | `sgsim.par` | `sgsim_run.out` (35,030 B) | yes |
| sgsim_fc | OK | `sgsim_fc.par` | `sgsim_fc.out` (35,030 B) | yes |
| sisim | OK | `sisim.par` | `sisim_run.out` (25,102 B) | yes |
| sisim_gs | OK | `sisim_gs.par` | `sisim_gs.out` (25,102 B) | yes |
| sisim_lm | OK | `sisim_lm.par` | `sisim_lm.out` (25,102 B) | yes, but **not valid** in the snapshot build (fixed since, see [sisim_lm](#sisim_lm)) |
| dssim | OK | `dssim.par` | `dssim.out` (35,041 B) | yes |
| lusim | OK | `lusim.par` | `lusim.out` (935 B) | yes |
| gtsim | OK | `gtsim.par` | `gtsim.out` (20,067 B) | yes |
| pfsim | OK | `pfsim.par` | `pfsim.out` (35,064 B) | yes |
| sasim | OK | `sasim.par` | `sasim.out` (1,430 B) | yes |
| ellipsim | OK | `ellipsim.par` | `ellipsim.out` (10,038 B) | yes |
| fluvsim | OK | `fluvsim.par` | `fluvsim.out` (200,038 B) | yes |
| iksim | OK | `iksim.par` | `iksim_ik3d.out` (4,417 B), `iksim_postik.out` (7,596 B) | yes (the `.par` turns simulation off, so `iksim.out` is not written) |
| anneal | OK | `anneal.par` | `anneal.out` (697 B) | yes |
| backtr | OK | `backtr.par` | `backtr.out` | no: "zmax should be no less than the last entry in the transformation table" (zmax 20, `nscore.trn` reaches 58.32). With zmax 60 in the run copy: yes (113,938 B) |
| backtr2 | OK | `backtr.par` | `backtr.out` | same as `backtr`. With zmax 60: yes (70,077 B) |
| nscore | OK | `nscore.par` | `nscore.out` (6,179 B), `nscore.trn` (3,780 B) | yes |
| trans | OK | `trans.par` | `trans.out` (1,999 B) | yes |
| histsmth | OK | `histsmth.par` | `histsmth_run.out` (2,237 B), `histsmth.ps` (5,664 B) | yes |
| bicalib | OK | `bicalib.par` | `bicalib_run.out` (142,760 B), `bicalib_run.cal` (506 B), `bicalib_run.rep` (2,313 B) | yes |
| bigaus | OK | `bigaus.par` | `bigaus.out` (3,771 B) | yes |
| gamv | OK | `gamv.par` | `gamv.out` (928 B) | yes |
| gam | OK | `gam.par` | `gam.out` (1,572 B) | yes |
| varmap | OK | `varmap.par` | `varmap.out` (37,607 B) | yes |
| newvarmap | OK | `newvarmap.par` | `newvarmap.out` (37,607 B) | yes |
| vmodel | OK | `vmodel.par` | `vmodel.var` (1,399 B) | yes |
| declus | OK | `declus.par` | `declus.out` (7,579 B), `declus.sum` (482 B) | yes |
| postik | OK | `postik.par` | `postik.out` (1,429 B) | yes |
| postsim | OK | `postsim.par` | `postsim.out` (87,569 B) | yes |
| postsim2 | OK | `postsim.par` | `postsim.out` (27,529 B) | yes |
| addcoord | OK | `addcoord.par` | `addcoord.out` (107,012 B) | yes |
| addcoord2 | OK | `addcoord.par` | `addcoord.out` (107,031 B) | yes |
| rotcoord | OK | `rotcoord.par` | `rotcoord.out` (9,704 B) | yes |
| scatsmth | OK | `scatsmth.par` | `scatsmth.out` | no: "No smoothed X distribution file" (`histsmth.out` is not among the inputs). With the `histsmth` run's output copied in as `histsmth.out`: yes (330,046 B) |
| draw | OK | `draw.par` | `draw.out` (4,060 B) | yes |
| histplt | OK | `histplt/histplt.par` | `histplt.ps` (8,203 B) | yes |
| probplt | OK | `probplt/probplt.par` | `probplt.ps` (6,040 B) | yes |
| qpplt | OK | `qpplt/qpplt.par` | `qpplt.ps` (3,781 B) | yes |
| scatplt | OK | `scatplt/scatplt.par` | `scatplt.ps` (6,685 B) | yes |
| locmap | OK | `locmap/locmap.par` | `locmap.ps` (17,469 B) | yes |
| pixelplt | OK | `pixelplt/pixelplt.par` | `pixelplt.ps` (27,524 B) | yes |
| vargplt | OK | stdin answers | `vargplt.001` (3,690 B) | yes |
| bivplt | OK | `bivplt/bivplt.par` | `bivplt.ps` | no: "Must have smoothed bivariate dist" (`scatsmth.out` is not among the inputs). With the `scatsmth` run's output: yes (94,684 B) |

`backtr2`, `postsim2` and `addcoord2` have no smoke-test `.par` of their own. Their `readparm` reads exactly the same lines as `backtr`, `postsim` and `addcoord`, so they ran on those programs' `.par` files.

The smoke run checks only that output exists. It does not check values: that is the numeric oracle, `tools/generate_gslib_oracle.py` and the fixtures in `tests/oracle/` (see `tests/oracle/README.md`).

## Source changes

| Change | Files | Why |
|---|---|---|
| TAB indentation replaced by spaces | `dssim/dssim.f` (snapshot lines 428–430 and 439–441) | ifx counts a TAB as one character, so these statements stayed within 72 columns. With TABs expanded they ran past column 72, and gfortran failed with "Bad continuation line" at 429. One string literal is split at a different word; the printed message is unchanged. |
| `primn` moved into module `sisim_lm_prior`, allocated in `readparm`; `gindex` declared `INTEGER` in `krigeall` | `sisim_lm/sisim_lm.f`, `sisim_lm/sisim_lm.inc` | The local prior means were read into an unallocated, routine-local array and never used. See [sisim_lm](#sisim_lm). |
| `!$OMP THREADPRIVATE(/iaco/)` after every `COMMON /iaco/` | `gslib/acorni.f`, `anneal.inc`, `draw.f`, `dssim.inc`, `ellipsim.f`, `fluvsim.f` (2 units), `fluvsim.inc`, `histsmth.f`, `iksim.inc`, `iksim/trans.f`, `lusim.inc`, `nscore.f`, `sasim.inc`, `scatsmth.f`, `trans/trans.f` | `sgsim`, `sgsim_fc`, `sisim`, `sisim_gs` and `sisim_lm` declare the random-number state `/iaco/` THREADPRIVATE; the other declarations did not. OpenMP requires the directive in every scoping unit that declares the block, and gfortran `-fopenmp` failed at link with a TLS mismatch. Without OpenMP the directive is a comment. |

## OpenMP

OpenMP is off by default. These results come from the Windows ifx build:

- `GSLIB_OPENMP=ON` builds all 49 programs.
- With `OMP_NUM_THREADS=1`, its smoke outputs are byte-identical to the serial build, except one value in `sgsim` and `sgsim_fc` that differs in the last printed digit.
- With `OMP_NUM_THREADS=4`, `kt3d` and `ik3d` die with a stack overflow (exit code `0xC00000FD`) after writing only the header, unless `OMP_STACKSIZE` is raised. gslib-reborn's `bench_run.bat` uses `128M`. The variogram maps (`varmap`, `newvarmap`) then differ in the last digits.

The serial build is the validated configuration.

## sisim_lm

`sisim_lm` (SISIM with locally varying prior means) had two defects in the snapshot. Both were found with an ifx `/check:all` build:

1. **The prior-mean grid was read into an unallocated array.** `primn` was declared `real, allocatable` in `sisim_lm.inc`, and that file is included in every routine, so each routine got its *own* local `primn`. `readparm` stored the prior means into its unallocated copy (snapshot `sisim_lm.f:439`). ifx reported "Subscript #2 of the array PRIMN has value 1 which is greater than the upper bound of -1". This was the segmentation fault in `readparm` that the gfortran probe saw. At `/O2`, ifx removed these dead stores, so the Release build did not crash.
2. **`krigeall` read its own unallocated `primn`,** with a subscript `gindex` that was implicitly `REAL` while the caller passes an `INTEGER` (snapshot `sisim_lm.f:753` → `:1015`). ifx reported "Attempt to fetch from allocatable variable PRIMN when it is not allocated".

So the snapshot's Release build ran and wrote output, but the local prior means were never used.

**Fix (GW-ADAPT).** `primn` now lives in the module `sisim_lm_prior` at the top of `sisim_lm.f` (as `iksim_mod.f90` does for IKSIM). `readparm`, `sisim` and `krigeall` use the module; `readparm` allocates `primn(ncut,nxyz)` before reading the prior file, and `sisim` no longer allocates its own copy. `krigeall` declares `gindex` `INTEGER`. `results` stays in the include file: only `sisim` uses it.

**Verification (Windows, ifx 2025.3, `/O2 /check:all /traceback`).** The smoke-test `.par` runs with no runtime-check error. A 20 × 20 test with no conditioning data in the search radius and a prior cdf of (0.90, 0.95, 0.99) on the left half and (0.05, 0.10, 0.15) on the right half (thresholds 1, 2, 3; z in [0, 4]) gives these realization means:

| Case | Fixed: left / right | Snapshot build: left / right |
|---|---|---|
| no previous nodes, full IK and median IK | 0.660 / 3.200 | 3.117 / 3.096 and 3.109 / 3.092 |
| 12 previous nodes, full IK and median IK | 0.804 / 2.974 | 3.511 / 3.500 |

The fixed program follows the local prior means; the snapshot build ignored them. `sisim_lm` is built by default with every compiler again. The gfortran build of the fixed source is still to be run on macOS CI.
