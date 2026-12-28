#!/usr/bin/env python3
"""GSLIB oracle: generate, check and live-regenerate the fixtures in tests/oracle/.

The oracle is the output of the pinned GSLIB programs (third_party/gslib)
built with Intel ifx (docs/plan.md section 9). Each case runs one program on a
fixed .par file and small inputs, and records the outputs and their SHA-256 in
a manifest together with the GSLIB build record (gslib_build.json: compiler,
flags, source commit).

Commands:

  make-inputs            (Re)write the synthetic inputs in tests/data/gslib/.
                         They are committed; run this only to change them.
  generate --bin DIR     Run every case twice in fresh directories, require
                         identical outputs (determinism), and write the
                         fixtures and tests/oracle/v1/manifest.json.
  check                  Offline: the manifest parses, every referenced file
                         exists and matches its SHA-256 (ctest label 'oracle').
  live --bin DIR         Regenerate every case into a temporary directory and
                         compare with the fixtures (ctest label 'gslib_live').
                         Exit code 77 (skip) when DIR is empty or missing.

Conventions:
  * Text outputs are stored with LF line endings (ifx on Windows writes CRLF);
    SHA-256 values are of the stored, LF-normalised bytes.
  * An output larger than SIZE_LIMIT is not stored: the manifest keeps its
    SHA-256 and size, and a summary JSON (statistics) is stored instead.
  * GSLIB file names are character*40: every case runs in its own directory
    with bare file names.
  * GSLIB error paths exit with code 0, so success means "every declared
    output exists and is not empty".
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import platform
import random
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
DATA_DIR = REPO / "tests" / "data" / "gslib"
GSLIB_DIR = REPO / "third_party" / "gslib"
ORACLE_DIR = REPO / "tests" / "oracle" / "v1"
MANIFEST = ORACLE_DIR / "manifest.json"
SIZE_LIMIT = 5 * 1024 * 1024
SKIP = 77
FORMAT = "gw-gslib-oracle"
VERSION = 1


# ---------------------------------------------------------------------------
# .par helpers
# ---------------------------------------------------------------------------
def par(title: str, lines: list[tuple[str, str]]) -> str:
    out = [f"                  Parameters for {title}",
           "                  " + "*" * (15 + len(title)), "", "START OF PARAMETERS:"]
    for value, comment in lines:
        out.append(f"{value:<34}\\{comment}" if comment else value)
    return "\n".join(out) + "\n"


def vario(c0: float, structs: list[tuple], label: str = "") -> list[tuple[str, str]]:
    """GSLIB 3D variogram block: nst c0, then per structure
    'it cc ang1 ang2 ang3' and 'a_hmax a_hmin a_vert'."""
    lines = [(f"{len(structs)}  {c0:g}", f"{label}nst, nugget effect")]
    for it, cc, a1, a2, a3, amax, amin, avert in structs:
        lines.append((f"{it}  {cc:g}  {a1:g}  {a2:g}  {a3:g}", "it,cc,ang1,ang2,ang3"))
        lines.append((f"   {amax:g}  {amin:g}  {avert:g}", "a_hmax, a_hmin, a_vert"))
    return lines


def ik_varios(n: int, c0: float, struct: tuple) -> list[tuple[str, str]]:
    out: list[tuple[str, str]] = []
    for i in range(n):
        out += vario(c0, [struct], f"threshold {i + 1}: ")
    return out


SPH_ISO10 = (1, 0.8, 0.0, 0.0, 0.0, 10.0, 10.0, 10.0)
ROT3D = (30.0, 20.0, 10.0)  # plan section 9.4: ang1 = 30, ang2 = 20, ang3 = 10; anis 0.5 / 0.2

# gslib/cova3.f evaluates a power structure as cmax - cc*h**aa, where cmax
# includes c0 and every other structure's sill (PMX for power structures).
# For h > 0 vmodel's gamma = maxcov - cov therefore lacks c0 and the other
# sills, and can be negative. The fixtures keep this legacy behaviour.
POWER_NOTE = (". Legacy cova3 behaviour: the power structure is evaluated as cmax - cc*h^aa with cmax including c0 "
              "and the other sills, so gamma(h > 0) omits them (with a nugget, or nested, gamma differs from c0 + sum)")

# Declustered cdf of cluster.dat (weights in column 5) at the IK thresholds.
IK_THRESH = "0.5  1.0  2.5  5.0  10.0"
IK_CDF = "0.299  0.470  0.725  0.874  0.959"


# ---------------------------------------------------------------------------
# Cases
# ---------------------------------------------------------------------------
def C(id, program, description, par_text, inputs, outputs, tags=(), summary=None):
    return {"id": id, "program": program, "description": description, "par": par_text,
            "inputs": inputs, "outputs": outputs, "tags": list(tags), "summary": summary}


CLUSTER = ("cluster.dat", "gslib:data/cluster.dat")
TRUE = ("true.dat", "gslib:data/true.dat")
PTS3D = ("pts3d.dat", "data:pts3d.dat")
GRID3D = ("grid3d.dat", "data:grid3d.dat")
DIPCHK = ("dipcheck.dat", "data:dipcheck.dat")
GAUSS = ("gauss.dat", "data:gauss.dat")
KED2D = ("ked2d.dat", "data:ked2d.dat")
DRIFT2D = ("drift2d.dat", "data:drift2d.dat")


def cases() -> list[dict]:
    cs: list[dict] = []

    # --- declus ---------------------------------------------------------------
    for cid, inp, cols, anis, cells, desc in [
        ("declus_2d", CLUSTER, "1 2 0 3", "1.0 1.0", "24 1.0 25.0",
         "Cell declustering of cluster.dat, minimum declustered mean, 24 cell sizes 1-25, 5 offsets"),
        ("declus_3d", PTS3D, "1 2 3 4", "1.0 0.2", "20 5.0 50.0",
         "3D cell declustering of pts3d.dat, Z cell anisotropy 0.2, 20 cell sizes 5-50"),
    ]:
        cs.append(C(cid, "declus", desc, par("DECLUS", [
            (inp[0], "file with data"), (cols, "columns for X, Y, Z, and variable"),
            ("-1.0e21  1.0e21", "trimming limits"), ("declus.sum", "file for summary output"),
            ("declus.out", "file for output with data & weights"),
            (anis, "Y and Z cell anisotropy (Ysize=size*Yanis)"),
            ("0", "0=look for minimum declustered mean (1=max)"),
            (cells, "number of cell sizes, min size, max size"), ("5", "number of origin offsets")]),
            [inp], ["declus.sum", "declus.out"], ["declustering"]))

    # --- nscore ---------------------------------------------------------------
    for cid, wcol, desc in [("nscore_cluster", 0, "Normal scores of cluster.dat primary, unweighted"),
                            ("nscore_cluster_wt", 5, "Normal scores of cluster.dat primary with declustering weights (column 5)")]:
        cs.append(C(cid, "nscore", desc, par("NSCORE", [
            ("cluster.dat", "file with data"), (f"3  {wcol}", "columns for variable and weight"),
            ("-1.0e21  1.0e21", "trimming limits"), ("0", "1=transform according to specified ref. dist."),
            ("noref.dat", "file with reference dist."), ("1  2", "columns for variable and weight"),
            ("nscore.out", "file for output"), ("nscore.trn", "file for output transformation table")]),
            [CLUSTER], ["nscore.out", "nscore.trn"], ["transform"]))

    # --- backtr ---------------------------------------------------------------
    for cid, lt, ut, desc in [
        ("backtr_linear", "1  0.0", "1  60.0", "Back-transform of gauss.dat with nscore_cluster_wt's table; linear tails, zmin 0, zmax 60"),
        ("backtr_power", "2  2.5", "2  0.5", "Back-transform; power lower tail (w=2.5) and power upper tail (w=0.5)"),
        ("backtr_hyper", "1  0.0", "4  1.5", "Back-transform; linear lower tail and hyperbolic upper tail (w=1.5)"),
    ]:
        cs.append(C(cid, "backtr", desc, par("BACKTR", [
            ("gauss.dat", "file with data"), ("1", "column with Gaussian variable"),
            ("-1.0e21  1.0e21", "trimming limits"), ("backtr.out", "file for output"),
            ("nscore.trn", "file with input transformation table"),
            ("0.0  60.0", "minimum and maximum data value"),
            (lt, "lower tail option and parameter"), (ut, "upper tail option and parameter")]),
            [GAUSS, ("nscore.trn", "case:nscore_cluster_wt/nscore.trn")], ["backtr.out"], ["transform"]))

    # --- gamv -----------------------------------------------------------------
    gamv_types = [("1 1 1", "semivariogram"), ("2 2 1", "semivariogram, secondary"),
                  ("1 2 2", "cross semivariogram"), ("1 1 3", "covariance"), ("1 1 4", "correlogram"),
                  ("1 1 5", "general relative"), ("1 1 6", "pairwise relative"), ("1 1 7", "log"),
                  ("1 1 8", "madogram"), ("1 1 9 2.5", "indicator, cutoff 2.5")]
    dirs2d = [("0.0 90.0 50.0 0.0 90.0 50.0", "omnidirectional"),
              ("0.0 22.5 10.0 0.0 90.0 50.0", "N"), ("45.0 22.5 10.0 0.0 90.0 50.0", "NE"),
              ("90.0 22.5 10.0 0.0 90.0 50.0", "E"), ("135.0 22.5 10.0 0.0 90.0 50.0", "SE")]
    cs.append(C("gamv_2d", "gamv",
                "cluster.dat: omni + 4 directions (22.5 tol, bandh 10), 10 variogram types incl. cross and indicator, 10 lags of 2.5",
                par("GAMV", [
                    ("cluster.dat", "file with data"), ("1  2  0", "columns for X, Y, Z coordinates"),
                    ("2  3  4", "number of variables, column numbers"), ("-1.0e21  1.0e21", "trimming limits"),
                    ("gamv.out", "file for variogram output"), ("10", "number of lags"),
                    ("2.5", "lag separation distance"), ("1.25", "lag tolerance"),
                    (str(len(dirs2d)), "number of directions")] +
                    [(d, f"azm,atol,bandh,dip,dtol,bandv ({n})") for d, n in dirs2d] +
                    [("0", "standardize sills? (0=no, 1=yes)"), (str(len(gamv_types)), "number of variograms")] +
                    [(t, f"tail, head, type ({n})") for t, n in gamv_types]),
                [CLUSTER], ["gamv.out"], ["variography"]))
    dirs3d = [("0.0 90.0 1000.0 0.0 10.0 2.0", "horizontal omni"),
              ("30.0 22.5 15.0 0.0 10.0 3.0", "azm 30 horizontal"),
              ("120.0 22.5 15.0 0.0 10.0 3.0", "azm 120 horizontal"),
              ("0.0 90.0 1000.0 90.0 10.0 3.0", "vertical"),
              ("30.0 22.5 15.0 20.0 15.0 5.0", "azm 30 dip +20"),
              ("30.0 22.5 15.0 -20.0 15.0 5.0", "azm 30 dip -20")]
    cs.append(C("gamv_3d", "gamv",
                "pts3d.dat: horizontal omni, azm 30/120, vertical, azm 30 dip +20 and -20, semivariogram and correlogram, 12 lags of 3",
                par("GAMV", [
                    ("pts3d.dat", "file with data"), ("1  2  3", "columns for X, Y, Z coordinates"),
                    ("1  4", "number of variables, column numbers"), ("-1.0e21  1.0e21", "trimming limits"),
                    ("gamv.out", "file for variogram output"), ("12", "number of lags"),
                    ("3.0", "lag separation distance"), ("1.5", "lag tolerance"),
                    (str(len(dirs3d)), "number of directions")] +
                    [(d, f"azm,atol,bandh,dip,dtol,bandv ({n})") for d, n in dirs3d] +
                    [("1", "standardize sills? (0=no, 1=yes)"), ("2", "number of variograms"),
                     ("1 1 1", "semivariogram"), ("1 1 4", "correlogram")]),
                [PTS3D], ["gamv.out"], ["variography", "3d"]))
    cs.append(C("gamv_dipsign", "gamv",
                "Dip sign convention: dipcheck.dat is constant along d+ = (0, cos30, +sin30) (z up) and varies across it. "
                "Direction 1 (azm 0, dip +30) must give gamma = 0, direction 2 (azm 0, dip -30) gamma > 0.",
                par("GAMV", [
                    ("dipcheck.dat", "file with data"), ("1  2  3", "columns for X, Y, Z coordinates"),
                    ("1  4", "number of variables, column numbers"), ("-1.0e21  1.0e21", "trimming limits"),
                    ("gamv.out", "file for variogram output"), ("5", "number of lags"),
                    ("2.0", "lag separation distance"), ("1.0", "lag tolerance"), ("2", "number of directions"),
                    ("0.0 10.0 1.0 30.0 5.0 1.0", "azm,atol,bandh,dip,dtol,bandv (dip +30)"),
                    ("0.0 10.0 1.0 -30.0 5.0 1.0", "azm,atol,bandh,dip,dtol,bandv (dip -30)"),
                    ("0", "standardize sills? (0=no, 1=yes)"), ("1", "number of variograms"),
                    ("1 1 1", "semivariogram")]),
                [DIPCHK], ["gamv.out"], ["variography", "3d", "convention"]))

    # --- varmap ---------------------------------------------------------------
    cs.append(C("varmap_2d_scattered", "varmap",
                "Variogram map of cluster.dat (scattered), 10x10 lags of 2.5, semivariogram and cross semivariogram",
                par("VARMAP", [
                    ("cluster.dat", "file with data"), ("2  3  4", "number of variables: column numbers"),
                    ("-1.0e21  1.0e21", "trimming limits"), ("0", "1=regular grid, 0=scattered values"),
                    ("50  50  1", "if =1: nx, ny, nz"), ("1.0  1.0  1.0", "xsiz, ysiz, zsiz"),
                    ("1  2  0", "if =0: columns for x,y, z coordinates"), ("varmap.out", "file for variogram output"),
                    ("10  10  0", "nxlag, nylag, nzlag"), ("2.5  2.5  1.0", "dxlag, dylag, dzlag"),
                    ("3", "minimum number of pairs"), ("0", "standardize sill? (0=no, 1=yes)"),
                    ("2", "number of variograms"), ("1  1  1", "tail, head, variogram type"),
                    ("1  2  2", "tail, head, variogram type")]),
                [CLUSTER], ["varmap.out"], ["variography"]))
    cs.append(C("varmap_3d_grid", "varmap",
                "Variogram map of the 20x20x5 grid in grid3d.dat (regular grid), 6x6x2 lags of one cell (5, 5, 4), standardized semivariogram",
                par("VARMAP", [
                    ("grid3d.dat", "file with data"), ("1  1", "number of variables: column numbers"),
                    ("-1.0e21  1.0e21", "trimming limits"), ("1", "1=regular grid, 0=scattered values"),
                    ("20  20  5", "if =1: nx, ny, nz"), ("5.0  5.0  4.0", "xsiz, ysiz, zsiz"),
                    ("1  2  3", "if =0: columns for x,y, z coordinates"), ("varmap.out", "file for variogram output"),
                    ("6  6  2", "nxlag, nylag, nzlag"), ("5.0  5.0  4.0", "dxlag, dylag, dzlag"),
                    ("1", "minimum number of pairs"), ("1", "standardize sill? (0=no, 1=yes)"),
                    ("1", "number of variograms"), ("1  1  1", "tail, head, variogram type")]),
                [GRID3D], ["varmap.out"], ["variography", "3d"]))

    # --- vmodel ---------------------------------------------------------------
    vm_dirs = [("0.0  0.0  1.0", "N"), ("90.0  0.0  1.0", "E"), ("45.0  0.0  1.0", "NE"), ("0.0  90.0  0.5", "vertical")]
    for it, name, aa, cc in [(1, "spherical", 10.0, 0.8), (2, "exponential", 10.0, 0.8), (3, "gaussian", 10.0, 0.8),
                             (4, "power", 1.5, 0.05), (5, "hole_effect", 10.0, 0.8)]:
        amin, avert = (aa, aa) if it == 4 else (5.0, 2.0)
        cs.append(C(f"vmodel_{name}", "vmodel",
                    f"{name} (it={it}), c0 0.2, cc {cc:g}, a_hmax {aa:g}"
                    + ("" if it == 4 else f", a_hmin {amin:g}, a_vert {avert:g}, azm 0") + "; N, E, NE, vertical; 25 lags"
                    + (POWER_NOTE if it == 4 else ""),
                    par("VMODEL", [("vmodel.var", "file for variogram output"),
                                   (f"{len(vm_dirs)}  25", "number of directions and lags")] +
                        [(d, f"azm, dip, lag distance ({n})") for d, n in vm_dirs] +
                        vario(0.2, [(it, cc, 0.0, 0.0, 0.0, aa, amin, avert)])),
                    [], ["vmodel.var"], ["variogram-model"]))
    rot_dirs = [("30.0  0.0  1.0", "major azimuth, horizontal"), ("30.0  20.0  1.0", "azm 30 dip +20"),
                ("30.0  -20.0  1.0", "azm 30 dip -20"), ("120.0  0.0  1.0", "azm 120 horizontal"),
                ("0.0  90.0  0.5", "vertical"), ("0.0  0.0  1.0", "N")]
    cs.append(C("vmodel_rot3d_nested", "vmodel",
                "Nested 3D model, ang1 30, ang2 20, ang3 10, anis 0.5/0.2: c0 0.1 + sph(0.4, 20) + exp(0.3, 40) + gau(0.2, 30); 6 directions incl. dip +/-20; 40 lags",
                par("VMODEL", [("vmodel.var", "file for variogram output"),
                               (f"{len(rot_dirs)}  40", "number of directions and lags")] +
                    [(d, f"azm, dip, lag distance ({n})") for d, n in rot_dirs] +
                    vario(0.1, [(1, 0.4, *ROT3D, 20.0, 10.0, 4.0), (2, 0.3, *ROT3D, 40.0, 20.0, 8.0),
                                (3, 0.2, *ROT3D, 30.0, 15.0, 6.0)])),
                [], ["vmodel.var"], ["variogram-model", "3d"]))
    cs.append(C("vmodel_ang2_sign", "vmodel",
                "Model dip sign: one spherical structure, ang1 0, ang2 +30, a_hmax 40, a_hmin 40, a_vert 4. "
                "Directions azm 0 dip +30 and azm 0 dip -30 show which one is the long (major) axis.",
                par("VMODEL", [("vmodel.var", "file for variogram output"), ("2  20", "number of directions and lags"),
                               ("0.0  30.0  2.0", "azm, dip, lag distance (dip +30)"),
                               ("0.0  -30.0  2.0", "azm, dip, lag distance (dip -30)")] +
                    vario(0.0, [(1, 1.0, 0.0, 30.0, 0.0, 40.0, 40.0, 4.0)])),
                [], ["vmodel.var"], ["variogram-model", "3d", "convention"]))
    cs.append(C("vmodel_all_types_nested", "vmodel",
                "All five GSLIB types nested in one isotropic model (sph, exp, gau, power, hole effect); N; 30 lags of 1"
                + POWER_NOTE,
                par("VMODEL", [("vmodel.var", "file for variogram output"), ("1  30", "number of directions and lags"),
                               ("0.0  0.0  1.0", "azm, dip, lag distance")] +
                    vario(0.1, [(1, 0.3, 0, 0, 0, 12.0, 12.0, 12.0), (2, 0.2, 0, 0, 0, 9.0, 9.0, 9.0),
                                (3, 0.2, 0, 0, 0, 6.0, 6.0, 6.0), (4, 0.01, 0, 0, 0, 1.0, 1.0, 1.0),
                                (5, 0.1, 0, 0, 0, 5.0, 5.0, 5.0)])),
                [], ["vmodel.var"], ["variogram-model"]))

    # --- kb2d -----------------------------------------------------------------
    for cid, ktype, block, model, desc in [
        ("kb2d_ok", "1  4.35", "1  1", "1  25.0  0.0  15.0  15.0", "OK, isotropic spherical, point kriging"),
        ("kb2d_sk_aniso", "0  4.35", "1  1", "2  25.0  30.0  20.0  8.0", "SK (mean 4.35), exponential azm 30, a 20/8"),
        ("kb2d_ok_block", "1  4.35", "4  4", "1  25.0  0.0  15.0  15.0", "OK block kriging, 4x4 discretization"),
    ]:
        cs.append(C(cid, "kb2d", f"cluster.dat, 25x25 grid of 2.0; {desc}", par("KB2D", [
            ("cluster.dat", "file with data"), ("1  2  3", "columns for X, Y, and variable"),
            ("-1.0e21  1.0e21", "trimming limits"), ("0", "debugging level: 0,1,2,3"),
            ("kb2d.dbg", "file for debugging output"), ("kb2d.out", "file for kriged output"),
            ("25  1.0  2.0", "nx,xmn,xsiz"), ("25  1.0  2.0", "ny,ymn,ysiz"),
            (block, "x and y block discretization"), ("4  16", "min and max data for kriging"),
            ("25.0", "maximum search radius"), (ktype, "0=SK, 1=OK, (mean if SK)"),
            ("1  20.0", "nst, nugget effect"), (model, "it, c, azm, a_max, a_min")]),
            [CLUSTER], ["kb2d.out"], ["kriging"]))

    # --- kt3d -----------------------------------------------------------------
    def kt3d(datafl, cols, option, grid, block, nd, noct, radii, sang, ktype, model,
             drift="0 0 0 0 0 0 0 0 0", extfl="nodrift.dat", iextve="4"):
        return par("KT3D", [
            (datafl, "file with data"), (cols, "columns for X, Y, Z, var, sec var"),
            ("-1.0e21  1.0e21", "trimming limits"), (option, "option: 0=grid, 1=cross, 2=jackknife"),
            ("nojack.dat", "file with jackknife data"), ("1  2  0  3  0", "columns for X,Y,Z,vr and sec var"),
            ("0", "debugging level: 0,1,2,3"), ("kt3d.dbg", "file for debugging output"),
            ("kt3d.out", "file for kriged output")] +
            [(g, n) for g, n in zip(grid, ["nx,xmn,xsiz", "ny,ymn,ysiz", "nz,zmn,zsiz"])] +
            [(block, "x,y and z block discretization"), (nd, "min, max data for kriging"),
             (noct, "max per octant (0-> not used)"), (radii, "maximum search radii"),
             (sang, "angles for search ellipsoid"), (ktype, "0=SK,1=OK,2=non-st SK,3=exdrift"),
             (drift, "drift: x,y,z,xx,yy,zz,xy,xz,zy"), ("0", "0, variable; 1, estimate trend"),
             (extfl, "gridded file with drift/mean"), (iextve, "column number in gridded file")] + model)

    g2d = ["25  1.0  2.0", "25  1.0  2.0", "1  0.0  1.0"]
    m2d = vario(20.0, [(1, 25.0, 0.0, 0.0, 0.0, 15.0, 15.0, 15.0)])
    m2d_an = vario(20.0, [(2, 25.0, 30.0, 0.0, 0.0, 20.0, 8.0, 8.0)])
    cs.append(C("kt3d_2d_ok", "kt3d", "cluster.dat 2D, 25x25 grid of 2.0, OK, isotropic spherical",
                kt3d("cluster.dat", "1  2  0  3  0", "0", g2d, "1  1  1", "4  16", "0", "25.0  25.0  25.0",
                     "0.0  0.0  0.0", "1  4.35", m2d), [CLUSTER], ["kt3d.out"], ["kriging"]))
    cs.append(C("kt3d_2d_sk_aniso", "kt3d", "cluster.dat 2D, SK (mean 4.35), exponential azm 30, a 20/8, matching search ellipse",
                kt3d("cluster.dat", "1  2  0  3  0", "0", g2d, "1  1  1", "4  16", "0", "30.0  12.0  12.0",
                     "30.0  0.0  0.0", "0  4.35", m2d_an), [CLUSTER], ["kt3d.out"], ["kriging"]))
    cs.append(C("kt3d_2d_ok_block", "kt3d", "cluster.dat 2D, OK block kriging, 4x4x1 discretization",
                kt3d("cluster.dat", "1  2  0  3  0", "0", g2d, "4  4  1", "4  16", "0", "25.0  25.0  25.0",
                     "0.0  0.0  0.0", "1  4.35", m2d), [CLUSTER], ["kt3d.out"], ["kriging"]))
    cs.append(C("kt3d_2d_xval", "kt3d", "cluster.dat 2D, OK cross validation (option 1)",
                kt3d("cluster.dat", "1  2  0  3  0", "1", g2d, "1  1  1", "4  16", "0", "25.0  25.0  25.0",
                     "0.0  0.0  0.0", "1  4.35", m2d), [CLUSTER], ["kt3d.out"], ["kriging", "cross-validation"]))
    g3d = ["20  2.5  5.0", "20  2.5  5.0", "10  2.0  4.0"]
    m3d = vario(0.5, [(1, 3.0, *ROT3D, 60.0, 30.0, 12.0), (2, 2.0, *ROT3D, 90.0, 45.0, 18.0)])
    for cid, block, ktype, desc in [
        ("kt3d_3d_ok_rot", "1  1  1", "1  10.0", "OK"),
        ("kt3d_3d_sk_rot", "1  1  1", "0  10.0", "SK (mean 10)"),
        ("kt3d_3d_ok_block", "3  3  3", "1  10.0", "OK block kriging 3x3x3"),
    ]:
        cs.append(C(cid, "kt3d",
                    f"pts3d.dat, 20x20x10 grid; {desc}; rotated anisotropic model (ang 30/20/10, anis 0.5/0.2, sph+exp), "
                    "octant search (2 per octant), search ellipsoid = model",
                    kt3d("pts3d.dat", "1  2  3  4  0", "0", g3d, block, "4  24", "2", "80.0  40.0  16.0",
                         "30.0  20.0  10.0", ktype, m3d), [PTS3D], ["kt3d.out"], ["kriging", "3d"]))

    # Services M10: external drift (ktype 3) and locally varying mean (ktype 2) with
    # the gridded drift / mean file (extfl) on the 25x25 grid of 2.0; needs the
    # GW-ADAPT kt3d.f (the optimised grid loop ignored extfl, resce was never set).
    mked = vario(0.1, [(1, 2.0, 0.0, 0.0, 0.0, 20.0, 20.0, 20.0)])
    for cid, cols, option, ktype, drift, iextve, desc in [
        ("kt3d_2d_ked", "1  2  0  3  4", "0", "3  0.0", "0 0 0 0 0 0 0 0 0", "1",
         "external drift (ktype 3): drift column 4 at the data, drift2d.dat column 1 at the nodes"),
        ("kt3d_2d_ked_lin", "1  2  0  3  4", "0", "3  0.0", "1 1 0 0 0 0 0 0 0", "1",
         "external drift plus linear trend x, y (ktype 3, idrif 1 1)"),
        ("kt3d_2d_lvm", "1  2  0  3  5", "0", "2  0.0", "0 0 0 0 0 0 0 0 0", "2",
         "SK with a locally varying mean (ktype 2): mean column 5 at the data, drift2d.dat column 2 at the nodes"),
        ("kt3d_2d_ked_xval", "1  2  0  3  4", "1", "3  0.0", "0 0 0 0 0 0 0 0 0", "1",
         "external drift cross validation (option 1): drift column 4 at the data"),
    ]:
        cs.append(C(cid, "kt3d", f"ked2d.dat 2D, 25x25 grid of 2.0, spherical a 20; {desc}",
                    kt3d("ked2d.dat", cols, option, g2d, "1  1  1", "4  16", "0", "25.0  25.0  25.0",
                         "0.0  0.0  0.0", ktype, mked, drift=drift, extfl="drift2d.dat", iextve=iextve),
                    [KED2D, DRIFT2D], ["kt3d.out"],
                    ["kriging", "external-drift"] + (["cross-validation"] if option == "1" else [])))

    # --- cokb3d ---------------------------------------------------------------
    def cokb(nvar, cols, icoloc, ktype, means, imodel, models, nd="1  12  12"):
        return par("COKB3D", [
            ("cluster.dat", "file with data"), (str(nvar), "number of variables primary+other"),
            (cols, "columns for X,Y,Z and variables"), ("-1.0e21  1.0e21", "trimming limits"),
            (str(icoloc), "co-located cokriging? (0=no, 1=yes)"), ("true.dat", "file with single gridded covariate"),
            ("2", "column for covariate"), ("0", "local varying mean (0=no, 1=yes)"),
            ("nolvm.dat", "file with local varying mean"), ("1", "column for local varying mean"),
            ("0", "debugging level: 0,1,2,3"), ("cokb3d.dbg", "file for debugging output"),
            ("cokb3d.out", "file for output"), ("50  0.5  1.0", "nx,xmn,xsiz"), ("50  0.5  1.0", "ny,ymn,ysiz"),
            ("1  0.5  1.0", "nz,zmn,zsiz"), ("1  1  1", "x, y, and z block discretization"),
            (nd, "min primary,max primary,max all sec"), ("25.0  25.0  25.0", "maximum search radii: primary"),
            ("15.0  15.0  15.0", "maximum search radii: all secondary"), ("0.0  0.0  0.0", "angles for search ellipsoid"),
            (str(ktype), "kriging type (0=SK, 1=OK, 2=OK-trad)"), (means, "mean(i),i=1,nvar"),
            (str(imodel), "model type (1=MM1, 2=MM2, 3=LMC)"), ("0.6", "correlation coefficient for MM1 MM2"),
            ("20.18", "variance of secondary variable for MM1"), ("44.92", "variance of primary variable for MM2")] + models)

    lmc = ([("1  1", "semivariogram for i and j")] + vario(15.0, [(1, 30.0, 0, 0, 0, 15.0, 15.0, 15.0)]) +
           [("1  2", "semivariogram for i and j")] + vario(5.0, [(1, 12.0, 0, 0, 0, 15.0, 15.0, 15.0)]) +
           [("2  2", "semivariogram for i and j")] + vario(6.0, [(1, 14.0, 0, 0, 0, 15.0, 15.0, 15.0)]))
    cs.append(C("cokb3d_lmc_ok", "cokb3d",
                "cluster.dat primary + secondary (all at data points), full cokriging, OK (standardized), LMC sph 15; 50x50 grid",
                cokb(2, "1  2  0  3  4", 0, 1, "4.35  4.14", 3, lmc), [CLUSTER, TRUE], ["cokb3d.out"], ["kriging", "cokriging"]))
    cs.append(C("cokb3d_lmc_oktrad", "cokb3d", "As cokb3d_lmc_ok with traditional OK constraints (ktype 2)",
                cokb(2, "1  2  0  3  4", 0, 2, "4.35  4.14", 3, lmc), [CLUSTER, TRUE], ["cokb3d.out"], ["kriging", "cokriging"]))
    mm1 = [("1  1", "semivariogram for i and j")] + vario(15.0, [(1, 30.0, 0, 0, 0, 15.0, 15.0, 15.0)])
    cs.append(C("cokb3d_coloc_mm1", "cokb3d",
                "Colocated SK with Markov model 1 (rho 0.6), secondary = true.dat column 2 on the 50x50 grid",
                cokb(1, "1  2  0  3", 1, 0, "4.35  4.14", 1, mm1, nd="1  12  1"), [CLUSTER, TRUE], ["cokb3d.out"],
                ["kriging", "cokriging"]))

    # --- ik3d -----------------------------------------------------------------
    def ik3d(mik, ktype, struct):
        return par("IK3D", [
            ("1", "1=continuous(cdf), 0=categorical(pdf)"), ("0", "option: 0=grid, 1=cross, 2=jackknife"),
            ("nojack.dat", "file with jackknife data"), ("1  2  0  3", "columns for X,Y,Z,vr"),
            ("5", "number thresholds/categories"), (IK_THRESH, "thresholds / categories"),
            (IK_CDF, "global cdf / pdf"), ("cluster.dat", "file with data"),
            ("1  2  0  3", "columns for X,Y,Z and variable"), ("nosoft.dat", "file with soft indicator input"),
            ("1  2  0  3  4  5  6  7", "columns for X,Y,Z and indicators"), ("-1.0e21  1.0e21", "trimming limits"),
            ("0", "debugging level: 0,1,2,3"), ("ik3d.dbg", "file for debugging output"),
            ("ik3d.out", "file for kriging output"), ("25  1.0  2.0", "nx,xmn,xsiz"), ("25  1.0  2.0", "ny,ymn,ysiz"),
            ("1  0.0  1.0", "nz,zmn,zsiz"), ("1  16", "min, max data for kriging"),
            ("25.0  25.0  25.0", "maximum search radii"), ("0.0  0.0  0.0", "angles for search ellipsoid"),
            ("0", "max per octant (0-> not used)"), (mik, "0=full IK, 1=Median IK(threshold num)"),
            (ktype, "0=SK, 1=OK")] + ik_varios(5, 0.1, struct))
    cs.append(C("ik3d_full_sk", "ik3d", "cluster.dat, 5 thresholds, full IK, SK with declustered global cdf; 25x25 grid",
                ik3d("0  3", "0", (1, 0.9, 0, 0, 0, 15.0, 15.0, 15.0)), [CLUSTER], ["ik3d.out"], ["kriging", "indicator"]))
    cs.append(C("ik3d_median_ok", "ik3d", "cluster.dat, 5 thresholds, median IK (threshold 3), OK, anisotropic exp azm 45",
                ik3d("1  3", "1", (2, 0.9, 45.0, 0, 0, 20.0, 10.0, 10.0)), [CLUSTER], ["ik3d.out"], ["kriging", "indicator"]))

    # --- sgsim ----------------------------------------------------------------
    def sgsim(datafl, cols, nsim, grid, seed, nd, nodes, radii, sang, ktype, model, zlim="0.0  60.0", utail="4  1.5"):
        return par("SGSIM", [
            (datafl, "file with data"), (cols, "columns for X,Y,Z,vr,wt,sec.var."),
            ("-1.0e21  1.0e21", "trimming limits"), ("1", "transform the data (0=no, 1=yes)"),
            ("sgsim.trn", "file for output trans table"), ("0", "consider ref. dist (0=no, 1=yes)"),
            ("noref.dat", "file with ref. dist distribution"), ("1  2", "columns for vr and wt"),
            (zlim, "zmin,zmax(tail extrapolation)"), ("1  0.0", "lower tail option, parameter"),
            (utail, "upper tail option, parameter"), ("0", "debugging level: 0,1,2,3"),
            ("sgsim.dbg", "file for debugging output"), ("sgsim.out", "file for simulation output"),
            (str(nsim), "number of realizations to generate")] +
            [(g, n) for g, n in zip(grid, ["nx,xmn,xsiz", "ny,ymn,ysiz", "nz,zmn,zsiz"])] +
            [(str(seed), "random number seed"), (nd, "min and max original data for sim"),
             (nodes, "number of simulated nodes to use"), ("1", "assign data to nodes (0=no, 1=yes)"),
             ("1  3", "multiple grid search (0=no, 1=yes),num"), ("0", "maximum data per octant (0=not used)"),
             (radii, "maximum search radii (hmax,hmin,vert)"), (sang, "angles for search ellipsoid"),
             (ktype, "ktype: 0=SK,1=OK,2=LVM,3=EXDR,4=COLC"), ("nosec.dat", "file with LVM, EXDR, or COLC variable"),
             ("4", "column for secondary variable")] + model)

    sg2d_model = vario(0.15, [(1, 0.85, 0.0, 0.0, 0.0, 15.0, 15.0, 15.0)])
    cs.append(C("sgsim_2d_1real", "sgsim",
                "cluster.dat with declustering weights, normal-score transform, SK, 50x50 grid of 1.0, 1 realization, seed 69069",
                sgsim("cluster.dat", "1  2  0  3  5  0", 1, ["50  0.5  1.0", "50  0.5  1.0", "1  0.5  1.0"], 69069,
                      "0  12", "12", "25.0  25.0  25.0", "0.0  0.0  0.0", "0  0.0", sg2d_model),
                [CLUSTER], ["sgsim.out", "sgsim.trn"], ["simulation"]))
    cs.append(C("sgsim_2d_10real", "sgsim",
                "As sgsim_2d_1real on a 25x25 grid of 2.0, 10 realizations, seed 112063 (input of the postsim cases)",
                sgsim("cluster.dat", "1  2  0  3  5  0", 10, ["25  1.0  2.0", "25  1.0  2.0", "1  0.5  1.0"], 112063,
                      "0  12", "12", "25.0  25.0  25.0", "0.0  0.0  0.0", "0  0.0", sg2d_model),
                [CLUSTER], ["sgsim.out", "sgsim.trn"], ["simulation"]))
    sg3d_model = vario(0.1, [(1, 0.5, *ROT3D, 60.0, 30.0, 12.0), (2, 0.4, *ROT3D, 90.0, 45.0, 18.0)])
    g_sg3d = ["30  1.666667  3.333333", "30  1.666667  3.333333", "6  3.333333  6.666667"]
    for cid, nsim, seed, desc in [("sgsim_3d_1real", 1, 69069, "1 realization"),
                                  ("sgsim_3d_100real", 100, 69069,
                                   "100 realizations (stored as summary statistics; first realization equals sgsim_3d_1real)")]:
        cs.append(C(cid, "sgsim",
                    f"pts3d.dat, transform (tails: linear to 0 and 25), SK, 30x30x6 grid over 100x100x40, rotated model (30/20/10, anis 0.5/0.2), "
                    f"search ellipsoid = model; {desc}",
                    sgsim("pts3d.dat", "1  2  3  4  0  0", nsim, g_sg3d, seed, "0  16", "16", "90.0  45.0  18.0",
                          "30.0  20.0  10.0", "0  0.0", sg3d_model, zlim="0.0  25.0", utail="1  25.0"),
                    [PTS3D], ["sgsim.out", "sgsim.trn"], ["simulation", "3d"],
                    summary={"kind": "realizations", "file": "sgsim.out", "nxyz": 30 * 30 * 6, "nsim": nsim}))

    # --- sisim ----------------------------------------------------------------
    def sisim(nsim, seed, mik, ktype, struct):
        return par("SISIM", [
            ("1", "1=continuous(cdf), 0=categorical(pdf)"), ("5", "number thresholds/categories"),
            (IK_THRESH, "thresholds / categories"), (IK_CDF, "global cdf / pdf"),
            ("cluster.dat", "file with data"), ("1  2  0  3", "columns for X,Y,Z, and variable"),
            ("nosoft.dat", "file with soft indicator input"), ("1  2  0  3  4  5  6  7", "columns for X,Y,Z, and indicators"),
            ("0", "Markov-Bayes simulation (0=no,1=yes)"), ("0.61  0.54  0.56  0.53  0.29", "calibration B(z) values"),
            ("-1.0e21  1.0e21", "trimming limits"), ("0.0  60.0", "minimum and maximum data value"),
            ("1  0.0", "lower tail option and parameter"), ("1  1.0", "middle option and parameter"),
            ("4  1.5", "upper tail option and parameter"), ("cluster.dat", "file with tabulated values"),
            ("3  5", "columns for variable, weight"), ("0", "debugging level: 0,1,2,3"),
            ("sisim.dbg", "file for debugging output"), ("sisim.out", "file for simulation output"),
            (str(nsim), "number of realizations"), ("50  0.5  1.0", "nx,xmn,xsiz"), ("50  0.5  1.0", "ny,ymn,ysiz"),
            ("1  0.5  1.0", "nz,zmn,zsiz"), (str(seed), "random number seed"),
            ("12", "maximum original data for each kriging"), ("12", "maximum previous nodes for each kriging"),
            ("1", "maximum soft indicator nodes for kriging"), ("1", "assign data to nodes? (0=no,1=yes)"),
            ("1  3", "multiple grid search? (0=no,1=yes),num"), ("0", "maximum per octant (0=not used)"),
            ("25.0  25.0  25.0", "maximum search radii"), ("0.0  0.0  0.0", "angles for search ellipsoid"),
            (mik, "0=full IK, 1=median approx. (cutoff)"), (ktype, "0=SK, 1=OK")] + ik_varios(5, 0.1, struct))
    cs.append(C("sisim_full_sk", "sisim",
                "cluster.dat, 5 thresholds, full IK, SK, tabulated tails from cluster.dat with weights; 50x50; 1 realization",
                sisim(1, 69069, "0  2.5", "0", (1, 0.9, 0, 0, 0, 15.0, 15.0, 15.0)), [CLUSTER], ["sisim.out"],
                ["simulation", "indicator"]))
    cs.append(C("sisim_median_5real", "sisim", "As sisim_full_sk with median IK (cutoff 2.5) and 5 realizations, seed 112063",
                sisim(5, 112063, "1  2.5", "0", (1, 0.9, 0, 0, 0, 15.0, 15.0, 15.0)), [CLUSTER], ["sisim.out"],
                ["simulation", "indicator"]))

    # --- postsim --------------------------------------------------------------
    for opt, p, desc in [("1  0.0", "etype", "E-type mean and conditional variance"),
                         ("2  2.5", "prob", "probability and mean above/below threshold 2.5"),
                         ("3  0.9", "quantile", "z-value of the 0.9 quantile"),
                         ("4  0.8", "interval", "symmetric 80% probability interval")]:
        cs.append(C(f"postsim_{p}", "postsim", f"sgsim_2d_10real realizations, option {opt.split()[0]}: {desc}",
                    par("POSTSIM", [("sgsim.out", "file with simulated realizations"), ("10", "number of realizations"),
                                    ("-1.0e21  1.0e21", "trimming limits"), ("25  25  1", "nx, ny, nz"),
                                    ("postsim.out", "file for output array(s)"), (opt, "output option, output parameter")]),
                    [("sgsim.out", "case:sgsim_2d_10real/sgsim.out")], ["postsim.out"], ["post-processing"]))

    # --- lusim ----------------------------------------------------------------
    cs.append(C("lusim_2d", "lusim",
                "Normal scores of cluster.dat (nscore_cluster_wt output, column 6), 10x10 grid of 5.0, 5 realizations",
                par("LUSIM", [("nscore.out", "file with data"), ("1  2  0  6", "columns for X,Y,Z, normal scores"),
                              ("-1.0e21  1.0e21", "trimming limits"), ("0", "debugging level: 0,1,2,3"),
                              ("lusim.dbg", "file for debugging output"), ("lusim.out", "file for realization(s)"),
                              ("5", "number of realizations"), ("10  2.5  5.0", "nx,xmn,xsiz"),
                              ("10  2.5  5.0", "ny,ymn,ysiz"), ("1  0.5  1.0", "nz,zmn,zsiz"),
                              ("69069", "random number seed")] +
                    vario(0.15, [(1, 0.85, 0.0, 0.0, 0.0, 15.0, 15.0, 15.0)])),
                [("nscore.out", "case:nscore_cluster_wt/nscore.out")], ["lusim.out"], ["simulation"]))
    return cs


# ---------------------------------------------------------------------------
# Synthetic inputs (tests/data/gslib)
# ---------------------------------------------------------------------------
def _rot(az, dip):
    """Unit vectors (major, minor, vertical) for azimuth az (cw from N) and dip
    (positive up), plunge 0."""
    a, d = math.radians(az), math.radians(dip)
    major = (math.sin(a) * math.cos(d), math.cos(a) * math.cos(d), math.sin(d))
    minor = (math.cos(a), -math.sin(a), 0.0)
    vert = (-math.sin(a) * math.sin(d), -math.cos(a) * math.sin(d), math.cos(d))
    return major, minor, vert


def _field(x, y, z):
    major, minor, vert = _rot(30.0, 20.0)
    u = x * major[0] + y * major[1] + z * major[2]
    v = x * minor[0] + y * minor[1] + z * minor[2]
    w = x * vert[0] + y * vert[1] + z * vert[2]
    return (10.0 + 3.0 * math.cos(2 * math.pi * u / 70.0) + 2.0 * math.sin(2 * math.pi * v / 30.0)
            + 1.5 * math.cos(2 * math.pi * w / 12.0))


def _write(path: Path, text: str) -> None:
    path.write_bytes(text.encode("ascii"))


def make_inputs() -> None:
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    rng = random.Random(20261228)

    # pts3d.dat: 14 vertical and 4 inclined drillholes in 100 x 100 x 40.
    rows = []
    for h in range(18):
        x0, y0 = rng.uniform(5, 95), rng.uniform(5, 95)
        if h < 14:
            dx, dy, dz = 0.0, 0.0, 1.0
        else:
            az = rng.uniform(0, 360)
            dx, dy, dz = 0.5 * math.sin(math.radians(az)), 0.5 * math.cos(math.radians(az)), math.sqrt(0.75)
        for k in range(20):
            t = 1.0 + 2.0 * k
            x, y, z = x0 + dx * t, y0 + dy * t, dz * t
            v = _field(x, y, z) + rng.gauss(0.0, 0.4)
            rows.append(f"{x:9.3f} {y:9.3f} {z:8.3f} {v:9.4f} {h + 1:3d}")
    _write(DATA_DIR / "pts3d.dat",
           "Synthetic 3D drillholes: rotated periodic field (az 30, dip 20) + noise\n5\nX\nY\nZ\nvalue\nhole\n"
           + "\n".join(rows) + "\n")

    # grid3d.dat: the noise-free field on a 20 x 20 x 5 grid (GSLIB order).
    vals = []
    for iz in range(5):
        for iy in range(20):
            for ix in range(20):
                vals.append(f"{_field(2.5 + 5.0 * ix, 2.5 + 5.0 * iy, 2.0 + 4.0 * iz):.4f}")
    _write(DATA_DIR / "grid3d.dat",
           "Synthetic field on a 20x20x5 grid (xmn 2.5 xsiz 5, ymn 2.5 ysiz 5, zmn 2 zsiz 4)\n1\nvalue\n"
           + "\n".join(vals) + "\n")

    # dipcheck.dat: sheared lattice p = 2i ex + 2j d + 1.5k n with
    # d = (0, cos30, sin30) (dipping up to the north, z up) and n normal to d
    # in the y-z plane; the value depends on k only.
    c, s = math.cos(math.radians(30)), math.sin(math.radians(30))
    layer = [3.1, 7.4, 1.2, 9.8, 4.4, 6.0, 2.7, 8.3]
    rows = []
    for k in range(8):
        for j in range(10):
            for i in range(6):
                x = 2.0 * i
                y = 2.0 * j * c - 1.5 * k * s
                z = 2.0 * j * s + 1.5 * k * c
                rows.append(f"{x:8.4f} {y:9.4f} {z:9.4f} {layer[k]:5.2f}")
    _write(DATA_DIR / "dipcheck.dat",
           "Dip-sign check: constant along (0,cos30,+sin30), z up; varies across\n4\nX\nY\nZ\nvalue\n"
           + "\n".join(rows) + "\n")

    # gauss.dat: standard normal values, sorted, incl. both tails beyond the table.
    g = sorted(rng.gauss(0.0, 1.0) for _ in range(300)) + [-3.5, -3.0, 3.0, 3.5]
    _write(DATA_DIR / "gauss.dat", "Standard normal values for back-transformation\n1\nnscore\n"
           + "\n".join(f"{v:.5f}" for v in g) + "\n")
    make_ked_inputs()
    print(f"inputs written to {DATA_DIR}")


def _drift2d(x, y):
    """Smooth external drift of the kt3d KED / LVM cases (services M10)."""
    return 10.0 + 0.15 * x + 0.1 * y + 2.0 * math.sin(x / 8.0) * math.cos(y / 10.0)


def make_ked_inputs() -> None:
    """ked2d.dat (80 points: X Y value drift mean) and drift2d.dat (drift and mean on
    the 25x25 grid of 2.0 from 1.0). value = 3 + 0.8 drift + a smooth residual + noise;
    mean = 3 + 0.8 drift. Its own random stream, so the other inputs do not change."""
    rng = random.Random(20261229)
    rows = []
    for _ in range(80):
        x, y = round(rng.uniform(0.0, 50.0), 3), round(rng.uniform(0.0, 50.0), 3)
        d = round(_drift2d(x, y), 4)
        v = 3.0 + 0.8 * d + 1.5 * math.sin(x / 5.0) * math.cos(y / 7.0) + rng.gauss(0.0, 0.3)
        rows.append(f"{x:8.3f} {y:8.3f} {v:9.4f} {d:9.4f} {3.0 + 0.8 * d:9.4f}")
    _write(DATA_DIR / "ked2d.dat", "External drift test data: value = 3 + 0.8 drift + residual\n5\nX\nY\nvalue\n"
           "drift\nmean\n" + "\n".join(rows) + "\n")
    vals = []
    for iy in range(25):
        for ix in range(25):
            d = round(_drift2d(1.0 + 2.0 * ix, 1.0 + 2.0 * iy), 4)
            vals.append(f"{d:.4f} {3.0 + 0.8 * d:.4f}")
    _write(DATA_DIR / "drift2d.dat", "Drift and local mean on 25x25 nodes (xmn 1 xsiz 2, ymn 1 ysiz 2)\n2\ndrift\n"
           "mean\n" + "\n".join(vals) + "\n")


# ---------------------------------------------------------------------------
# Running
# ---------------------------------------------------------------------------
def sha256_bytes(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def sha256_file(p: Path) -> str:
    return sha256_bytes(p.read_bytes())


def lf(b: bytes) -> bytes:
    return b.replace(b"\r\n", b"\n")


def rel(p: Path) -> str:
    return p.resolve().relative_to(REPO).as_posix()


def resolve_input(source: str, produced: dict[str, dict[str, bytes]] | None) -> tuple[bytes, Path | None]:
    kind, _, ref = source.partition(":")
    if kind == "data":
        p = DATA_DIR / ref
    elif kind == "gslib":
        p = GSLIB_DIR / ref
    elif kind == "case":
        cid, _, name = ref.partition("/")
        if produced is not None:
            return produced[cid][name], ORACLE_DIR / cid / name
        p = ORACLE_DIR / cid / name
    else:
        raise ValueError(f"bad input source {source!r}")
    return p.read_bytes(), p


def exe_path(bindir: Path, program: str) -> Path:
    for name in (program + ".exe", program):
        p = bindir / name
        if p.is_file():
            return p
    raise FileNotFoundError(f"{program} not found in {bindir}")


def run_case(case: dict, bindir: Path, produced: dict | None, workroot: Path, tag: str) -> dict[str, bytes]:
    d = workroot / f"{case['id']}.{tag}"
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    for name, src in case["inputs"]:
        data, _ = resolve_input(src, produced)
        (d / name).write_bytes(data)
    parname = case["program"] + ".par"
    (d / parname).write_bytes(case["par"].encode("ascii"))
    proc = subprocess.run([str(exe_path(bindir, case["program"]))], input=parname + "\n", cwd=d,
                          capture_output=True, text=True, timeout=1800)
    out = {}
    for name in case["outputs"]:
        f = d / name
        if not f.is_file() or f.stat().st_size == 0:
            tail = "\n".join((proc.stdout + proc.stderr).splitlines()[-15:])
            raise RuntimeError(f"{case['id']}: output {name} missing or empty (exit {proc.returncode})\n{tail}")
        out[name] = lf(f.read_bytes())
    shutil.rmtree(d, ignore_errors=True)
    return out


def read_geoeas_values(b: bytes, column: int = 0) -> list[float]:
    lines = b.decode("ascii", "replace").split("\n")
    nvar = int(lines[1].split()[0])
    vals = []
    for ln in lines[2 + nvar:]:
        t = ln.split()
        if t:
            vals.append(float(t[column]))
    return vals


def _numeric_row(line: str) -> bool:
    t = line.split()
    return bool(t) and all(_NUM.match(x) for x in t)


def validate_output(name: str, b: bytes) -> str | None:
    """Structural check of a stored output: GeoEAS (title, nvar, names,
    numeric rows with nvar columns), or the direction-block layout of gamv.out
    and vmodel.var (header lines, then numeric rows)."""
    lines = [ln for ln in b.decode("ascii", "replace").split("\n") if ln.strip()]
    if name.endswith(".trn"):  # nscore/sgsim transformation table: two numeric columns
        bad = [ln for ln in lines if not (_numeric_row(ln) and len(ln.split()) == 2)]
        return f"bad table row {bad[0]!r}" if bad else None
    if name in ("gamv.out", "vmodel.var"):
        if not lines or _numeric_row(lines[0]):
            return "missing direction header"
        bad = [ln for ln in lines if not _numeric_row(ln) and "irection" not in ln]
        return f"unexpected line {bad[0]!r}" if bad else None
    if len(lines) < 3:
        return "too short for GeoEAS"
    first = lines[1].split()
    if not first or not first[0].isdigit():
        return "line 2 is not the GeoEAS variable count"
    nvar = int(first[0])
    rows = lines[2 + nvar:]
    if not rows:
        return "no data rows"
    for ln in rows:
        if not _numeric_row(ln) or len(ln.split()) != nvar:
            return f"bad data row {ln!r} (expected {nvar} numeric columns)"
    return None


def _q(sorted_vals: list[float], p: float) -> float:
    i = min(len(sorted_vals) - 1, max(0, int(math.floor(p * (len(sorted_vals) - 1) + 0.5))))
    return sorted_vals[i]


def _stats(v: list[float]) -> dict:
    n = len(v)
    m = math.fsum(v) / n
    var = math.fsum((x - m) ** 2 for x in v) / n
    s = sorted(v)
    r = lambda x: float(f"{x:.10g}")  # noqa: E731
    return {"n": n, "mean": r(m), "variance": r(var), "min": r(s[0]), "max": r(s[-1]),
            **{f"p{int(p * 100):02d}": r(_q(s, p)) for p in (0.05, 0.25, 0.5, 0.75, 0.95)}}


def summarize(case: dict, out: dict[str, bytes]) -> bytes:
    sm = case["summary"]
    vals = read_geoeas_values(out[sm["file"]])
    nxyz, nsim = sm["nxyz"], sm["nsim"]
    if len(vals) != nxyz * nsim:
        raise RuntimeError(f"{case['id']}: expected {nxyz * nsim} values, got {len(vals)}")
    reals = [vals[i * nxyz:(i + 1) * nxyz] for i in range(nsim)]
    node_mean = [math.fsum(r[k] for r in reals) / nsim for k in range(nxyz)]
    node_var = [math.fsum((r[k] - node_mean[k]) ** 2 for r in reals) / nsim for k in range(nxyz)]
    doc = {"format": "gw-gslib-oracle-summary", "version": 1, "case": case["id"], "file": sm["file"],
           "nxyz": nxyz, "nsim": nsim,
           "note": "Statistics of the printed values (float64). Quantiles: nearest rank. Variances: population.",
           "all": _stats(vals),
           "realizations": [_stats(r) for r in reals],
           "etype": {"mean": _stats(node_mean), "variance": _stats(node_var)},
           "first_values": reals[0][:20]}
    return (json.dumps(doc, indent=1) + "\n").encode("ascii")


def run_all(bindir: Path, only: set[str] | None, runs: int) -> tuple[dict, dict]:
    produced: dict[str, dict[str, bytes]] = {}
    summaries: dict[str, bytes] = {}
    with tempfile.TemporaryDirectory(prefix="gwo") as tmp:
        for case in cases():
            if only and case["id"] not in only and not any(
                    s.startswith("case:" + case["id"] + "/") for c in cases() if c["id"] in only for _, s in c["inputs"]):
                continue
            results = [run_case(case, bindir, produced, Path(tmp), f"r{i}") for i in range(runs)]
            for i in range(1, runs):
                for name in case["outputs"]:
                    if results[i][name] != results[0][name]:
                        raise RuntimeError(f"{case['id']}: {name} differs between run 1 and run {i + 1} (not deterministic)")
            produced[case["id"]] = results[0]
            if case["summary"]:
                summaries[case["id"]] = summarize(case, results[0])
            print(f"  {case['id']:<26} {case['program']:<8} ok ({runs} identical runs)")
    return produced, summaries


def git(*args) -> str:
    try:
        return subprocess.run(["git", "-c", "safe.directory=*", *args], cwd=REPO, capture_output=True,
                              text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def cmd_generate(a) -> int:
    bindir = Path(a.bin)
    build = json.loads((bindir / "gslib_build.json").read_text(encoding="utf-8"))
    print(f"GSLIB build: {build['compiler']['id']} {build['compiler']['version']} {' '.join(build['fflags'])}")
    produced, summaries = run_all(bindir, None, a.runs)
    if ORACLE_DIR.exists():
        for p in ORACLE_DIR.iterdir():
            if p.is_dir():
                shutil.rmtree(p)
    ORACLE_DIR.mkdir(parents=True, exist_ok=True)
    entries = []
    for case in cases():
        cdir = ORACLE_DIR / case["id"]
        cdir.mkdir()
        parfile = cdir / (case["program"] + ".par")
        parfile.write_bytes(case["par"].encode("ascii"))
        inputs = []
        for name, src in case["inputs"]:
            data, path = resolve_input(src, produced)
            inputs.append({"name": name, "source": src, "path": rel(path), "sha256": sha256_bytes(data)})
        outputs = []
        for name in case["outputs"]:
            b = produced[case["id"]][name]
            stored = len(b) <= SIZE_LIMIT
            e = {"name": name, "sha256": sha256_bytes(b), "bytes": len(b), "stored": stored}
            if stored:
                (cdir / name).write_bytes(b)
                e["path"] = rel(cdir / name)
            outputs.append(e)
        entry = {"id": case["id"], "program": case["program"], "description": case["description"],
                 "tags": case["tags"], "stdin": case["program"] + ".par",
                 "par": {"path": rel(parfile), "sha256": sha256_file(parfile)},
                 "inputs": inputs, "outputs": outputs}
        if case["id"] in summaries:
            sp = cdir / "summary.json"
            sp.write_bytes(summaries[case["id"]])
            entry["summary"] = {"path": rel(sp), "sha256": sha256_file(sp)}
        entries.append(entry)
    tree = git("rev-parse", "HEAD:third_party/gslib")
    dirty = bool(git("status", "--porcelain", "--", "third_party/gslib"))
    manifest = {
        "format": FORMAT, "version": VERSION,
        "generator": "tools/generate_gslib_oracle.py",
        "gslib_build": build,
        "gslib_source_tree": {"git_tree": tree, "dirty": dirty},
        "os": f"{platform.system()} {platform.release()} {platform.machine()}",
        "line_endings": "LF (normalised; sha256 of stored bytes)",
        "size_limit_bytes": SIZE_LIMIT,
        "determinism": {"runs": a.runs, "identical": True},
        "cases": entries,
    }
    MANIFEST.write_bytes((json.dumps(manifest, indent=2) + "\n").encode("ascii"))
    total = sum(p.stat().st_size for p in ORACLE_DIR.rglob("*") if p.is_file())
    print(f"{len(entries)} cases, {total / 1024:.0f} KiB written to {rel(ORACLE_DIR)}")
    if dirty:
        print("warning: third_party/gslib has uncommitted changes", file=sys.stderr)
    return 0


def load_manifest() -> dict:
    m = json.loads(MANIFEST.read_text(encoding="utf-8"))
    if m.get("format") != FORMAT or m.get("version") != VERSION:
        raise ValueError(f"unexpected manifest format {m.get('format')!r} v{m.get('version')!r}")
    for key in ("gslib_build", "cases", "determinism"):
        if key not in m:
            raise ValueError(f"manifest lacks {key!r}")
    return m


def cmd_check(a) -> int:
    m = load_manifest()
    errors = []

    def chk(path: str, sha: str, what: str):
        p = REPO / path
        if not p.is_file():
            errors.append(f"{what}: {path} missing")
        elif sha256_file(p) != sha:
            errors.append(f"{what}: {path} sha256 mismatch")

    ids = {c["id"] for c in cases()}
    seen = set()
    for c in m["cases"]:
        cid = c["id"]
        if cid in seen:
            errors.append(f"duplicate case {cid}")
        seen.add(cid)
        chk(c["par"]["path"], c["par"]["sha256"], f"{cid} par")
        for i in c["inputs"]:
            chk(i["path"], i["sha256"], f"{cid} input {i['name']}")
        for o in c["outputs"]:
            if o["stored"]:
                chk(o["path"], o["sha256"], f"{cid} output {o['name']}")
                if (REPO / o["path"]).is_file():
                    why = validate_output(o["name"], (REPO / o["path"]).read_bytes())
                    if why:
                        errors.append(f"{cid} output {o['name']}: {why}")
            elif "summary" not in c:
                errors.append(f"{cid}: output {o['name']} not stored and no summary")
        if "summary" in c:
            chk(c["summary"]["path"], c["summary"]["sha256"], f"{cid} summary")
            json.loads((REPO / c["summary"]["path"]).read_text(encoding="utf-8"))
        # the committed .par must be what the generator would write
        gen = next((g for g in cases() if g["id"] == cid), None)
        if gen is None:
            errors.append(f"{cid}: in the manifest but not defined in the generator")
        elif sha256_bytes(gen["par"].encode("ascii")) != c["par"]["sha256"]:
            errors.append(f"{cid}: generator .par differs from the fixture (regenerate)")
    for cid in sorted(ids - seen):
        errors.append(f"{cid}: defined in the generator but missing from the manifest")
    for e in errors:
        print(f"oracle: {e}", file=sys.stderr)
    print(f"oracle: {len(m['cases'])} cases, {len(errors)} problems")
    return 1 if errors else 0


_NUM = re.compile(r"^[+-]?(\d+\.?\d*|\.\d+)([eEdD][+-]?\d+)?$")


def _ulp(tok: str) -> float:
    """One unit in the last printed digit of a numeric token."""
    m = re.match(r"^[+-]?(\d*)\.?(\d*)(?:[eEdD]([+-]?\d+))?$", tok)
    dec = len(m.group(2)) if m and m.group(2) else 0
    e = int(m.group(3)) if m and m.group(3) else 0
    return 10.0 ** (e - dec)


def compare_print_precision(a: bytes, b: bytes, line_rtol: float = 0.0) -> str | None:
    """Same lines, numbers within one unit in the last printed digit, or (line_rtol
    > 0, another compiler than the oracle's) within line_rtol times the largest
    absolute number on the oracle line."""
    la, lb = a.decode("ascii", "replace").split("\n"), b.decode("ascii", "replace").split("\n")
    if len(la) != len(lb):
        return f"line count {len(la)} vs {len(lb)}"
    for n, (x, y) in enumerate(zip(la, lb), 1):
        if x == y:
            continue
        tx, ty = x.split(), y.split()
        if len(tx) != len(ty):
            return f"line {n}: {x!r} vs {y!r}"
        line_max = max((abs(float(t.replace("D", "E").replace("d", "e"))) for t in ty if _NUM.match(t)), default=0.0)
        for s, t in zip(tx, ty):
            if s == t:
                continue
            if not (_NUM.match(s) and _NUM.match(t)):
                return f"line {n}: {x!r} vs {y!r}"
            fs, ft = float(s.replace("D", "E").replace("d", "e")), float(t.replace("D", "E").replace("d", "e"))
            if abs(fs - ft) > max(1.0001 * max(_ulp(s), _ulp(t)), line_rtol * line_max):
                return f"line {n}: {x!r} vs {y!r}"
    return None


# Tolerances of `live --print-precision` when the GSLIB under test was built by
# another compiler than the oracle (gslib_build.json compiler id); see
# tests/oracle/README.md. gfortran 13 -O2 vs ifx 2025.3 /O2: largest observed
# 6.3e-4 (sgsim_2d_10real) and 1.6e-4 (sgsim_3d_100real summaries, 4 decimals).
CROSS_COMPILER_LINE_RTOL = 1e-3
CROSS_COMPILER_SUMMARY_RTOL = 1e-3


def compare_summaries(x, y, path: str = "", rtol: float = 1e-4) -> str | None:
    """Compare two summary documents; numbers within a relative tolerance."""
    if isinstance(x, dict) and isinstance(y, dict):
        if x.keys() != y.keys():
            return f"summary keys differ at {path or '/'}"
        for k in x:
            why = compare_summaries(x[k], y[k], f"{path}/{k}", rtol)
            if why:
                return why
        return None
    if isinstance(x, list) and isinstance(y, list):
        if len(x) != len(y):
            return f"summary list length differs at {path}"
        for i, (u, v) in enumerate(zip(x, y)):
            why = compare_summaries(u, v, f"{path}[{i}]", rtol)
            if why:
                return why
        return None
    if isinstance(x, (int, float)) and isinstance(y, (int, float)):
        if abs(x - y) <= rtol * max(1.0, abs(x), abs(y)):
            return None
        return f"summary {path}: {x} vs {y}"
    return None if x == y else f"summary {path}: {x!r} vs {y!r}"


def cmd_live(a) -> int:
    if not a.bin or not Path(a.bin).is_dir() or not any(Path(a.bin).iterdir()):
        print("oracle live: no GSLIB runtime directory, skipped")
        return SKIP
    m = load_manifest()
    # Another compiler than the one that wrote the oracle (gfortran vs ifx):
    # single-precision results differ in rounding, which sequential simulation
    # and E[x^2]-E[x]^2 variances amplify (tests/oracle/README.md, "Other compilers").
    line_rtol, summary_rtol = 0.0, 1e-4
    if a.print_precision:
        try:
            built = json.loads((Path(a.bin) / "gslib_build.json").read_text(encoding="utf-8"))["compiler"]["id"]
        except (OSError, KeyError, ValueError):
            built = None
        oracle = m["gslib_build"]["compiler"]["id"]
        if built != oracle:
            line_rtol, summary_rtol = CROSS_COMPILER_LINE_RTOL, CROSS_COMPILER_SUMMARY_RTOL
            print(f"oracle live: GSLIB built with {built}, oracle with {oracle}: numbers may also differ by "
                  f"{line_rtol:g} x the largest value on their line, summaries by {summary_rtol:g} relative")
    produced, summaries = run_all(Path(a.bin), None, a.runs)
    errors = []
    for c in m["cases"]:
        for o in c["outputs"]:
            got = produced[c["id"]][o["name"]]
            if sha256_bytes(got) == o["sha256"]:
                continue
            why = "sha256 differs"
            if a.print_precision and o["stored"]:
                why = compare_print_precision(got, (REPO / o["path"]).read_bytes(), line_rtol)
            elif a.print_precision and "summary" in c and c["id"] in summaries:
                why = compare_summaries(json.loads(summaries[c["id"]]),
                                        json.loads((REPO / c["summary"]["path"]).read_text(encoding="utf-8")),
                                        rtol=summary_rtol)
            if why is None:
                continue
            errors.append(f"{c['id']} {o['name']}: {why}")
    for e in errors:
        print(f"oracle live: {e}", file=sys.stderr)
    print(f"oracle live: {len(m['cases'])} cases, {len(errors)} differences")
    return 1 if errors else 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("make-inputs")
    g = sub.add_parser("generate")
    g.add_argument("--bin", required=True, help="directory with the GSLIB executables and gslib_build.json")
    g.add_argument("--runs", type=int, default=2, help="runs per case for the determinism check (default 2)")
    sub.add_parser("check")
    lv = sub.add_parser("live")
    lv.add_argument("--bin", default="", help="GSLIB runtime directory (empty: skip, exit 77)")
    lv.add_argument("--runs", type=int, default=1)
    lv.add_argument("--print-precision", action="store_true",
                    help="accept differences of one unit in the last printed digit (cross-platform gate)")
    a = ap.parse_args()
    if a.cmd == "make-inputs":
        make_inputs()
        return 0
    return {"generate": cmd_generate, "check": cmd_check, "live": cmd_live}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
