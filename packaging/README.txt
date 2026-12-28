Geostatistics Workbench
=======================

bin/GeostatWorkbench.exe   the desktop application
bin/gwb.exe                the command line ("gwb services", "gwb gslib list",
                           "gwb gslib run <program> --project <dir.gwproj>")
bin/gslib/                 the bundled GSLIB programs (used unless another
                           directory is set in the GSLIB Toolbox settings or
                           in the GW_GSLIB_BIN_DIR environment variable)
bin/schemas/               GSLIB and native operation schemas
share/proj, share/gdal     PROJ and GDAL data files
samples/                   sample data and a ready project (see samples/README.txt)
licenses/                  licence texts of every component;
THIRD-PARTY-NOTICES.txt    the list of third-party components in this package

Try it:
  copy samples\cluster-kt3d.gwproj to a writable folder, then
  bin\gwb.exe gslib run kt3d --project <that folder>\cluster-kt3d.gwproj
or open the folder from the application (File > Open).
