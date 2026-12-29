# tools/validation

Wave-4 validation (docs/validation/report.md): Workbench vs Gridding Studio vs Surfer vs GSLIB kt3d.
The scripts and commands below use the maintainer's local layout: the Surfer harness in `C:\gridding\surfer-compare` (not published; it drives a licensed Surfer) and build trees under `C:\gw\build`. Adjust the paths, or the `HARNESS` constants in the scripts, to your own layout.
Windows Python with numpy and pywin32: `C:\Program Files\Python312\python.exe` (below: `py312`).

| File | What |
|---|---|
| `surfer_cases/*.json` | new harness case specs (anisotropy, search, drift / model types, minimum curvature) |
| `run_surfer_locked.py` | runs `C:\gridding\surfer-compare\surfer_compare.py` under the single-Surfer lock (`surfer.lock`; aborts if a lock exists while Surfer.exe runs; closes leftovers) |
| `three_way.py` | compares stored Surfer / Gridding Studio grids with the Workbench (`gw_surfer_driver`) and kt3d; writes `docs/validation/three_way.{json,md}` and the parity fixtures |
| `hypotheses.py` | numpy checks for findings V-F3 (sector ties), V-F4 (RBF constant) and the block-kriging hypotheses, including V-F8 (Surfer's 25/384 corner weight) |
| `sector_ties.py` | V-F3: candidate tie rules for Surfer's 8-sector search against the stored Surfer grid (none reproduces it; D48) |
| `export_method_fixtures.py` | writes `tests/parity/surfer/data_methods` (RBF, natural neighbour, minimum curvature, the V-F3 case) from stored Surfer grids |

```text
# 1. Surfer (only when new cases are added; one instance, lock handled by the script)
py312 tools/validation/run_surfer_locked.py --out C:\gw\build\wsv\surfer-runs tools/validation/surfer_cases/w4_aniso.json tools/validation/surfer_cases/w4_search.json
py312 tools/validation/run_surfer_locked.py --out C:\gw\build\wsv\surfer-runs tools/validation/surfer_cases/w4_other.json
py312 tools/validation/run_surfer_locked.py --out C:\gw\build\dec-bk\surfer-runs tools/validation/surfer_cases/dec_block.json

# 2. Workbench driver (built with the tree): <build>/bin/gw_surfer_driver.exe
# 3. comparison + fixtures
py312 tools/validation/three_way.py --driver C:\gw\build\wsv\msvc-local\bin\gw_surfer_driver.exe ^
  --kt3d C:\gw\build\i1-gslib\bin\kt3d.exe ^
  --results C:\gridding\surfer-compare\results --results C:\gw\build\wsv\surfer-runs ^
  --results C:\gw\build\dec-bk\surfer-runs ^
  --cases C:\gridding\surfer-compare\cases\*.json tools\validation\surfer_cases\*.json ^
  --json docs/validation/three_way.json --md docs/validation/three_way.md ^
  --export-fixtures tests/parity/surfer/data
# 4. hypotheses
py312 tools/validation/hypotheses.py
# 5. E-V-7 round (D48): Surfer runs, then the method fixtures and the sector-tie check
py312 tools/validation/run_surfer_locked.py --out C:\gw\build\gs-diffs\surfer-runs tools/validation/surfer_cases/gsdiff.json --extra --skip-ours
py312 tools/validation/export_method_fixtures.py --results C:\gridding\surfer-compare\results --results C:\gw\build\wsv\surfer-runs ^
  --results C:\gw\build\gs-diffs\surfer-runs --cases C:\gridding\surfer-compare\cases\smoke_other_methods.json ^
  --cases tools\validation\surfer_cases\w4_other.json --cases tools\validation\surfer_cases\w4_search.json ^
  --cases tools\validation\surfer_cases\gsdiff.json --out tests\parity\surfer\data_methods
py312 tools/validation/sector_ties.py
```

The Surfer results of step 1 are not committed (they live in the harness folder / build tree);
the parity fixtures carry everything the test needs.

`tests/parity/surfer/data/C_block_syn_dquad_surfer.json` and `C_block_syn_dlin_surfer.json` (block
kriging with quadratic / linear drift, finding V-F8) were exported by `three_way.py
--export-fixtures` from the surfer-compare phase C cases of the same names
(`C:\gridding\surfer-compare\cases\phaseC_sweeps.json`, dataset path made absolute). Their
`gridding_studio` / `gs_tolerance` entries were removed: the stored Gridding Studio grid of these
cases was made with its Surfer block rule, not the default the regression oracle runs.
