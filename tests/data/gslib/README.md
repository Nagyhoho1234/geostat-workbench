# Oracle inputs (`tests/data/gslib`)

Small synthetic inputs for the GSLIB oracle cases (`tests/oracle`). They are written by `python tools/generate_gslib_oracle.py make-inputs` (fixed seed) and committed; change them only together with a fixture regeneration. Owned by WS2. The GSLIB sample data the cases also use (`cluster.dat`, `true.dat`) are read in place from `third_party/gslib/data/`.

| File | Content |
|---|---|
| `pts3d.dat` | 360 samples along 18 drillholes (14 vertical, 4 inclined at 60°) in 100 × 100 × 40. Value = a periodic field rotated to azimuth 30 / dip 20 plus Gaussian noise (sd 0.4). Columns X, Y, Z, value, hole |
| `grid3d.dat` | The same field without noise on a 20 × 20 × 5 grid (xmn 2.5, xsiz 5; ymn 2.5, ysiz 5; zmn 2, zsiz 4), GSLIB order |
| `dipcheck.dat` | 480 points on a sheared lattice, constant along (0, cos 30°, +sin 30°) with z up and varying across it: settles the `gamv` dip sign |
| `gauss.dat` | 300 sorted standard normal values plus ±3.0 and ±3.5, for the `backtr` tail cases |
| `ked2d.dat` | 80 points in 50 × 50 (services M10, own random stream): value = 3 + 0.8 drift + a smooth residual + noise (sd 0.3); columns X, Y, value, drift, mean (= 3 + 0.8 drift) |
| `drift2d.dat` | The drift and the local mean on the 25 × 25 grid of 2.0 from 1.0 (the kt3d `extfl` of the `kt3d_2d_ked*` / `kt3d_2d_lvm` cases), GSLIB order |
