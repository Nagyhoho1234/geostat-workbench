# Building and testing on Windows

The tested Windows toolchain is MSVC (Visual Studio 2026) for C++ and Intel ifx 2025.3 for the GSLIB programs. At tag `m11.1` the `msvc-local` tree builds the GUI, `gwb` and 1394 CTest tests, all passing. Linux: [linux.md](linux.md).

## Requirements

- Visual Studio 2026 (MSVC, `cl.exe`), CMake ≥ 3.28, Ninja
- Qt 6.8.3 `msvc2022_64` with Qt Charts
- vcpkg (manifest mode; `vcpkg.json` lists the libraries)
- Intel ifx 2025.3, only if you build the GSLIB executables yourself (Fortran compiler only, Visual Studio integration off; see [../decisions.md](../decisions.md#ifx-installation))

The presets read four environment variables:

| Variable | Meaning | Example |
|---|---|---|
| `VCPKG_ROOT` | vcpkg checkout | `C:\gw\vcpkg` |
| `GW_VCPKG_INSTALLED` | vcpkg installed tree | `C:\gw\vcpkg_installed` |
| `GW_QT_DIR` | Qt prefix | `C:\Qt\6.8.3\msvc2022_64` |
| `GW_BUILD_ROOT` | parent of the build directories | `C:\gw\build` |

## Build

From a `cmd` prompt:

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set VCPKG_ROOT=C:\gw\vcpkg
set GW_VCPKG_INSTALLED=C:\gw\vcpkg_installed
set GW_QT_DIR=C:\Qt\6.8.3\msvc2022_64
set GW_BUILD_ROOT=C:\gw\build
cmake --preset msvc-release -DGW_GSLIB_BIN_DIR=C:/path/to/gslib/bin
cmake --build --preset msvc-release
ctest --preset msvc-release
```

- `msvc-release` installs the vcpkg dependencies from the manifest (a cold GDAL/CGAL build takes a long time). `msvc-local` uses an existing installed tree and skips the manifest install. `msvc-debug` is a Debug build.
- `GW_GSLIB_BIN_DIR` points at prebuilt GSLIB executables. Without it, `GW_BUILD_GSLIB=AUTO` builds them from `third_party/gslib` when a Fortran compiler is found; `GW_BUILD_GSLIB=OFF` skips GSLIB. Building GSLIB on its own: [../../third_party/gslib/README.md](../../third_party/gslib/README.md).
- The outputs are in `%GW_BUILD_ROOT%\<preset>\bin`: `GeostatWorkbench.exe` (GUI) and `gwb.exe` (CLI). Qt's `bin` directory must be on `PATH` to run them; the tests find the Qt and vcpkg DLLs themselves ([testing.md](testing.md)).
- Executables and DLLs link with `/INCREMENTAL:NO` (D50). `link.exe` 14.52 has an incremental-link bug that reports LNK1235 on a valid library; with a 14.5x linker, configure stops if incremental linking is requested anywhere. Details and the reproduction: [testing.md](testing.md#msvc-no-incremental-linking), `tools/repro/lnk1235/`.

## Package

`cpack` in the build tree writes a ZIP (`GeostatWorkbench-0.1.0-win64.zip`) with the executables, the Qt, GDAL, PROJ and HDF5 DLLs, the MSVC runtime, the bundled GSLIB programs, the schemas, a sample project, `THIRD-PARTY-NOTICES.txt` and `licenses/`. `tools/package_smoke.ps1` checks an unpacked package on a clean `PATH`. No installer is built yet: the installer tool is chosen at release (E-P-4).
