#!/usr/bin/env bash
# Smoke test of the Geostatistics Workbench Linux package (tar.gz) in a clean
# environment: the Linux counterpart of tools/package_smoke.ps1.
#
# Unpacks the archive into a temporary directory and runs the packaged
# programs with env -i: PATH=/usr/bin:/bin, no LD_LIBRARY_PATH, no GW_*/QT_*/
# PROJ_*/GDAL_* variables, HOME and XDG_* inside the temporary directory (so no
# user configuration, for example a custom GSLIB directory, is read).
#
# Checks:
#   0. layout                          gwb, GeostatWorkbench, schemas, notices,
#                                      sample project, 49 GSLIB executables
#   1. gwb services                    exit 0, lists services
#   2. gwb gslib list                  exit 0, >= 48 programs, no schema errors
#   3. gwb gslib run kt3d              on a copy of samples/cluster-kt3d.gwproj with
#                                      the bundled bin/gslib: exit 0, one run record,
#                                      one grid and kt3d.out
#   4. gwb self-test                   exit 0, "gwb self-test: OK", bundled GSLIB found
#   5. GeostatWorkbench --self-test    QT_QPA_PLATFORM=offscreen, on a copy of the sample
#                                      project: exit code 0 and "GeostatWorkbench
#                                      self-test: OK"; every shared object it loaded
#                                      (GW_SELF_TEST_MODULES) comes from the package or
#                                      the system library directories, and every Qt
#                                      library and every library in lib/ from the package
#   6. licences                        licenses/Qt/LGPL-3.0-only.txt, GPL-3.0-only.txt,
#                                      THIRD-PARTY-ATTRIBUTIONS.txt for the shipped Qt
#                                      version, licenses/CGAL/GPL-3.0-or-later.txt,
#                                      licenses/ICU/LICENSE.txt; THIRD-PARTY-NOTICES.txt
#                                      names the GPL parts and has no "OPEN ITEM"
#
# Usage: tools/package_smoke.sh [--build-dir DIR] [--gui-seconds N] [--keep] [archive.tar.gz]
# Default archive: the newest GeostatWorkbench-*.tar.gz in --build-dir
# (default $GW_BUILD_ROOT/linux-gcc, else ~/gw/build/linux-gcc).
# Exit code = number of failed checks.
set -u

build_dir="${GW_BUILD_ROOT:-$HOME/gw/build}/linux-gcc"
gui_seconds=120
keep=0
archive=""
while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) build_dir="$2"; shift 2 ;;
        --gui-seconds) gui_seconds="$2"; shift 2 ;;
        --keep) keep=1; shift ;;
        -h|--help) sed -n '2,32p' "$0"; exit 0 ;;
        *) archive="$1"; shift ;;
    esac
done
if [ -z "$archive" ]; then
    archive=$(ls -t "$build_dir"/GeostatWorkbench-*.tar.gz 2>/dev/null | head -n 1)
    if [ -z "$archive" ]; then
        echo "no GeostatWorkbench-*.tar.gz in $build_dir (run: cmake --build <build> --target package)" >&2
        exit 99
    fi
fi
archive=$(realpath "$archive")

root=$(mktemp -d "${TMPDIR:-/tmp}/gwsmoke-XXXXXXXX")
unpack="$root/pkg"; home="$root/home"; work="$root/work"
mkdir -p "$unpack" "$home" "$work"
echo "package : $archive ($(du -m "$archive" | cut -f1) MB)"
echo "temp    : $root"
tar -xzf "$archive" -C "$unpack"
pkg="$unpack"
top=$(find "$unpack" -mindepth 1 -maxdepth 1 -type d | head -n 1)
if [ -n "$top" ] && [ -d "$top/bin" ]; then pkg="$top"; fi
bin="$pkg/bin"
gwb="$bin/gwb"
gui="$bin/GeostatWorkbench"

# A UTF-8 locale that exists without root (C.UTF-8 is built into glibc).
run_clean() {   # run_clean <timeout s> [VAR=value ...] -- <program> <args...>
    local t="$1"; shift
    local extra=()
    while [ "$1" != "--" ]; do extra+=("$1"); shift; done
    shift
    (cd "$work" && timeout --kill-after=5 "$t" env -i PATH=/usr/bin:/bin HOME="$home" \
        XDG_CONFIG_HOME="$home/.config" XDG_DATA_HOME="$home/.local/share" \
        XDG_CACHE_HOME="$home/.cache" XDG_RUNTIME_DIR="$work" TMPDIR="$work" LANG=C.UTF-8 \
        "${extra[@]}" "$@")
}

failed=0
summary=""
result() {   # result <name> <0|1 ok> <detail>
    local tag=PASS
    if [ "$2" != 1 ]; then tag=FAIL; failed=$((failed + 1)); fi
    echo "[$tag] $1: $3"
    summary+=$(printf '%-28s %s\n' "$1" "$tag")$'\n'
}

# ---- 0. layout ---------------------------------------------------------------------------------
ngx=$(find "$bin/gslib" -maxdepth 1 -type f -perm -u+x 2>/dev/null | wc -l)
ok=1
for f in "$gwb" "$gui" "$bin/schemas/gslib" "$pkg/THIRD-PARTY-NOTICES.txt" "$pkg/samples/cluster-kt3d.gwproj/project.json"; do
    [ -e "$f" ] || ok=0
done
[ "$ngx" -eq 49 ] || ok=0
result layout "$ok" "gwb, GUI, schemas, notices, sample project; $ngx GSLIB executables"

# ---- 1. gwb services ------------------------------------------------------------------------
out=$(run_clean 60 -- "$gwb" services 2>"$work/err1"); rc=$?
n=$(printf '%s\n' "$out" | grep -cE '^\s+[* ]\s+\S')
ok=0; [ $rc -eq 0 ] && [ "$n" -gt 0 ] && ok=1
result "gwb services" $ok "exit $rc, $n services$( [ -s "$work/err1" ] && echo "; stderr: $(cat "$work/err1")")"

# ---- 2. gwb gslib list ----------------------------------------------------------------------
out=$(run_clean 60 -- "$gwb" gslib list 2>"$work/err2"); rc=$?
n=$(printf '%s\n' "$out" | grep -c '\S')
nerr=$(printf '%s\n' "$out" | grep -c '(error:')
ok=0; [ $rc -eq 0 ] && [ "$n" -ge 48 ] && [ "$nerr" -eq 0 ] && ok=1
result "gwb gslib list" $ok "exit $rc, $n programs, $nerr schema errors"

# ---- 3. gwb gslib run kt3d ---------------------------------------------------------------------
proj="$work/cluster-kt3d.gwproj"
cp -r "$pkg/samples/cluster-kt3d.gwproj" "$proj"
out=$(run_clean 300 -- "$gwb" gslib run kt3d --project "$proj" --quiet 2>&1); rc=$?
nruns=$(find "$proj/runs" -mindepth 1 -maxdepth 1 -type d 2>/dev/null | wc -l)
ngrids=$(find "$proj/grids" -maxdepth 1 -name '*.gwgrid' 2>/dev/null | wc -l)
nk=$(find "$proj/runs" -mindepth 2 -maxdepth 2 -name kt3d.out 2>/dev/null | wc -l)
ok=0; [ $rc -eq 0 ] && [ "$nruns" -eq 1 ] && [ "$ngrids" -eq 1 ] && [ "$nk" -eq 1 ] && ok=1
detail="exit $rc, $nruns run(s), $ngrids grid(s), kt3d.out $( [ "$nk" -eq 1 ] && echo present || echo missing)"
[ $ok -eq 1 ] || detail+="; output: $out"
result "gwb gslib run kt3d" $ok "$detail"

# ---- 4. gwb self-test ------------------------------------------------------------------------
out=$(run_clean 60 -- "$gwb" self-test 2>"$work/err4"); rc=$?
ok=0
[ $rc -eq 0 ] && printf '%s\n' "$out" | grep -q '^gwb self-test: OK (' && printf '%s\n' "$out" | grep -q 'GSLIB 49 programs' && ok=1
result "gwb self-test" $ok "exit $rc: $out$( [ -s "$work/err4" ] && echo "; stderr: $(cat "$work/err4")")"

# ---- 5. GUI --self-test, offscreen ----------------------------------------------------------
gproj="$work/gui-selftest.gwproj"
cp -r "$pkg/samples/cluster-kt3d.gwproj" "$gproj"
mods="$work/gui-modules.txt"
out=$(run_clean "$gui_seconds" QT_QPA_PLATFORM=offscreen GW_SELF_TEST_MODULES="$mods" -- "$gui" --self-test "$gproj" 2>"$work/err5"); rc=$?
line=$(printf '%s\n' "$out" | grep -m1 '\S'); [ -n "$line" ] || line="(no output)"
nmod=0; foreign=""
if [ -s "$mods" ]; then
    nmod=$(grep -c '\S' "$mods")
    # Outside the package only the system library directories are allowed, and
    # never for Qt or for a library the package ships in lib/ (the system ICU
    # with another soname, loaded by GDAL, is fine).
    foreign=$(grep '\S' "$mods" | while IFS= read -r m; do
        case "$m" in
            "$pkg"/*) continue ;;
            */libQt6*) echo "$m"; continue ;;
        esac
        if [ -e "$pkg/lib/$(basename "$m")" ]; then echo "$m"; continue; fi
        case "$m" in
            /lib/*|/lib64/*|/usr/lib/*|/usr/lib64/*) ;;
            *) echo "$m" ;;
        esac
    done | tr '\n' ' ')
else
    foreign="(no module list written)"
fi
ok=0
[ $rc -eq 0 ] && printf '%s' "$line" | grep -q '^GeostatWorkbench self-test: OK (' && [ -z "$foreign" ] && [ "$nmod" -gt 0 ] && ok=1
detail="exit $rc: $line; $nmod shared objects loaded"
[ -z "$foreign" ] || detail+=", outside package/system or shadowing a packaged library: $foreign"
result "GUI --self-test" $ok "$detail"

# ---- 6. licences -------------------------------------------------------------------------
lic="$pkg/licenses"
problems=""
for f in Qt/LGPL-3.0-only.txt Qt/GPL-3.0-only.txt Qt/THIRD-PARTY-ATTRIBUTIONS.txt CGAL/GPL-3.0-or-later.txt \
         GSLIB/NOTICE.txt ICU/LICENSE.txt LICENSE.txt; do
    [ -f "$lic/$f" ] || problems+="missing licenses/$f; "
done
[ -f "$lic/Qt/LGPL-3.0-only.txt" ] && ! grep -q 'GNU LESSER GENERAL PUBLIC LICENSE' "$lic/Qt/LGPL-3.0-only.txt" && problems+="LGPL-3.0 text wrong; "
[ -f "$lic/Qt/GPL-3.0-only.txt" ] && ! grep -q 'GNU GENERAL PUBLIC LICENSE' "$lic/Qt/GPL-3.0-only.txt" && problems+="GPL-3.0 text wrong; "
qtver=$(ls "$pkg"/lib/libQt6Core.so.6.* 2>/dev/null | head -n 1 | sed -E 's/.*\.so\.//')
if [ -f "$lic/Qt/THIRD-PARTY-ATTRIBUTIONS.txt" ] && [ -n "$qtver" ]; then
    first=$(head -n 1 "$lic/Qt/THIRD-PARTY-ATTRIBUTIONS.txt" | tr -d '\r')
    [ "$first" = "Qt version: $qtver" ] || problems+="attributions are for '$first', libQt6Core is $qtver; "
fi
notices="$pkg/THIRD-PARTY-NOTICES.txt"
if [ -f "$notices" ]; then
    grep -q 'OPEN ITEM' "$notices" && problems+='THIRD-PARTY-NOTICES.txt contains "OPEN ITEM"; '
    for p in 'Qt Charts' 'GPL-3.0-only' 'CGAL' 'GPL-3.0-or-later' 'LGPL-3.0-only'; do
        grep -qF "$p" "$notices" || problems+="THIRD-PARTY-NOTICES.txt does not mention $p; "
    done
fi
nqt=$(find "$lic/Qt" -maxdepth 1 -name '*.txt' 2>/dev/null | wc -l)
ok=0; [ -z "$problems" ] && ok=1
result licences $ok "$( [ -z "$problems" ] && echo "LGPL-3.0, GPL-3.0, Qt $qtver attributions, $nqt files in licenses/Qt, CGAL GPL text, ICU licence; notices without OPEN ITEM" || echo "$problems")"

echo
printf '%s' "$summary"
if [ $keep -eq 1 ]; then echo "kept: $root"; else rm -rf "$root"; fi
exit $failed
