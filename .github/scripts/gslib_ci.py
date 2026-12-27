#!/usr/bin/env python3
"""Configure, build and collect the standalone GSLIB Fortran project in CI.

The Fortran compiler environment must already be active (ifx vars on Windows/Linux,
FC=gfortran on macOS). This script:

  1. configures third_party/gslib with Ninja (Release), forcing every executable into
     <build>/bin through CMAKE_RUNTIME_OUTPUT_DIRECTORY;
  2. builds it;
  3. copies every built program into --out, together with gslib_build.json if the
     project writes one, plus ci_build_info.json (compiler id/version, commit);
  4. checks the number of programs against --expected (docs/plan.md 6.2 gates).

Usage:
  gslib_ci.py --build-dir build/gslib --out gslib-out --expected 49 [-- extra cmake args]
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SRC = REPO / "third_party" / "gslib"
EXE_MAGIC = (b"\x7fELF", b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
NOT_PROGRAMS = (".so", ".dylib", ".a", ".dll", ".lib", ".o", ".obj", ".mod")


def run(cmd: list[str]) -> None:
    print("+ " + " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def is_program(p: Path) -> bool:
    if not p.is_file() or "CMakeFiles" in p.parts:
        return False
    if os.name == "nt":
        return p.suffix.lower() == ".exe"
    if p.suffix in NOT_PROGRAMS or ".so." in p.name or not os.access(p, os.X_OK):
        return False
    with p.open("rb") as fh:
        return fh.read(4) in EXE_MAGIC


def compiler_info(build: Path) -> dict[str, str]:
    info: dict[str, str] = {}
    for f in build.glob("CMakeFiles/*/CMakeFortranCompiler.cmake"):
        text = f.read_text(encoding="utf-8", errors="replace")
        for key in ("CMAKE_Fortran_COMPILER", "CMAKE_Fortran_COMPILER_ID", "CMAKE_Fortran_COMPILER_VERSION"):
            m = re.search(rf'set\({key} "([^"]*)"\)', text)
            if m:
                info[key] = m.group(1)
    return info


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--expected", type=int, default=0, help="required program count (0 = no check)")
    ap.add_argument("cmake_args", nargs="*", help="extra configure arguments (after --)")
    a = ap.parse_args()

    if not (SRC / "CMakeLists.txt").is_file():
        print(f"::error::{SRC / 'CMakeLists.txt'} does not exist")
        return 1

    build = a.build_dir.resolve()
    bindir = build / "bin"
    run(["cmake", "-S", str(SRC), "-B", str(build), "-G", "Ninja",
         "-DCMAKE_BUILD_TYPE=Release",
         f"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY={bindir.as_posix()}",
         *a.cmake_args])
    run(["cmake", "--build", str(build), "--parallel"])

    out = a.out.resolve()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    programs = sorted({p.name: p for p in build.rglob("*") if is_program(p)}.items())
    for name, p in programs:
        shutil.copy2(p, out / name)
    for extra in build.rglob("gslib_build.json"):
        shutil.copy2(extra, out / "gslib_build.json")
        break

    info = {
        "commit": os.environ.get("GITHUB_SHA", ""),
        "runner_os": os.environ.get("RUNNER_OS", ""),
        "programs": [n for n, _ in programs],
        **compiler_info(build),
    }
    (out / "ci_build_info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")

    n = len(programs)
    print(f"gslib: {n} programs collected into {out}")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as fh:
            fh.write(f"### GSLIB ({info.get('CMAKE_Fortran_COMPILER_ID', '?')} "
                     f"{info.get('CMAKE_Fortran_COMPILER_VERSION', '?')})\n\n"
                     f"{n} programs: {', '.join(info['programs'])}\n")
    if a.expected and n != a.expected:
        print(f"::error::expected {a.expected} GSLIB programs, built {n}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
