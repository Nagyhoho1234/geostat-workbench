"""Three-way (four-way) comparison: Workbench vs Gridding Studio vs Surfer (vs GSLIB kt3d).

    "C:\\Program Files\\Python312\\python.exe" tools/validation/three_way.py \
        --driver C:\\gw\\build\\wsv\\msvc-local\\bin\\gw_surfer_driver.exe \
        --kt3d C:\\gw\\build\\i1-gslib\\bin\\kt3d.exe \
        --results C:\\gridding\\surfer-compare\\results --results C:\\gw\\build\\wsv\\surfer-runs \
        --cases C:\\gridding\\surfer-compare\\cases\\*.json tools\\validation\\surfer_cases\\*.json \
        --json docs/validation/three_way.json --md docs/validation/three_way.md \
        --export-fixtures tests/parity/surfer/data

Inputs per case (spec format of C:\\gridding\\surfer-compare, README "Case spec"):
  Surfer           results/<case>/surfer.grd, surfer_sd.grd (stored harness outputs; this
                   script never starts Surfer — run_surfer_locked.py does, through the harness)
  Gridding Studio  results/<case>/ours.grd (gridding-cli) or ours_lib.grd (gs_krige), ours_sd.grd
  Workbench        gw_surfer_driver: gs.kriging2d and native.krige3d (default options, i.e. the
                   Surfer std-dev convention), gs.rbf / gs.mincurv / gs.natneigh for the
                   other methods (copied gs_gridding)
  GSLIB kt3d       kriging cases kt3d can express: no error nugget (an error nugget only
                   changes on-data nodes, so E cases are compared off the data with
                   c0 = e + m), types sph/exp/gau/power, no drift or linear drift, sectors 1.
Needs numpy; imports the harness modules (spec, grd, compare) from --harness.
"""
from __future__ import annotations

import argparse
import glob
import json
import math
import os
import subprocess
import sys
import tempfile

import numpy as np

HARNESS_DEFAULT = r"C:\gridding\surfer-compare"


# ---------------------------------------------------------------------------------------------
def load_harness(path: str):
    sys.path.insert(0, path)
    from harness import compare as cmp  # noqa: E402
    from harness import grd, spec  # noqa: E402
    return spec, grd, cmp


def stats(a: np.ndarray, b: np.ndarray, mask: np.ndarray | None = None) -> dict:
    """a - b over nodes finite in both (optionally restricted by mask)."""
    fa, fb = np.isfinite(a), np.isfinite(b)
    both = fa & fb
    if mask is not None:
        both &= mask
    d = (a - b)[both]
    out = {"n": int(both.sum()), "mask_mismatch": int(((fa ^ fb) if mask is None else ((fa ^ fb) & mask)).sum())}
    if d.size:
        out.update(max_abs=float(np.abs(d).max()), mean_abs=float(np.abs(d).mean()))
    else:
        out.update(max_abs=None, mean_abs=None)
    return out


def run_driver(driver: str, req: dict, tmp: str) -> dict:
    rq = os.path.join(tmp, "req.json")
    rs = os.path.join(tmp, "resp.json")
    with open(rq, "w", encoding="utf-8") as f:
        json.dump(req, f)
    if os.path.exists(rs):
        os.remove(rs)
    r = subprocess.run([driver, rq, rs], capture_output=True, text=True, stdin=subprocess.DEVNULL)
    if r.returncode != 0:
        return {"error": (r.stderr or r.stdout).strip()}
    with open(rs, encoding="utf-8") as f:
        return json.load(f)


def as_grid(values, rows: int, cols: int) -> np.ndarray:
    return np.array([np.nan if v is None else v for v in values], dtype=float).reshape(rows, cols)


# ---------------------------------------------------------------------------------------------
KT3D_TYPES = {"spherical": 1, "exponential": 2, "gaussian": 3, "power": 4, "linear": 4}


def kt3d_applicable(case: dict) -> tuple[bool, str]:
    p = case["params"]
    if case["method"] != "kriging":
        return False, "not kriging"
    for c in p.get("variogram", []):
        if c["type"] not in KT3D_TYPES:
            return False, f"kt3d has no {c['type']} model"
    if p.get("drift", "none") not in ("none", "linear"):
        return False, "quadratic drift: kt3d's xx/yy/xy terms, not compared"
    s = p.get("search", {"enable": False})
    if s.get("enable") and s.get("sectors", 1) != 1:
        return False, "sector search: kt3d octants differ from Surfer sectors"
    return True, ""


def run_kt3d(kt3d: str, case: dict, pts: np.ndarray, tmp: str) -> np.ndarray | dict:
    """Point/block kriging of the case with kt3d; returns (rows, cols, 2) [estimate, variance]."""
    p, g = case["params"], case["grid"]
    cols, rows = g["cols"], g["rows"]
    dx = (g["xmax"] - g["xmin"]) / (cols - 1)
    dy = (g["ymax"] - g["ymin"]) / (rows - 1)
    x0, y0 = g["xmin"], g["ymin"]   # origin shift (kt3d reads single precision)
    with open(os.path.join(tmp, "data.dat"), "w", encoding="ascii") as f:
        f.write("case\n3\nx\ny\nz\n")
        for x, y, z in pts:
            f.write(f"{float(x - x0)!r} {float(y - y0)!r} {float(z)!r}\n")
    n = len(pts)
    s = p.get("search", {"enable": False})
    if s.get("enable"):
        r1, r2 = float(s.get("radius1", 1e10)), float(s.get("radius2", s.get("radius1", 1e10)))
        sang = 90.0 - float(s.get("angle", 0.0))
        ndmin, ndmax = int(s.get("min_data", 1)), int(s.get("max_data", n))
    else:
        # global search; a finite radius because kt3d rescales the drift terms by the
        # search radius (resc = 1 / (4 radius^2)): 1e10 makes the KT system singular
        diag = math.hypot(np.ptp(pts[:, 0]), np.ptp(pts[:, 1])) + math.hypot(g["xmax"] - g["xmin"],
                                                                            g["ymax"] - g["ymin"])
        r1 = r2 = 10.0 * diag
        sang = 0.0
        ndmin, ndmax = 1, n
    rmaj, rmin = max(r1, r2), min(r1, r2)
    if r2 > r1:
        sang += 90.0
    nug = float(p.get("nugget_error", 0.0)) + float(p.get("nugget_micro", 0.0))
    ndis = 3 if p.get("krig_type", "point") == "block" else 1
    ktype = 1
    drift = "0 0 0 0 0 0 0 0 0"
    if p.get("drift", "none") == "linear":
        drift = "1 1 0 0 0 0 0 0 0"
    lines = []
    for c in p["variogram"]:
        it = KT3D_TYPES[c["type"]]
        ratio = float(c.get("aniso_ratio", 1.0))
        az = 90.0 - float(c.get("aniso_angle", 0.0))
        A = float(c.get("length", 1.0))
        if c["type"] == "spherical":
            a, cc = A, float(c["scale"])
        elif c["type"] == "exponential":
            a, cc = 3.0 * A, float(c["scale"])
        elif c["type"] == "gaussian":
            a, cc = math.sqrt(3.0) * A, float(c["scale"])
        elif c["type"] == "linear":
            slope = float(c["slope"]) if "slope" in c else float(c["scale"]) / A
            a, cc = 1.0, slope
        else:   # power: C (h/A)^p  ->  GSLIB c h^a with c = C / A^p
            pw = float(c.get("power", 1.5))
            a, cc = pw, float(c["scale"]) / A ** pw
        if it == 4:
            if ratio != 1.0:
                return {"error": "anisotropic power model not mapped"}
            lines.append(f"{it} {cc!r} 0 0 0\n {a!r} {a!r} {a!r}")
        else:
            lines.append(f"{it} {cc!r} {az!r} 0 0\n {a!r} {a / ratio!r} {a!r}")
    par = f"""Parameters for KT3D
START OF PARAMETERS:
data.dat
1 2 0 3 0
-1.0e21 1.0e21
0
nojack.dat
1 2 0 3 0
0
kt3d.dbg
kt3d.out
{cols} 0.0 {dx!r}
{rows} 0.0 {dy!r}
1 0.0 1.0
{ndis} {ndis} 1
{ndmin} {ndmax}
0
{rmaj!r} {rmin!r} {rmaj!r}
{sang!r} 0.0 0.0
{ktype} 0.0
{drift}
0
nodrift.dat
4
{len(lines)} {nug!r}
""" + "\n".join(lines) + "\n"
    with open(os.path.join(tmp, "kt3d.par"), "w", encoding="ascii") as f:
        f.write(par)
    out = os.path.join(tmp, "kt3d.out")
    if os.path.exists(out):
        os.remove(out)
    r = subprocess.run([kt3d], input="kt3d.par\n", cwd=tmp, capture_output=True, text=True)
    if not os.path.exists(out):
        return {"error": f"kt3d failed: {r.stdout[-300:]} {r.stderr[-300:]}"}
    with open(out, encoding="ascii") as f:
        L = f.read().splitlines()
    nv = int(L[1].split()[0])
    vals = np.array([[float(t) for t in ln.split()] for ln in L[2 + nv:] if ln.strip()])
    vals[vals <= -998.0] = np.nan
    return vals.reshape(rows, cols, 2)


# ---------------------------------------------------------------------------------------------
def find_results(name: str, roots: list[str]) -> str | None:
    hit = None
    for r in roots:   # later roots win
        d = os.path.join(r, name)
        if os.path.exists(os.path.join(d, "surfer.grd")):
            hit = d
    return hit


def classify(case: dict) -> str:
    n = case["name"]
    p = case["params"]
    if case["method"] != "kriging":
        return case["method"]
    if p.get("krig_type", "point") == "block":
        return "block"
    if n.startswith("w4_aniso"):
        return "anisotropy"
    if "search" in n:
        return "search"
    if "drift" in n:
        return "drift"
    if "nested" in n:
        return "nested"
    if n.startswith("w4_"):
        return "model types"
    return "nugget"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--harness", default=HARNESS_DEFAULT)
    ap.add_argument("--driver", required=True)
    ap.add_argument("--kt3d", default="")
    ap.add_argument("--results", action="append", required=True)
    ap.add_argument("--cases", nargs="+", required=True)
    ap.add_argument("--json", required=True)
    ap.add_argument("--md", default="")
    ap.add_argument("--export-fixtures", default="")
    a = ap.parse_args()
    spec, grd, cmp = load_harness(a.harness)

    files = sorted({f for pat in a.cases for f in glob.glob(pat)})
    cases = [c for f in files for c in spec.load_cases(f)]
    out_rows = []
    tmp = tempfile.mkdtemp(prefix="gw_threeway_")
    for case in cases:
        name = case["name"]
        rdir = find_results(name, a.results)
        if not rdir:
            continue
        pts = spec.read_xyz(case["dataset"])
        zr = float(np.ptp(pts[:, 2]))
        g = case["grid"]
        rows, cols = g["rows"], g["cols"]
        sg = grd.read_grd(os.path.join(rdir, "surfer.grd"))
        on, near = cmp.on_data_masks(sg, pts)
        off = ~on & ~near
        S = sg.z
        Ssd = grd.read_grd(os.path.join(rdir, "surfer_sd.grd")).z if os.path.exists(
            os.path.join(rdir, "surfer_sd.grd")) else None
        gs_file = next((os.path.join(rdir, f) for f in ("ours.grd", "ours_lib.grd")
                        if os.path.exists(os.path.join(rdir, f))), None)
        G = grd.read_grd(gs_file).z if gs_file else None
        Gsd = grd.read_grd(os.path.join(rdir, "ours_sd.grd")).z if os.path.exists(
            os.path.join(rdir, "ours_sd.grd")) else None
        row = {"name": name, "group": classify(case), "method": case["method"], "n_data": int(len(pts)),
               "nodes": int(rows * cols), "on_data_nodes": int(on.sum()), "z_range": zr,
               "results_dir": rdir, "gs_source": os.path.basename(gs_file) if gs_file else None,
               "params": case["params"], "comparisons": {}, "notes": []}
        C = row["comparisons"]
        if G is not None:
            C["gs_vs_surfer"] = stats(G, S)
        base_req = {"grid": g, "params": case["params"], "points": pts.tolist()}
        engines = (["gs.kriging2d", "native.krige3d"] if case["method"] == "kriging" else
                   {"rbf": ["gs.rbf"], "min_curvature": ["gs.mincurv"],
                    "natural_neighbor": ["gs.natneigh"]}.get(case["method"], []))
        wb = {}
        for eng in engines:
            req = dict(base_req, engine=eng)
            if eng == "gs.mincurv":
                req["params"] = dict(case["params"], gs_tolerance=1e-9, gs_max_iterations=200000)
            resp = run_driver(a.driver, req, tmp)
            if "error" in resp:
                row["notes"].append(f"{eng}: {resp['error']}")
                continue
            E = as_grid(resp["estimate"], rows, cols)
            wb[eng] = (E, as_grid(resp["stddev"], rows, cols) if "stddev" in resp else None, resp)
            key = eng.replace(".", "_")
            C[f"wb_{key}_vs_surfer"] = stats(E, S)
            C[f"wb_{key}_vs_surfer_off_data"] = stats(E, S, off)
            if G is not None:
                C[f"wb_{key}_vs_gs"] = stats(E, G)
            if wb[eng][1] is not None and Ssd is not None:
                C[f"wb_{key}_sd_vs_surfer_sd"] = stats(wb[eng][1], Ssd)
            for k in ("iterations", "converged", "r_squared_used"):
                if k in resp:
                    row.setdefault("driver_info", {})[f"{eng}.{k}"] = resp[k]
            if resp.get("notes"):
                row["notes"] += [f"{eng}: {n}" for n in resp["notes"]]
        if case["params"].get("krig_type", "point") == "block" and "gs.kriging2d" in wb:
            # Surfer's block weight table (findings V-F8): gs.kriging2d with block_rule "surfer"
            resp = run_driver(a.driver, dict(base_req, engine="gs.kriging2d", block_rule="surfer"), tmp)
            if "error" in resp:
                row["notes"].append(f"gs.kriging2d (surfer block rule): {resp['error']}")
            else:
                E = as_grid(resp["estimate"], rows, cols)
                Esd = as_grid(resp["stddev"], rows, cols) if "stddev" in resp else None
                wb["gs.kriging2d/surfer-block"] = (E, Esd, resp)
                C["wb_gs_kriging2d_surferblock_vs_surfer"] = stats(E, S)
                if Esd is not None and Ssd is not None:
                    C["wb_gs_kriging2d_surferblock_sd_vs_surfer_sd"] = stats(Esd, Ssd)
        if "gs.kriging2d" in wb and "native.krige3d" in wb:
            C["wb_native_vs_wb_gs"] = stats(wb["native.krige3d"][0], wb["gs.kriging2d"][0])
        if Gsd is not None and Ssd is not None:
            C["gs_sd_vs_surfer_sd_raw"] = stats(Gsd, Ssd)
            e = float(case["params"].get("nugget_error", 0.0))
            if case["params"].get("krig_type", "point") == "point":
                C["gs_sd_plus_e_vs_surfer_sd"] = stats(np.sqrt(Gsd ** 2 + e), Ssd)
        if a.kt3d and case["method"] == "kriging":
            ok, why = kt3d_applicable(case)
            if ok:
                k = run_kt3d(a.kt3d, case, pts, tmp)
                if isinstance(k, dict):
                    row["notes"].append(f"kt3d: {k['error']}")
                else:
                    e = float(case["params"].get("nugget_error", 0.0))
                    mask = off if e > 0.0 else None
                    C["kt3d_vs_surfer" + ("_off_data" if e > 0.0 else "")] = stats(k[:, :, 0], S, mask)
                    if "native.krige3d" in wb:
                        C["kt3d_vs_wb_native" + ("_off_data" if e > 0.0 else "")] = stats(
                            k[:, :, 0], wb["native.krige3d"][0], mask)
                    if Ssd is not None and e == 0.0 and case["params"].get("krig_type", "point") == "point":
                        C["kt3d_sd_vs_surfer_sd"] = stats(np.sqrt(np.maximum(k[:, :, 1], 0.0)), Ssd)
                    row["kt3d"] = "compared (kt3d prints 3 decimals)"
            else:
                row["kt3d"] = f"n/a: {why}"
        out_rows.append(row)

        if a.export_fixtures and case["method"] == "kriging" and "gs.kriging2d" in wb:
            export_fixture(a.export_fixtures, case, row, pts, S, Ssd, G, Gsd, wb, zr)

    with open(a.json, "w", encoding="utf-8") as f:
        json.dump(out_rows, f, indent=1, default=str)
    if a.md:
        with open(a.md, "w", encoding="utf-8") as f:
            f.write(markdown(out_rows))
    print(f"{len(out_rows)} cases compared")
    return 0


def tol_class(row: dict, eng_key: str) -> bool:
    c = row["comparisons"].get(f"wb_{eng_key}_vs_surfer")
    if not c or c["max_abs"] is None or c["mask_mismatch"]:
        return False
    if c["max_abs"] > 1e-6 * row["z_range"]:
        return False
    sd = row["comparisons"].get(f"wb_{eng_key}_sd_vs_surfer_sd")
    return sd is None or (sd["max_abs"] is not None and not sd["mask_mismatch"] and sd["max_abs"] <= 1e-6 * max(
        1.0, row.get("sd_scale", 1.0)))


def export_fixture(dirpath, case, row, pts, S, Ssd, G, Gsd, wb, zr):
    os.makedirs(dirpath, exist_ok=True)

    def lst(z):
        return [None if not np.isfinite(v) else float(v) for v in z.ravel()]

    block = case["params"].get("krig_type", "point") == "block"
    engines = []
    if not block:
        for eng in ("gs.kriging2d", "native.krige3d"):
            key = eng.replace(".", "_")
            c = row["comparisons"].get(f"wb_{key}_vs_surfer")
            sd = row["comparisons"].get(f"wb_{key}_sd_vs_surfer_sd")
            sd_scale = float(np.nanmax(Ssd)) if Ssd is not None else 1.0
            ok = (c and c["max_abs"] is not None and not c["mask_mismatch"] and c["max_abs"] <= 1e-6 * zr and
                  (sd is None or (sd["max_abs"] is not None and not sd["mask_mismatch"]
                                  and sd["max_abs"] <= 1e-6 * sd_scale)))
            if ok:
                engines.append(eng)
        if not engines:
            return   # an open difference: documented in the report, not a parity fixture
    else:
        c = row["comparisons"].get("wb_gs_kriging2d_surferblock_vs_surfer")
        sd = row["comparisons"].get("wb_gs_kriging2d_surferblock_sd_vs_surfer_sd")
        sd_scale = float(np.nanmax(Ssd)) if Ssd is not None else 1.0
        if (c and c["max_abs"] is not None and not c["mask_mismatch"] and c["max_abs"] <= 1e-6 * zr and
                (sd is None or (sd["max_abs"] is not None and not sd["mask_mismatch"]
                                and sd["max_abs"] <= 1e-6 * sd_scale))):
            engines.append("gs.kriging2d")
    fx = {"name": case["name"], "group": row["group"], "class": "block" if block else "tight",
          "source": "Surfer 30.01.218 via C:/gridding/surfer-compare (" + os.path.basename(row["results_dir"]) + ")",
          "grid": case["grid"], "params": case["params"], "points": pts.tolist(), "z_range": zr,
          "engines": engines, "surfer": {"estimate": lst(S)}}
    if Ssd is not None:
        fx["surfer"]["stddev"] = lst(Ssd)
    srch = case["params"].get("search", {})
    gs_matched = not srch.get("enable") or (
        srch.get("radius2", srch.get("radius1")) == srch.get("radius1") and srch.get("sectors", 1) == 1)
    if G is not None and gs_matched:   # gridding-cli / gs_krige: circular radius, no sector limit
        gsd = {"estimate": lst(G)}
        d = row["comparisons"].get("wb_gs_kriging2d_vs_gs")
        fx["gs_tolerance"] = 0.0 if d and d["max_abs"] == 0.0 else 1e-12 * max(zr, 1.0)
        if Gsd is not None:
            gsd["stddev"] = lst(Gsd)   # noise-free convention (gs_krige)
        fx["gridding_studio"] = gsd
    if block:
        # engines (gs.kriging2d with block_rule "surfer") match Surfer in the tight class; the
        # default Gauss-Legendre weights keep the measured gap, pinned to ±10 %
        fx["block_rule"] = "surfer"
        m = row["comparisons"]["wb_gs_kriging2d_vs_surfer"]["max_abs"]
        fx["gauss_legendre_vs_surfer_max_abs"] = [0.9 * m, 1.1 * m]
    with open(os.path.join(dirpath, case["name"] + ".json"), "w", encoding="utf-8") as f:
        json.dump(fx, f, separators=(",", ":"))


def f3(v) -> str:
    return "–" if v is None else f"{v:.2e}"


def markdown(rows: list[dict]) -> str:
    out = ["# Three-way comparison: per case", "",
           "Generated by `tools/validation/three_way.py`. Differences are max abs (a − b) over nodes defined in "
           "both grids; `mask` = nodes defined in only one. WB = Workbench (gs.kriging2d / native.krige3d, "
           "default options = Surfer std-dev convention), GS = Gridding Studio (gridding-cli or gs_krige), "
           "kt3d = GSLIB kt3d (3 printed decimals; off-data nodes only when the case has an error nugget).", "",
           "| case | group | z range | GS − Surfer | WB gs − Surfer | WB native − Surfer | WB gs − GS | "
           "WB gs sd − Surfer sd | WB native sd − Surfer sd | GS sd − Surfer sd (raw) | kt3d − Surfer | notes |",
           "|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        C = r["comparisons"]

        def cell(k):
            c = C.get(k)
            if not c:
                return "–"
            s = f3(c["max_abs"])
            if c["mask_mismatch"]:
                s += f" (mask {c['mask_mismatch']})"
            return s
        kt = C.get("kt3d_vs_surfer") or C.get("kt3d_vs_surfer_off_data")
        ktc = (f3(kt["max_abs"]) + (" off" if "kt3d_vs_surfer_off_data" in C else "")) if kt else (
            r.get("kt3d", "–") if r["method"] == "kriging" else "–")
        wb_gs = "wb_gs_kriging2d_vs_surfer" if "wb_gs_kriging2d_vs_surfer" in C else next(
            (k for k in C if k.startswith("wb_gs_") and k.endswith("_vs_surfer")), "")
        notes = list(r["notes"])
        if "wb_gs_kriging2d_surferblock_vs_surfer" in C:
            notes.insert(0, f"gs block_rule surfer: value {cell('wb_gs_kriging2d_surferblock_vs_surfer')}, "
                            f"sd {cell('wb_gs_kriging2d_surferblock_sd_vs_surfer_sd')}")
        out.append(f"| {r['name']} | {r['group']} | {r['z_range']:.4g} | {cell('gs_vs_surfer')} | {cell(wb_gs)} | "
                   f"{cell('wb_native_krige3d_vs_surfer')} | "
                   f"{cell(wb_gs.replace('_vs_surfer', '_vs_gs')) if wb_gs else '–'} | "
                   f"{cell('wb_gs_kriging2d_sd_vs_surfer_sd')} | {cell('wb_native_krige3d_sd_vs_surfer_sd')} | "
                   f"{cell('gs_sd_vs_surfer_sd_raw')} | {ktc} | {'; '.join(notes)[:160]} |")
    out.append("")
    return "\n".join(out)


if __name__ == "__main__":
    sys.exit(main())
