# Building and testing on Linux

The `linux-gcc` preset builds the Workbench with GCC and the 49 GSLIB programs with GNU Fortran. These steps were run on Ubuntu 24.04 (WSL 2) with GCC 13.3, gfortran 13.3, CMake 3.28 and Ninja 1.11. They give a full build, a ctest run with every test passing, and a `.tar.gz` package. Everything except the apt packages goes under `~/gw`, and none of it needs root.

## 1. System packages (apt)

```sh
sudo apt install build-essential gfortran cmake ninja-build python3 python3-venv \
    libgdal-dev libproj-dev libgeos-dev libcgal-dev libgmp-dev libmpfr-dev libboost-dev \
    libzip-dev libsqlite3-dev libhdf5-dev libnetcdf-dev libpq-dev libtbb-dev zlib1g-dev \
    nlohmann-json3-dev catch2 libeigen3-dev \
    libgl-dev libopengl-dev libegl1 libxkbcommon-dev libxkbcommon-x11-0 libxcb-cursor0 \
    libfontconfig1 libdbus-1-3
sudo apt install zipcmp zipmerge ziptool   # optional, see below
```

Ubuntu 24.04 provides GDAL 3.8.4, PROJ 9.4, GEOS 3.12.1, CGAL 5.6, libzip 1.7.3, nlohmann-json 3.11.3, Catch2 3.4.0. The Windows build uses vcpkg's newer versions (GDAL 3.12, PROJ 9.9, GEOS 3.15, Catch2 3.16). The tests that depend on the version are noted in section 6.

**libzip tools.** Ubuntu's `libzip-dev` ships a CMake package that lists `/usr/bin/zipcmp`, `zipmerge` and `ziptool`, but on Ubuntu 24.04 those are separate packages of the same names (older releases: `libzip-tools`). Without that package, `find_package(libzip CONFIG)` stops configuration with an error. `cmake/gw_dependencies.cmake` detects this case: it skips the CMake package and `gs_io` finds `libzip.so` through `find_library`. Installing the three tool packages makes the normal CMake package path work (CI installs them). Neither way needs a code change.

## 2. Qt 6.8.3 (aqtinstall, in the home directory)

The code needs Qt 6.5 or newer with Qt Charts (`find_package(Qt6 6.5 ... Charts)`). Ubuntu 24.04 has Qt 6.4, which is too old. Install the same Qt as the Windows build, 6.8.3, with aqtinstall:

```sh
mkdir -p ~/gw
python3 -m venv ~/gw/aqtenv
~/gw/aqtenv/bin/pip install aqtinstall
~/gw/aqtenv/bin/aqt install-qt linux desktop 6.8.3 linux_gcc_64 -m qtcharts -O ~/gw/qt
```

This creates `~/gw/qt/6.8.3/gcc_64`, which includes Qt SVG, the SBOMs in `sbom/`, and its own ICU 73.

## 3. Environment

`~/gw/env.sh`:

```sh
export GW_BUILD_ROOT=$HOME/gw/build
export GW_QT_DIR=$HOME/gw/qt/6.8.3/gcc_64
export CMAKE_PREFIX_PATH=$GW_QT_DIR
```

The `linux-gcc` preset builds in `$GW_BUILD_ROOT/linux-gcc` and puts `$env{GW_QT_DIR}` in `CMAKE_PREFIX_PATH`.

## 4. Configure, build

```sh
git clone <repo> ~/gw/src && cd ~/gw/src
source ~/gw/env.sh
cmake --preset linux-gcc
cmake --build --preset linux-gcc          # or: ninja -C ~/gw/build/linux-gcc -j$(nproc)
cmake --preset linux-gcc                  # once more, after the first build (see below)
```

- **GSLIB.** `third_party/gslib` is built as an ExternalProject with gfortran (`-O2`). It creates `bin/gslib/<program>` with no `.exe` suffix, plus `gslib_build.json`, which records the compiler.
- **Reconfigure after the first build.** On the first configure the GSLIB bin directory does not exist yet, so the WinGslib live tests register as skipped. Running the configure step again after the build registers them for real.
- **Rebuilding GSLIB after a Fortran edit.** The ExternalProject does not track source changes. Delete its build stamp and rebuild:
  `rm ~/gw/build/linux-gcc/gslib_fortran-prefix/src/gslib_fortran-stamp/gslib_fortran-build && ninja -C ~/gw/build/linux-gcc gslib_fortran`.
- **Warnings.** GCC 13 reports `-Wmaybe-uninitialized` false positives in `std::optional`/`std::variant` code at `-O2`. `cmake/gw_helpers.cmake` keeps that warning on but stops it failing the build (`-Wno-error=maybe-uninitialized`). It also turns off `-Wmissing-field-initializers`, because designated initialisers that leave members at their defaults are intended.

## 5. Tests

```sh
cd ~/gw/build/linux-gcc
ctest -j$(nproc)
```

GUI tests set `QT_QPA_PLATFORM=offscreen` themselves, so no display is needed. The four tests that check behaviour under a comma-decimal locale (review finding N-18) skip when no such locale is installed. You can generate one without root:

```sh
mkdir -p ~/gw/locale && localedef -i de_DE -f UTF-8 ~/gw/locale/de_DE.UTF-8
LOCPATH=~/gw/locale ctest -j$(nproc)                       # C locale; the N-18 tests switch LC_NUMERIC
LOCPATH=~/gw/locale LC_ALL=de_DE.UTF-8 ctest -j$(nproc)    # the whole suite under de_DE
```

(`sudo locale-gen de_DE.UTF-8` works too.) At tag `m11.1` the Linux build registers 1389 tests (Windows: 1394), all passing in both locales. Five gs_io test cases exist only on Windows because they test Windows file locking and sharing (a file open or locked in another program, read-only destinations), `test_gw_no_incremental_guard` exists only with an MSVC 14.5x linker (D50), and one test exists only on POSIX (a replaced file keeps its permission bits).

## 6. Platform and version differences in the tests

- **GSLIB oracle (`oracle_gslib_live`).** The fixtures in `tests/oracle/v1` were made with ifx. When `gslib_build.json` names another compiler, `tools/generate_gslib_oracle.py live` compares with cross-compiler tolerances: 1e-3 of the line maximum, and a relative 1e-3 on summaries. `tests/oracle/README.md` lists the measured gfortran differences; the largest is `sgsim_2d_10real`, at 6.3e-4.
- **PROJ < 9.7.** Before PROJ 9.7, the authalic latitude used by Lambert Azimuthal Equal Area is a truncated series, which shows up as differences of up to about 3e-4 m. T-017 uses a 1e-3 m tolerance for LAEA when PROJ is older than 9.7.
- **Surfer parity.** GCC and MSVC round the kriging solve differently. The comparison allows 1e-12 of the largest estimate, and for the standard deviation it also accepts a variance within 1e-12 of the largest variance.
- **USGS DEM.** GDAL's USGSDEM driver snaps the extent to the spacing lattice, so it misreads Workbench-written DEMs whose origin is off that lattice. GDAL 3.8 returns an extra row; GDAL 3.12 returns nodata. `gs_io` now reads its own DEMs with its native reader (GW-ADAPT).
- **Qt attributions.** The Linux package ships different Qt plugins: xcb instead of windows, plus the system FreeType and zlib. `tools/qt_attributions.py --platform linux` writes `LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS-linux.txt`. The `licenses_qt_attributions_current` test checks the file for the platform it runs on.

## 7. Sanitizers

```sh
cmake --preset asan -DGW_GSLIB_BIN_DIR=$HOME/gw/build/linux-gcc/gslib/bin && ninja -C ~/gw/build/asan -j$(nproc)
cd ~/gw/build/asan && ASAN_OPTIONS=detect_leaks=0 LOCPATH=~/gw/locale ctest -j32 --timeout 1500
```

The `asan` preset is a Debug build with `-fsanitize=address,undefined` that does not build GSLIB itself. `GW_GSLIB_BIN_DIR` points it at the gfortran programs of the `linux-gcc` build, so that the live GSLIB tests run too. ASan and UBSan report no findings across all 1326 tests. The only failures are the two timing benchmarks, T-011 (Grid Math on 10M cells in under 200 ms) and T-019 (1M-point reprojection in under 100 ms), which an instrumented Debug build cannot meet.

## 8. Package (`.tar.gz`)

```sh
cd ~/gw/build/linux-gcc
cpack -G TGZ                       # GeostatWorkbench-<version>-Linux-x86_64.tar.gz
~/gw/src/tools/package_smoke.sh    # newest archive in $GW_BUILD_ROOT/linux-gcc
```

Layout:

- `bin/GeostatWorkbench`, `bin/gwb`, `bin/gslib/`, `bin/schemas/`, `bin/qt.conf`
- `lib/`: the Qt libraries and Qt's ICU 73
- `plugins/`: platforms `xcb` and `offscreen`, the xcb GL integrations, EGL device integrations, input contexts, image formats and icon engines
- `samples/`, `licenses/`, `THIRD-PARTY-NOTICES.txt`, `README.txt`

The executables have `RUNPATH=$ORIGIN/../lib`. Qt's `qt_deploy_runtime_dependencies` collects the Qt libraries and plugins, and GDAL, PROJ, GEOS, GMP, libzip, HDF5, libgfortran and the X11/GL libraries come from the system. The packaged `README.txt` lists the runtime packages for Ubuntu 24.04:

```sh
sudo apt install libgdal34t64 libproj25 proj-data libgeos-c1t64 libgmp10 libzip4t64 libsqlite3-0 \
    libhdf5-103-1t64 libgfortran5 libgl1 libopengl0 libxkbcommon-x11-0 libxcb-cursor0 \
    libxcb-icccm4 libxcb-keysyms1 libxcb-shape0
```

`tools/package_smoke.sh` is the Linux counterpart of `tools/package_smoke.ps1`. It unpacks the archive and runs the packaged programs under `env -i`, with `PATH=/usr/bin:/bin` and a temporary `HOME`. The checks:

- `gwb services`, `gwb gslib list`, `gwb gslib run kt3d` on the sample project, and `gwb self-test`.
- `GeostatWorkbench --self-test` running offscreen. Every shared object it loads (`GW_SELF_TEST_MODULES`, gathered through `dl_iterate_phdr`) must come from the package or from the system library directories. Qt libraries, and any library the package ships in `lib/`, must come from the package.
- The licence texts, and the Qt attributions for the shipped Qt version.

The script's exit code is the number of failed checks.
