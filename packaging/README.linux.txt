Geostatistics Workbench (Linux)
===============================

bin/GeostatWorkbench       the desktop application
bin/gwb                    the command line ("gwb services", "gwb gslib list",
                           "gwb gslib run <program> --project <dir.gwproj>",
                           "gwb self-test")
bin/gslib/                 the bundled GSLIB programs (used unless another
                           directory is set in the GSLIB Toolbox settings or
                           in the GW_GSLIB_BIN_DIR environment variable)
bin/schemas/               GSLIB and native operation schemas
lib/, plugins/             the Qt libraries and plugins the applications use
samples/                   sample data and a ready project (see samples/README.txt)
licenses/                  licence texts of every component:
                           licenses/Qt/  LGPL-3.0 and GPL-3.0 texts, the Qt
                                         third-party attributions and SBOMs
                           licenses/CGAL/  GPL-3.0 / LGPL-3.0 texts
                           licenses/fast_float/  MIT / Apache-2.0 / BSL-1.0
                           licenses/GSLIB/, licenses/ICU/
THIRD-PARTY-NOTICES.txt    the list of third-party components in this package,
                           including the parts used under the GPL-3.0
                           (Qt Charts, CGAL triangulation) and where their
                           source code is available

Requirements (Ubuntu 24.04 package names; the package does not ship them):
  sudo apt install libgdal34t64 libproj25 proj-data libgeos-c1t64 libgmp10 \
                   libzip4t64 libsqlite3-0 libhdf5-103-1t64 libgfortran5 \
                   libgl1 libopengl0 libxkbcommon-x11-0 libxcb-cursor0 \
                   libxcb-icccm4 libxcb-keysyms1 libxcb-shape0

Try it:
  cp -r samples/cluster-kt3d.gwproj ~/cluster-kt3d.gwproj
  bin/gwb gslib run kt3d --project ~/cluster-kt3d.gwproj
or open the folder from the application (File > Open). A packed .gwpz
copy opens with File > Open Packed Project (.gwpz).

Check the installation (no window is shown):
  QT_QPA_PLATFORM=offscreen bin/GeostatWorkbench --self-test   (one line, exit code 0 = OK)
  bin/gwb self-test
