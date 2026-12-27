#!/usr/bin/env bash
# Decide whether a C++ CI job has anything to build yet.
# Usage: detect_cxx.sh <configure-preset>
# Writes present=true|false to $GITHUB_OUTPUT and a notice when skipping, so the
# expensive Qt/vcpkg steps are skipped while the skeleton is incomplete.
set -euo pipefail
preset="${1:?usage: detect_cxx.sh <configure-preset>}"
PY=python3
for c in python3 python; do
  if "$c" -c '' 2>/dev/null; then PY="$c"; break; fi
done
present=false
if [ ! -f CMakeLists.txt ] || [ ! -f CMakePresets.json ]; then
  echo "::notice::CMakeLists.txt or CMakePresets.json does not exist yet; C++ job skipped"
elif ! "$PY" -c 'import json,sys; sys.exit(0 if sys.argv[1] in {p["name"] for p in json.load(open("CMakePresets.json")).get("configurePresets", [])} else 1)' "$preset"; then
  echo "::warning::configure preset '$preset' is not defined in CMakePresets.json; C++ job skipped"
else
  present=true
fi
echo "present=$present" >> "${GITHUB_OUTPUT:-/dev/stdout}"
