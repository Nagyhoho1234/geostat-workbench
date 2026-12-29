Geostatistics Workbench (macOS, Apple Silicon)
==============================================

GeostatWorkbench.app       the desktop application (unsigned, see below)
GeostatWorkbench.app/Contents/MacOS/gwb
                           the command line ("gwb services", "gwb gslib list",
                           "gwb gslib run <program> --project <dir.gwproj>",
                           "gwb self-test")
GeostatWorkbench.app/Contents/MacOS/gslib/
                           the bundled GSLIB programs (used unless another
                           directory is set in the GSLIB Toolbox settings or
                           in the GW_GSLIB_BIN_DIR environment variable)
GeostatWorkbench.app/Contents/MacOS/schemas/
                           GSLIB and native operation schemas
GeostatWorkbench.app/Contents/Frameworks, PlugIns
                           the Qt frameworks and plugins the applications use
samples/                   sample data and a ready project (see samples/README.txt)
licenses/                  licence texts of every component:
                           licenses/Qt/  LGPL-3.0 and GPL-3.0 texts, the Qt
                                         third-party attributions and SBOMs
                           licenses/CGAL/  GPL-3.0 / LGPL-3.0 texts
                           licenses/fast_float/  MIT / Apache-2.0 / BSL-1.0
                           licenses/GSLIB/
THIRD-PARTY-NOTICES.txt    the list of third-party components in this package,
                           including the parts used under the GPL-3.0
                           (Qt Charts, CGAL triangulation) and where their
                           source code is available

Requirements: Apple Silicon, macOS 13.3 or newer (the minimum the binaries
are built for; Homebrew may require a newer macOS), and Homebrew
(https://brew.sh) in /opt/homebrew with these packages (the package does not ship them):
  brew install gdal proj geos libzip hdf5 gmp mpfr gcc
(gcc provides the GNU Fortran runtime that the GSLIB programs load.)

The application is not signed with a Developer ID or notarized. After
unpacking a downloaded archive, remove the quarantine flag once:
  xattr -dr com.apple.quarantine GeostatWorkbench.app
or open it with Control-click > Open.

Try it:
  cp -r samples/cluster-kt3d.gwproj ~/cluster-kt3d.gwproj
  GeostatWorkbench.app/Contents/MacOS/gwb gslib run kt3d --project ~/cluster-kt3d.gwproj
or open the folder from the application (File > Open). A packed .gwpz
copy opens with File > Open Packed Project (.gwpz).

Check the installation (no window is shown):
  QT_QPA_PLATFORM=offscreen GeostatWorkbench.app/Contents/MacOS/GeostatWorkbench --self-test
                                                       (one line, exit code 0 = OK)
  GeostatWorkbench.app/Contents/MacOS/gwb self-test
