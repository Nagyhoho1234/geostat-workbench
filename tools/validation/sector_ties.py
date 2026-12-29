"""V-F3 (docs/validation/findings.md): can a deterministic tie rule reproduce Surfer's 8-sector search?

    "C:\\Program Files\\Python312\\python.exe" tools/validation/sector_ties.py [--surfer-runs DIR]

Reads the stored Surfer grid of w4_search_diablo11_oct_M (Diablo 11 x 11, spherical 30000/6000,
micro nugget 2000, 8 sectors, 1 datum per sector, max 8); never starts Surfer. For each candidate
rule the ordinary-kriging grid is recomputed in numpy and the nodes within 1e-6 of Surfer are counted
(121 = a rule that explains Surfer). Result (decision D48): Gridding Studio's floating-point rule and
the exact half-open rule [k 45 deg, (k+1) 45 deg) both give 113/121; the best tested rule (angle from
asin) gives 116/121, none gives 121. The
datum that decides the 8 other nodes is the Mt Diablo summit, exactly on a 45/135/315 deg diagonal of
those nodes; Surfer puts it on either side of the diagonal depending on the distance (750 m behaves
unlike 250/500/1000/1250 m), and not point-symmetrically (45 vs 225 deg).
"""
from __future__ import annotations

import argparse
import math
import sys

import numpy as np

HARNESS = r"C:\gridding\surfer-compare"
sys.path.insert(0, HARNESS)
from harness import spec  # noqa: E402
from harness.grd import read_grd  # noqa: E402

DIABLO = {"file": HARNESS + r"\data\Diablo Example.dat", "xcol": 1, "ycol": 2, "zcol": 3}
XS = 594349.168 + np.arange(11) * 250.0
YS = 4191779.835 + np.arange(11) * 250.0


def cov(h):
    r = np.minimum(h / 6000.0, 1.0)
    return np.where(h > 0, 30000.0 * (1 - (1.5 * r - 0.5 * r ** 3)), 30000.0 + 2000.0)


def ok(p, x, y):
    n = len(p)
    d = np.hypot(p[:, None, 0] - p[None, :, 0], p[:, None, 1] - p[None, :, 1])
    k = np.ones((n + 1, n + 1))
    k[:n, :n] = cov(d)
    k[n, n] = 0
    r = np.ones(n + 1)
    r[:n] = cov(np.hypot(p[:, 0] - x, p[:, 1] - y))
    return np.linalg.solve(k, r)[:n] @ p[:, 2]


def on_boundary(dx, dy):
    return (dx != 0 or dy != 0) and (dx == 0 or dy == 0 or abs(dx) == abs(dy))


def exact_angle_sector(dx, dy, upper_closed):
    a = math.degrees(math.atan2(dy, dx)) % 360.0
    k = int(round(a / 45.0)) % 8
    return (k - 1) % 8 if upper_closed else k


def rule_gs(dx, dy):                 # Gridding Studio ellipse_sector_of, angle 0, ratio 1
    a = math.atan2(dy, dx)
    if a < 0:
        a += 2 * math.pi
    return min(int(a / (2 * math.pi) * 8), 7)


def rule_halfopen(upper_closed):
    def f(dx, dy):
        return exact_angle_sector(dx, dy, upper_closed) if on_boundary(dx, dy) else rule_gs(dx, dy)
    return f


def rule_rotated(phi_deg):           # sectors measured in a frame rotated by phi (rounding of cos/sin)
    def f(dx, dy):
        p = math.radians(phi_deg)
        lx, ly = math.cos(p) * dx + math.sin(p) * dy, -math.sin(p) * dx + math.cos(p) * dy
        return rule_gs(lx, ly)
    return f


def rule_trig(kind):                 # angle from asin / acos / atan instead of atan2
    def f(dx, dy):
        h = math.hypot(dx, dy)
        if h == 0:
            return 0
        if kind == "asin":
            a = math.asin(dy / h)
            a = a if dx >= 0 else math.pi - a
        elif kind == "acos":
            a = math.acos(dx / h)
            a = a if dy >= 0 else 2 * math.pi - a
        else:
            a = math.atan(dy / dx) if dx != 0 else math.copysign(math.pi / 2, dy)
            a = a + math.pi if dx < 0 else a
        return int((a % (2 * math.pi)) / (math.pi / 4)) % 8
    return f


def rule_float32(dx, dy):
    return rule_gs(float(np.float32(dx)), float(np.float32(dy)))


def count(pts, S, rule):
    good = 0
    for r, y in enumerate(YS):
        for c, x in enumerate(XS):
            dx, dy = pts[:, 0] - x, pts[:, 1] - y
            sec = [rule(a, b) for a, b in zip(dx, dy)]
            taken, sel = set(), []
            for k in np.argsort(np.hypot(dx, dy), kind="stable"):
                if sec[k] not in taken:
                    taken.add(sec[k])
                    sel.append(k)
            good += abs(ok(pts[np.array(sel[:8])], x, y) - S[r, c]) <= 1e-6
    return good


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--surfer-runs", default=r"C:\gw\build\wsv\surfer-runs")
    a = ap.parse_args()
    pts = spec.read_xyz(DIABLO)
    S = read_grd(a.surfer_runs + r"\w4_search_diablo11_oct_M\surfer.grd").z
    rules = {"Gridding Studio (atan2, floor)": rule_gs,
             "exact [k45, (k+1)45)": rule_halfopen(False),
             "exact (k45, (k+1)45]": rule_halfopen(True),
             "float32 offsets": rule_float32,
             "asin angle": rule_trig("asin"), "acos angle": rule_trig("acos"), "atan angle": rule_trig("atan")}
    for phi in (90, -90, 180, 270, 45, -45):
        rules[f"frame rotated {phi} deg"] = rule_rotated(phi)
    for name, rule in rules.items():
        print(f"{name:34s} {count(pts, S, rule):3d}/121 nodes within 1e-6 of Surfer")
    return 0


if __name__ == "__main__":
    sys.exit(main())
