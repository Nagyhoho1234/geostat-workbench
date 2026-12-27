# Geostatistics Workbench

A geostatistics application that combines four sources:

- **Gridding Studio:** 2D gridding and kriging, validated against Surfer.
- **VarioWin:** variography, declustering and transforms.
- **WinGslib:** schema-driven GSLIB program forms and charts.
- **gslib-reborn:** the GSLIB Fortran programs, built with Intel ifx and run as separate executables.

All four share one session model, so models, data, weights, transforms and grids pass between them without being entered again.

The plan and the decisions behind it are in `docs/` (to be added). Each imported file is listed in `PROVENANCE.json` with its source repository, commit and hash; `tools/check_provenance.py` verifies those records.

## Build (Windows, MSVC)

Requirements:
- Visual Studio 2026 (MSVC)
- Qt 6.8.3 `msvc2022_64` with Qt Charts
- vcpkg (manifest mode)
- Intel ifx 2025.3, for the GSLIB executables only

The presets and the GSLIB build are added during wave 0.
