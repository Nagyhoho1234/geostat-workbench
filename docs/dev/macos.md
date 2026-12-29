# Building and testing on macOS

The `macos-clang` preset builds the Workbench with Apple clang and the 49 GSLIB programs with Homebrew's GNU Fortran. These steps were run on macOS 26.2 (Apple Silicon, arm64) with the Xcode Command Line Tools (Apple clang 17.0.0, clang-1700.6.3.2, macOS 26.2 SDK), Homebrew, CMake 4.4 and Ninja 1.13. They give a full build, a ctest run with every test passing in the C and de_DE locales, and a `.tar.gz` package with an unsigned `GeostatWorkbench.app`. Everything except the Homebrew packages goes under `~/gw`, and none of it needs `sudo`. The binaries are built for macOS 15.0 and newer (D53, section 4), so they do not need the build host's macOS; CI builds them on `macos-15` ([ci.md](ci.md)).

## 1. Homebrew packages

```sh
eval "$(/opt/homebrew/bin/brew shellenv)"      # non-login shells; it is in ~/.zprofile
brew install cmake ninja gcc pkg-config gdal proj geos cgal eigen boost \
    nlohmann-json catch2 libzip hdf5 gmp mpfr python@3.11
```

At the time of the port Homebrew provided GDAL 3.13.3, PROJ 9.8.1, GEOS 3.15.0, CGAL 6.2.1, Eigen 5.0.1, Boost 1.92, libzip 1.11.4, HDF5 2.2.0, nlohmann-json 3.12.0, Catch2 3.16.0 and GCC 16.2 (for `gfortran`). SQLite comes from the macOS SDK. `cmake/gw_dependencies.cmake` needs no macOS-specific code for these: the preset puts `/opt/homebrew` in `CMAKE_PREFIX_PATH` and every package is found through its CMake config.

**C++ compiler.** Apple clang is enough: its libc++ has everything the code uses (`std::expected`, `std::format`, ranges, floating-point `std::to_chars`), so Homebrew LLVM is not needed. Floating-point parsing does not use `std::from_chars`, which Apple's libc++ has only in Xcode 26 and only for a macOS 26 deployment target: `gs::core::from_chars` and `gw::text::from_chars` use the vendored fast_float (`third_party/fast_float`, D53). The one gap is the C++17 mathematical special functions (`std::cyl_bessel_j` and friends), which libc++ has never had. `gs_expr` already switches to Boost.Math there (`GS_SPECIAL_MATH_USES_BOOST`, configure check `GS_HAVE_STD_SPECIAL_MATH`).

## 2. Qt 6.8.3 and Python (in the home directory)

The same Qt as on Windows and Linux, from aqtinstall, in a virtual environment that also provides `jsonschema` for the `wingslib_schema_bindings` test. Homebrew's default Python 3.14 refuses `pip install` outside a venv and its `ensurepip` failed, so the venv uses `python3.11`:

```sh
mkdir -p ~/gw
/opt/homebrew/bin/python3.11 -m venv ~/gw/venv
~/gw/venv/bin/pip install aqtinstall jsonschema mpmath
~/gw/venv/bin/aqt install-qt mac desktop 6.8.3 clang_64 -m qtcharts -O ~/gw/qt
```

This creates `~/gw/qt/6.8.3/macos` (universal arm64/x86_64 frameworks, with Qt SVG and the SBOMs in `sbom/`). `mpmath` is only needed to regenerate the special-function reference values (section 6).

## 3. Environment

`~/gw/env.sh`:

```sh
eval "$(/opt/homebrew/bin/brew shellenv)"
export GW_BUILD_ROOT=$HOME/gw/build
export GW_QT_DIR=$HOME/gw/qt/6.8.3/macos
```

The `macos-clang` preset builds in `$GW_BUILD_ROOT/macos-clang` with `/usr/bin/clang++`, puts `$env{GW_QT_DIR};/opt/homebrew` in `CMAKE_PREFIX_PATH` and uses `/opt/homebrew/bin/gfortran` for GSLIB (`GW_GSLIB_FORTRAN_COMPILER`).

## 4. Configure, build

```sh
git clone <repo> ~/gw/src && cd ~/gw/src
source ~/gw/env.sh
cmake --preset macos-clang -DPython3_EXECUTABLE=$HOME/gw/venv/bin/python3
cmake --build --preset macos-clang
cmake --preset macos-clang                # once more, after the first build (see linux.md)
```

- **Deployment target.** `CMakeLists.txt` sets `CMAKE_OSX_DEPLOYMENT_TARGET` to 15.0, the release of the `macos-15` CI runner, unless it is given on the command line or in `MACOSX_DEPLOYMENT_TARGET`. The code itself would allow 13.3 (Qt 6.8 supports macOS 12 and later; floating-point `std::to_chars` in Apple's libc++ needs 13.3). Check a binary with `otool -l bin/gwb | grep -A4 LC_BUILD_VERSION` (`minos 15.0`). On a macOS 26 host Apple's ld warns that the Homebrew libraries (and Catch2's static library, in the tests) "were built for newer macOS version" than 15.0: Homebrew builds them for the host's macOS. That is expected; at run time the user's own Homebrew supplies libraries built for their macOS.
- **GSLIB.** `third_party/gslib` is built as an ExternalProject with gfortran 16 (`-O2 -std=legacy -w`, plus `-mmacosx-version-min=15.0` for compiling and linking, because CMake passes no deployment-target flag to GNU Fortran), no source change. The programs load `libgfortran.5.dylib` and `libquadmath.0.dylib` by their absolute Homebrew install names (`/opt/homebrew/opt/gcc/lib/gcc/current/...`), so no rpath is involved and the gfortran runtime never meets the clang/libc++ runtime: the programs are separate processes. `gslib_build.json` records `GNU 16.2.0`, `Darwin-arm64`.
- **The GUI is an application bundle.** On macOS `GeostatWorkbench` is a `MACOSX_BUNDLE`: `bin/GeostatWorkbench.app/Contents/MacOS/GeostatWorkbench`. Tests refer to the target, so they find it. In the build tree it falls back to the source `schemas/` and to `GW_GSLIB_BIN_DIR`, as on the other platforms.
- **AGL.** Qt 6.8.3's `FindWrapOpenGL.cmake` links the AGL framework, which the macOS 26 SDK no longer contains (`ld: framework 'AGL' not found` for every Qt Charts/OpenGL executable). `cmake/gw_dependencies.cmake` removes AGL from `WrapOpenGL::WrapOpenGL` when the SDK (`CMAKE_OSX_SYSROOT`, or `xcrun --show-sdk-path` when CMake 4 leaves it empty) has no `AGL.framework`. Nothing in Qt 6 uses it.
- **Warnings.** Apple clang found one new `-Werror` warning in Workbench code, `-Wunused-lambda-capture` (a lambda captured `this` only to call the static `tr()`). Apple's ld warns about every static library CMake repeats on the link line ("ignoring duplicate libraries"); `cmake/gw_helpers.cmake` passes `-no_warn_duplicate_libraries` when the linker knows it. Apart from the Homebrew version warnings above, the build has no other warnings in Workbench code.
- **Case-insensitive APFS.** A scan of every `#include` in the repository against the file names found no include whose case differs from the file on disk, and the Linux build (case-sensitive) would catch new ones.

## 5. Tests

```sh
cd ~/gw/build/macos-clang
ctest --preset macos-clang                       # or: ctest -j 20
LC_ALL=de_DE.UTF-8 ctest --preset macos-clang    # the whole suite under a comma-decimal locale
```

macOS ships `de_DE.UTF-8`, so the four N-18 locale tests run without extra setup. GUI tests set `QT_QPA_PLATFORM=offscreen` themselves. The macOS build registers 1390 tests (Linux: 1390, Windows: 1395; the same five Windows-only gs_io cases, the MSVC-only `test_gw_no_incremental_guard` and the POSIX-only permission test as on Linux). All pass in both locales; one is a platform skip:

- `gs_expr_special_math_tests: special math: Boost.Math path matches std:: special functions` compares the Boost.Math path with the C++17 `std::` functions and skips (`SKIP`, reported as "Skipped" by ctest) when the standard library has none, which is libc++. The Boost path is the one macOS uses, so the next test case, `... matches reference values`, checks it against reference values on every platform (GW-ADAPT in `tests/imported/gridding/unit/test_special_math_boost.cpp`; values from mpmath 1.4 at 40 digits).

### Numerical differences on arm64

- **VarioWin auto-fit.** `vw_test_auto_fit: reportsGenuineConvergenceNotJustStalledAnisotropic` failed at first: `converged` was false on noiseless data. Apple clang contracts `a*b + c` into fused multiply-adds on arm64 (`-ffp-contract=on`, the default), x86-64 builds without FMA do not. With FMA the Levenberg-Marquardt loop reached a cost of 7e-28 one iteration earlier and then no damped step could lower it any more; the loop ended without classifying the stop (neither converged nor stalled). Without FMA the last accepted step happened to lower the cost by a hair, which is what the old code needed. This was a latent bug in the termination logic, not a tolerance problem, so the code is fixed: when no step can lower the cost and the gradient criterion holds, the fit is converged (GW-ADAPT in all three LM loops of `libs/imported/vw_core/vw_model/src/auto_fit.cpp`). The test is unchanged.
- **GSLIB oracle (`oracle_gslib_live`).** gfortran on arm64 also contracts single-precision expressions into FMAs at `-O2`. The live comparison against the ifx fixtures passes with the documented cross-compiler tolerance (1e-3 of the line maximum, 1e-3 relative on summaries; `tests/oracle/README.md`). Measured largest differences relative to the line maximum, gfortran 16.2 `-O2` arm64: 29 outputs byte-identical; `sgsim_2d_10real` 6.3e-4 (as on Linux), `sisim_median_5real` 3.4e-4, `sisim_full_sk` 2.1e-4, kb2d/kt3d up to 1.9e-4, `ik3d_full_sk` 1.1e-4, `postsim_interval` 1.2e-4, the `sgsim_3d_100real` summary 1.0e-4, `lusim_2d` one unit in the last printed digit on 3 of 504 values. A second build with `-ffp-contract=off` gives 33 byte-identical outputs and the Linux figures (`sgsim_2d_1real` 1.4e-4, `sisim_median_5real` and `ik3d_full_sk` identical), so the extra sisim/ik3d/postsim differences are FMA contraction. They stay well inside the tolerance, and FMA is at least as accurate as separate rounding, so neither the flags nor the tolerance change.
- Everything else (Surfer parity, kriging parity, the Gridding Studio tests) passes unchanged.

## 6. Package (`.tar.gz`)

```sh
cd ~/gw/build/macos-clang
cpack -G TGZ                        # GeostatWorkbench-<version>-Darwin-arm64.tar.gz (27 MB)
~/gw/src/tools/package_smoke.sh     # newest archive in $GW_BUILD_ROOT/macos-clang
```

Layout:

- `GeostatWorkbench.app/Contents/MacOS/`: `GeostatWorkbench`, `gwb`, `gslib/` (the 49 programs and `gslib_build.json`), `schemas/`. The code looks for schemas and GSLIB next to the executable (`QCoreApplication::applicationDirPath()`), so they live in `Contents/MacOS` rather than `Contents/Resources`, with no code change.
- `GeostatWorkbench.app/Contents/Frameworks/`: QtCore, Gui, Widgets, OpenGL, OpenGLWidgets, DBus, Svg and Charts frameworks (without headers).
- `GeostatWorkbench.app/Contents/PlugIns/`: platforms `cocoa` and `offscreen`, styles `macstyle`, imageformats `gif`, `ico`, `jpeg`, `svg`, iconengines `svgicon`; `Contents/Resources/qt.conf`.
- `samples/`, `licenses/`, `THIRD-PARTY-NOTICES.txt`, `README.txt` next to the `.app`.

`packaging/macos_deploy_qt.cmake` deploys Qt at install time instead of `macdeployqt`, because `macdeployqt` copies every non-system library: it would put Homebrew's GDAL and its whole dependency tree into the bundle, including GPL libraries such as poppler. Only Qt moves into the bundle; GDAL, PROJ (and its data), GEOS, libzip, HDF5, GMP/MPFR and the gfortran runtime stay with Homebrew, as the system packages do on Linux. The script copies the plugins, follows the `@rpath/Qt*.framework` references of the executables and plugins to find the frameworks, sets the executables' rpath to `@executable_path/../Frameworks` alone and adds `@loader_path/../../Frameworks` to the plugins. The install step then signs the finished bundle ad hoc (`codesign --force --deep --sign -`, checked with `codesign --verify --deep --strict`): Apple Silicon does not run a binary whose signature `install_name_tool` has invalidated. The bundle has no Developer ID signature and is not notarized; the packaged `README.txt` explains removing the quarantine flag and lists the runtime packages:

```sh
brew install gdal proj geos libzip hdf5 gmp mpfr gcc
```

Licences: `collect_licenses.cmake` has a `macos` platform (Qt frameworks in the bundle, `packaging/THIRD-PARTY-NOTICES.header.macos.txt`). `tools/qt_attributions.py --platform macos` writes `LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS-macos.txt` (cocoa and macstyle plugins, bundled FreeType, system zlib); `licenses_qt_attributions_current` checks it on macOS. macOS Qt uses the system ICU (`libicucore`), so the package has no ICU licence file.

`tools/package_smoke.sh` runs on macOS too (macOS `/bin/bash` 3.2, no `timeout(1)`: it uses perl's `alarm`). It unpacks the archive and runs the packaged programs under `env -i` with `PATH=/usr/bin:/bin` and a temporary `HOME`: `gwb services`, `gwb gslib list`, `gwb gslib run kt3d` on the sample project, `gwb self-test`, `GeostatWorkbench --self-test` offscreen, and the licence files. `--self-test` writes every loaded Mach-O image (`_dyld_get_image_name`) to `GW_SELF_TEST_MODULES`; outside the package only `/usr/lib`, `/System` and `/opt/homebrew` may supply libraries, and never Qt or a library the bundle ships. All seven checks pass.

## 7. Platform notes

- **Process-tree cancel (E19).** The POSIX process-group kill is the same code as on Linux; `test_gw_gslib: orchestrator: cancellation kills the process and records Cancelled` and `test_gw_gslib_live: live: cancelling a long sgsim kills it` pass on macOS.
- **GridStack mmap (E33).** The POSIX `mmap` path in `libs/gw_model/src/file_io.cpp` builds with Apple clang `-Werror` and the GridStack tests pass.
- **`sisim_lm` (E15).** All 49 programs, `sisim_lm` included, build with gfortran 16 on macOS; as on Linux, `sisim_lm` has no oracle case.
- **Sanitizers.** The `asan` preset is Linux-only; it was not run on macOS.
