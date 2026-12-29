"""Export stored Surfer grids of non-kriging cases (and the V-F3 sector case) as parity fixtures.

    "C:\\Program Files\\Python312\\python.exe" tools/validation/export_method_fixtures.py ^
        --results C:\\gridding\\surfer-compare\\results --results C:\\gw\\build\\wsv\\surfer-runs ^
        --results C:\\gw\\build\\gs-diffs\\surfer-runs ^
        --cases C:\\gridding\\surfer-compare\\cases\\smoke_other_methods.json ^
        --cases tools\\validation\\surfer_cases\\w4_other.json --cases tools\\validation\\surfer_cases\\w4_search.json ^
        --cases tools\\validation\\surfer_cases\\gsdiff.json ^
        --out tests\\parity\\surfer\\data_methods

Reads stored Surfer grids only; never starts Surfer. A fixture holds the case (method, grid,
params, data points) and Surfer's value grid (row 0 = ymin, x fastest; NaN = blank as null).
Expectations live in tests/parity/surfer/test_parity_surfer_methods.cpp.
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import sys

import numpy as np

HARNESS = r"C:\gridding\surfer-compare"
sys.path.insert(0, HARNESS)
from harness import spec  # noqa: E402
from harness.grd import read_grd  # noqa: E402

DEFAULT_ONLY = [
    "smoke_rbf_mq", "smoke_natural_neighbor",
    "w4_mc_diablo11_conv", "w4_mc_diablo_cover_conv", "w4_search_diablo11_oct_M",
    "gsd_rbf_imq_diablo11", "gsd_rbf_multilog_diablo11", "gsd_rbf_natcubic_diablo11", "gsd_rbf_tps_diablo11",
    "gsd_rbf_mq_aniso_diablo11", "gsd_rbf_mq_default_diablo11", "gsd_rbf_mq_default_lat12",
    "gsd_rbf_mq_default_lat12_wide", "gsd_nn_diablo_fine", "gsd_nn_lat12_fine",
    "gsd_mc_lat12_onnode",
    "gsd_nn_lat12_rect", "gsd_nn_diablo_rect", "gsd_rbf_mq_default_aniso_diablo11",
]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", action="append", required=True)
    ap.add_argument("--cases", action="append", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", nargs="*", default=DEFAULT_ONLY)
    a = ap.parse_args()
    cases = {}
    for pattern in a.cases:
        for f in glob.glob(pattern):
            for c in spec.load_cases(f):
                cases[c["name"]] = c
    os.makedirs(a.out, exist_ok=True)
    for name in a.only:
        if name not in cases:
            print(f"skip {name}: no case spec")
            continue
        grd = next((os.path.join(r, name, "surfer.grd") for r in a.results
                    if os.path.isfile(os.path.join(r, name, "surfer.grd"))), None)
        if grd is None:
            print(f"skip {name}: no stored Surfer grid")
            continue
        c = cases[name]
        pts = spec.read_xyz(c["dataset"])
        S = read_grd(grd).z
        fx = {"name": name, "method": c["method"],
              "source": "Surfer 30.01.218 via C:/gridding/surfer-compare harness (" +
                        os.path.basename(os.path.dirname(os.path.dirname(grd))) + ")",
              "grid": c["grid"], "params": c["params"], "points": pts.tolist(),
              "z_range": float(pts[:, 2].max() - pts[:, 2].min()),
              "surfer": {"estimate": [None if not np.isfinite(v) else float(v) for v in S.ravel()]}}
        with open(os.path.join(a.out, name + ".json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(fx, f, separators=(",", ":"))
            f.write("\n")
        print(f"wrote {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
