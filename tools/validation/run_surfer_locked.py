"""Run the Surfer harness (C:\\gridding\\surfer-compare\\surfer_compare.py) under the
single-instance lock (plan §8.6).

    "C:\\Program Files\\Python312\\python.exe" tools/validation/run_surfer_locked.py \
        --out C:\\gw\\build\\wsv\\surfer-runs tools/validation/surfer_cases/*.json

Rules: at most one Surfer instance on this machine. Before starting, the lock file
C:\\gridding\\surfer-compare\\surfer.lock is created; if it (or the plan's
.surfer.lock) already exists while a Surfer.exe process runs, the run is
aborted. The lock is removed afterwards, and any Surfer.exe this run started is
closed (the harness quits Surfer itself; this is the safety net).
"""
from __future__ import annotations

import argparse
import datetime
import os
import subprocess
import sys

HARNESS = r"C:\gridding\surfer-compare"
LOCKS = [os.path.join(HARNESS, "surfer.lock"), os.path.join(HARNESS, ".surfer.lock")]
MY_LOCK = LOCKS[0]


def surfer_pids() -> set[int]:
    r = subprocess.run(["tasklist", "/FI", "IMAGENAME eq Surfer.exe", "/FO", "CSV", "/NH"],
                       capture_output=True, text=True)
    pids = set()
    for line in r.stdout.splitlines():
        parts = [p.strip('"') for p in line.split('","')]
        if len(parts) > 1 and parts[0].lower().startswith("surfer"):
            try:
                pids.add(int(parts[1]))
            except ValueError:
                pass
    return pids


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("specs", nargs="+")
    ap.add_argument("--extra", nargs=argparse.REMAINDER, default=[])
    a = ap.parse_args()

    before = surfer_pids()
    existing = [p for p in LOCKS if os.path.exists(p)]
    if existing and before:
        print(f"ABORT: lock {existing} exists and Surfer.exe is running (pids {sorted(before)})")
        return 3
    if before:
        print(f"ABORT: Surfer.exe already running (pids {sorted(before)}) without a lock; not starting a second one")
        return 3
    if existing:
        print(f"stale lock {existing} without a Surfer process: taking over")
    with open(MY_LOCK, "w", encoding="utf-8") as f:
        f.write(f"geostat-workbench w4/validation, pid {os.getpid()}, "
                f"{datetime.datetime.now().isoformat(timespec='seconds')}\n")
    try:
        cmd = [sys.executable, os.path.join(HARNESS, "surfer_compare.py"), *[os.path.abspath(s) for s in a.specs], "--out", os.path.abspath(a.out), *a.extra]
        print("running:", " ".join(cmd), flush=True)
        rc = subprocess.run(cmd, cwd=HARNESS).returncode
    finally:
        for pid in surfer_pids() - before:
            subprocess.run(["taskkill", "/PID", str(pid), "/F"], capture_output=True)
            print(f"closed leftover Surfer.exe pid {pid}")
        for p in {MY_LOCK, *existing}:   # ours, and stale locks taken over at the start
            if os.path.exists(p):
                os.remove(p)
    return rc


if __name__ == "__main__":
    sys.exit(main())
