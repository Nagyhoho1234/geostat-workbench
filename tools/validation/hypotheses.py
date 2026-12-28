"""numpy checks behind docs/validation/findings.md V-F3, V-F4 and the block-kriging hypotheses.

    "C:\\Program Files\\Python312\\python.exe" tools/validation/hypotheses.py [--surfer-runs DIR]

Reads stored Surfer grids only (harness results and the wave-4 runs); never starts Surfer.
  sector  V-F3: Surfer's 8-sector rule, (k·45°, (k+1)·45°] vs Gridding Studio's [k·45°, (k+1)·45°)
  rbf     V-F4: Surfer multiquadric = MQ + constant (Σw = 0)
  block   block size × quadrature (Gauss-Legendre / regular, 1–7 points per axis) and centre
          shifts that might reproduce Surfer's block kriging (none does)
  vf8     V-F8: Surfer's block weights = 3x3 Gauss-Legendre with corners 25/384 (not 25/324),
          RHS / self-covariance in the variogram form C(0) - sum w gamma, sum(lambda) = 1:
          reproduces the 4 lattice12 block grids (values and std-dev) to ~1e-9
"""
from __future__ import annotations

import argparse
import sys

import numpy as np

HARNESS = r"C:\gridding\surfer-compare"
sys.path.insert(0, HARNESS)
from harness import spec  # noqa: E402
from harness.grd import read_grd  # noqa: E402

DIABLO = {"file": HARNESS + r"\data\Diablo Example.dat", "xcol": 1, "ycol": 2, "zcol": 3}
XS = 594349.168 + np.arange(11) * 250.0
YS = 4191779.835 + np.arange(11) * 250.0


def sph_cov(C, A, nug_at_zero=0.0):
    def cov(h):
        r = np.minimum(h / A, 1.0)
        return np.where(h > 0, C * (1 - (1.5 * r - 0.5 * r ** 3)), C + nug_at_zero)
    return cov


def ok_estimate(p, x, y, cov):
    n = len(p)
    d = np.hypot(p[:, None, 0] - p[None, :, 0], p[:, None, 1] - p[None, :, 1])
    K = np.ones((n + 1, n + 1))
    K[:n, :n] = cov(d)
    K[n, n] = 0
    r = np.ones(n + 1)
    r[:n] = cov(np.hypot(p[:, 0] - x, p[:, 1] - y))
    return np.linalg.solve(K, r)[:n] @ p[:, 2]


def sector_check(runs: str) -> None:
    """GS rule (sector = floor(angle / 45°), angle from atan2) reproduces Surfer except at nodes
    where a datum lies exactly on a sector boundary (|dx| == |dy|); moving that datum to the other
    adjacent sector reproduces Surfer there too: boundary ties are rounded differently."""
    pts = spec.read_xyz(DIABLO)
    S = read_grd(runs + r"\w4_search_diablo11_oct_M\surfer.grd").z
    cov = sph_cov(30000.0, 6000.0, 2000.0)   # micro nugget 2000

    def node(x, y, flip_boundary: bool):
        dx, dy = pts[:, 0] - x, pts[:, 1] - y
        ang = np.degrees(np.arctan2(dy, dx)) % 360.0
        sec = np.floor(ang / 45.0).astype(int)
        if flip_boundary:
            k = int(np.argmin(np.minimum(ang % 45.0, 45.0 - ang % 45.0)))
            sec[k] = (sec[k] + (1 if ang[k] % 45.0 > 22.5 else -1)) % 8
        taken, sel = set(), []
        for k in np.argsort(np.hypot(dx, dy), kind="stable"):
            if sec[k] not in taken:
                taken.add(sec[k])
                sel.append(k)
        return ok_estimate(pts[np.array(sel[:8])], x, y, cov)

    G = np.array([[node(x, y, False) for x in XS] for y in YS])
    bad = np.argwhere(np.abs(G - S) > 1e-6)
    print(f"sector  GS rule: max |numpy - Surfer| = {np.abs(G - S).max():.3e}, nodes within 1e-6: "
          f"{121 - len(bad)}/121")
    for r, c in bad:
        x, y = XS[c], YS[r]
        dx, dy = pts[:, 0] - x, pts[:, 1] - y
        on_diag = int(((np.abs(dx) == np.abs(dy)) & (dx != 0)).sum())
        print(f"          node ({r},{c}): {on_diag} datum on a 45° diagonal; boundary datum in the other "
              f"sector -> |numpy - Surfer| = {abs(node(x, y, True) - S[r, c]):.1e}")


def rbf_check() -> None:
    pts = spec.read_xyz(DIABLO)
    S = read_grd(HARNESS + r"\results\smoke_rbf_mq\surfer.grd").z
    X, Y = np.meshgrid(XS, YS)
    R2 = 250000.0
    phi = lambda h: np.sqrt(h * h + R2)  # noqa: E731
    n = len(pts)
    A = phi(np.hypot(pts[:, None, 0] - pts[None, :, 0], pts[:, None, 1] - pts[None, :, 1]))
    B = phi(np.hypot(X.ravel()[:, None] - pts[None, :, 0], Y.ravel()[:, None] - pts[None, :, 1]))
    w = np.linalg.solve(A, pts[:, 2])
    print(f"rbf     MQ without constant: max |numpy - Surfer| = {np.abs((B @ w).reshape(11, 11) - S).max():.3e}")
    M = np.zeros((n + 1, n + 1))
    M[:n, :n] = A
    M[:n, n] = M[n, :n] = 1.0
    sol = np.linalg.solve(M, np.r_[pts[:, 2], 0.0])
    print(f"rbf     MQ + constant:       max |numpy - Surfer| = "
          f"{np.abs((B @ sol[:n] + sol[n]).reshape(11, 11) - S).max():.3e}")


def block_check() -> None:
    pts = np.array([[0, 0, 10.0], [2, 1, 12.5], [4, 0, 9.0], [1, 3, 14.2], [3, 3, 11.1], [4, 4, 8.3],
                    [2, 2, 13.0], [0.5, 1.6, 11.7], [2.7, 0.4, 10.9], [3.4, 1.8, 12.2], [1.3, 3.7, 13.4],
                    [0.2, 3.9, 12.8]])
    S = read_grd(HARNESS + r"\results\nugx_lat12_block_N0\surfer.grd").z
    cov = sph_cov(3.0, 3.5)
    n = len(pts)
    d = np.hypot(pts[:, None, 0] - pts[None, :, 0], pts[:, None, 1] - pts[None, :, 1])
    K = np.ones((n + 1, n + 1))
    K[:n, :n] = cov(d)
    K[n, n] = 0
    Kinv = np.linalg.inv(K)

    def est(offx, offy, W):
        out = np.zeros((5, 5))
        for r in range(5):
            for c in range(5):
                QX, QY = np.meshgrid(c + offx, r + offy)
                rhs = np.ones(n + 1)
                for i in range(n):
                    rhs[i] = (W * cov(np.hypot(pts[i, 0] - QX, pts[i, 1] - QY))).sum()
                out[r, c] = (Kinv @ rhs)[:n] @ pts[:, 2]
        return out

    best = []
    for kind in ("gauss-legendre", "regular"):
        for nq in range(1, 8):
            for s in np.arange(0.05, 4.01, 0.05):
                if kind == "gauss-legendre":
                    xi, w = np.polynomial.legendre.leggauss(nq)
                    off, w = xi * s / 2, w / 2
                else:
                    off, w = -s / 2 + (np.arange(nq) + 0.5) * s / nq, np.ones(nq) / nq
                best.append((np.abs(est(off, off, np.outer(w, w)) - S).max(), kind, nq, round(float(s), 2)))
    best.sort()
    print("block   best block-size/quadrature candidates (max |numpy - Surfer|, kind, points/axis, block/cell):")
    for b in best[:3]:
        print(f"          {b[0]:.4f}  {b[1]}  {b[2]}  {b[3]}")
    xi, w = np.polynomial.legendre.leggauss(3)
    print(f"          3x3 Gauss-Legendre over one cell (Gridding Studio): "
          f"{np.abs(est(xi / 2, xi / 2, np.outer(w / 2, w / 2)) - S).max():.4f}")


def vf8_check() -> None:
    pts = np.array([[0, 0, 10.0], [2, 1, 12.5], [4, 0, 9.0], [1, 3, 14.2], [3, 3, 11.1], [4, 4, 8.3],
                    [2, 2, 13.0], [0.5, 1.6, 11.7], [2.7, 0.4, 10.9], [3.4, 1.8, 12.2], [1.3, 3.7, 13.4],
                    [0.2, 3.9, 12.8]])
    n = len(pts)
    C0, A = 3.0, 3.5
    a = np.sqrt(0.6) / 2
    qx = np.array([0, a, -a, 0, 0, a, a, -a, -a])
    qy = np.array([0, 0, 0, a, -a, a, -a, a, -a])
    for label, corner in (("Gauss-Legendre 25/324", 25 / 324), ("Surfer 25/384", 25 / 384)):
        w = np.array([64 / 324] + [40 / 324] * 4 + [corner] * 4)
        worst_v = worst_s = 0.0
        for case, (e, m) in {"N0": (0, 0), "E": (1, 0), "M": (0, 1), "EM": (0.5, 0.5)}.items():
            sill = C0 + e + m

            def gamma(h):   # variogram incl. both nuggets, 0 at zero lag
                r = np.minimum(h / A, 1.0)
                return np.where(h > 0, e + m + C0 * (1.5 * r - 0.5 * r ** 3), 0.0)
            d = np.hypot(pts[:, None, 0] - pts[None, :, 0], pts[:, None, 1] - pts[None, :, 1])
            K = np.ones((n + 1, n + 1))
            K[:n, :n] = sill - gamma(d)
            K[n, n] = 0
            Kinv = np.linalg.inv(K)
            dq = np.hypot(qx[:, None] - qx[None, :], qy[:, None] - qy[None, :])
            cbb = sill - (w[:, None] * w[None, :] * gamma(dq)).sum() - e * (w ** 2).sum()
            S = read_grd(HARNESS + rf"\results\nugx_lat12_block_{case}\surfer.grd").z
            Ssd = read_grd(HARNESS + rf"\results\nugx_lat12_block_{case}\surfer_sd.grd").z
            for r in range(5):
                for c in range(5):
                    h = np.hypot(pts[:, 0, None] - c - qx[None, :], pts[:, 1, None] - r - qy[None, :])
                    rhs = np.ones(n + 1)
                    rhs[:n] = sill - (w[None, :] * gamma(h)).sum(1) - e * (w[None, :] * (h == 0)).sum(1)
                    s = Kinv @ rhs
                    worst_v = max(worst_v, abs(s[:n] @ pts[:, 2] - S[r, c]))
                    worst_s = max(worst_s, abs(np.sqrt(max(cbb - s @ rhs, 0.0)) - Ssd[r, c]))
        print(f"vf8     {label:22s}: max |numpy - Surfer| value {worst_v:.2e}, std-dev {worst_s:.2e} (4 cases)")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--surfer-runs", default=r"C:\gw\build\wsv\surfer-runs")
    ap.add_argument("--skip-block", action="store_true")
    a = ap.parse_args()
    sector_check(a.surfer_runs)
    rbf_check()
    if not a.skip_block:
        block_check()
    vf8_check()
    return 0


if __name__ == "__main__":
    sys.exit(main())
