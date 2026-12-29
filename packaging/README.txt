Geostatistics Workbench
=======================

bin/GeostatWorkbench.exe   the desktop application
bin/gwb.exe                the command line ("gwb services", "gwb gslib list",
                           "gwb gslib run <program> --project <dir.gwproj>",
                           "gwb self-test")
bin/gslib/                 the bundled GSLIB programs (used unless another
                           directory is set in the GSLIB Toolbox settings or
                           in the GW_GSLIB_BIN_DIR environment variable)
bin/schemas/               GSLIB and native operation schemas
share/proj, share/gdal     PROJ and GDAL data files
samples/                   sample data and a ready project (see samples/README.txt)
licenses/                  licence texts of every component:
                           licenses/Qt/  LGPL-3.0 and GPL-3.0 texts, the Qt
                                         third-party attributions and SBOMs
                           licenses/CGAL/  GPL-3.0 / LGPL-3.0 texts
                           licenses/fast_float/  MIT / Apache-2.0 / BSL-1.0
                           licenses/GSLIB/, licenses/vcpkg/<port>/
THIRD-PARTY-NOTICES.txt    the list of third-party components in this package,
                           including the parts used under the GPL-3.0
                           (Qt Charts, CGAL triangulation) and where their
                           source code is available

Try it:
  copy samples\cluster-kt3d.gwproj to a writable folder, then
  bin\gwb.exe gslib run kt3d --project <that folder>\cluster-kt3d.gwproj
or open the folder from the application (File > Open). A packed .gwpz
copy opens with File > Open Packed Project (.gwpz).

Check the installation (no window is shown):
  bin\GeostatWorkbench.exe --self-test     (prints one line, exit code 0 = OK)
  bin\gwb.exe self-test
