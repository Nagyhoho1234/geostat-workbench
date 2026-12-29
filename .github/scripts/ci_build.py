#!/usr/bin/env python3
"""Configure, build and test the C++ project from a CMakePresets.json configure preset.

The preset supplies generator, toolchain (vcpkg), compiler flags and cache variables.
CI overrides only the binary directory (so caches and artifacts have a fixed path) and
adds GW_GSLIB_BIN_DIR when a GSLIB artifact is available.

Exit codes: 0 = success or graceful skip (notice printed), non-zero = failure.

Usage:
  ci_build.py --preset msvc-release --build-dir build/ci [--gslib-bin DIR] [--reconfigure]
              [--config Release] [--ctest-args "-LE gslib_live"] [--no-test] [--keep-going]
              [-- extra cmake configure args]

--reconfigure runs the configure step and the build once more after the first build.
When GSLIB is built in-tree (ExternalProject), its bin directory exists only after
the first build, and the live GSLIB tests register only on a configure that sees it
(docs/dev/linux.md, section 4).

--keep-going passes -k 0 to Ninja (every preset uses Ninja), so a failing CI build
reports all compile errors at once instead of stopping at the first one.
"""
from __future__ import annotations

import argparse
import json
import os
import shlex
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def run(cmd: list[str]) -> None:
    print("+ " + " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, cwd=REPO)


def preset_names(presets_file: Path) -> set[str]:
    data = json.loads(presets_file.read_text(encoding="utf-8"))
    return {p["name"] for p in data.get("configurePresets", [])}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--preset", required=True)
    ap.add_argument("--build-dir", required=True, type=Path)
    ap.add_argument("--gslib-bin", type=Path, default=None)
    ap.add_argument("--ctest-args", default="", help="extra ctest arguments, one shell-quoted string")
    ap.add_argument("--config", default="", help="configuration for multi-config generators")
    ap.add_argument("--no-test", action="store_true")
    ap.add_argument("--reconfigure", action="store_true",
                    help="configure and build again after the first build")
    ap.add_argument("--keep-going", action="store_true",
                    help="Ninja -k 0: report every failing target, not only the first")
    ap.add_argument("cmake_args", nargs="*")
    a = ap.parse_args()

    presets = REPO / "CMakePresets.json"
    if not (REPO / "CMakeLists.txt").is_file() or not presets.is_file():
        print("::notice::CMakeLists.txt or CMakePresets.json not present yet; C++ build skipped")
        return 0
    names = preset_names(presets)
    if a.preset not in names:
        print(f"::warning::configure preset '{a.preset}' not in CMakePresets.json "
              f"(have: {', '.join(sorted(names)) or 'none'}); C++ build skipped")
        return 0

    build = a.build_dir.resolve()
    configure = ["cmake", "--preset", a.preset, "-B", str(build)]
    if a.gslib_bin is not None:
        configure.append(f"-DGW_GSLIB_BIN_DIR={a.gslib_bin.resolve().as_posix()}")
    configure += a.cmake_args
    run(configure)
    cfg_build = ["--config", a.config] if a.config else []
    cfg_test = ["-C", a.config] if a.config else []
    if a.keep_going:
        cfg_build += ["--", "-k", "0"]
    run(["cmake", "--build", str(build), "--parallel", *cfg_build])
    if a.reconfigure:
        run(configure)
        run(["cmake", "--build", str(build), "--parallel", *cfg_build])

    if a.no_test:
        return 0
    jobs = str(max(2, os.cpu_count() or 2))
    run(["ctest", "--test-dir", str(build), "--output-on-failure", "-j", jobs,
         "--timeout", "900", *cfg_test, *shlex.split(a.ctest_args)])
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as e:
        print(f"::error::command failed with exit code {e.returncode}: {' '.join(map(str, e.cmd))}")
        sys.exit(e.returncode or 1)
