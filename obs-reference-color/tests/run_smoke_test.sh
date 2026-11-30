#!/bin/bash
# Builds the smoke test, generates its images, and runs the cases against the C plugin
# and against the Lua script (lua/reference_color.lua).
# Each case checks the rendered center pixel and exits non-zero on mismatch.
set -uo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$HERE/build/tests"
BUNDLE="$HERE/build/obs-reference-color.plugin"
LUA_SCRIPT="$HERE/lua/reference_color.lua"
OBS_FW="/Applications/OBS.app/Contents/Frameworks"
mkdir -p "$OUT"

clang -std=c11 -O1 -Wno-deprecated-declarations \
    -I"$HERE/third_party/obs-studio/libobs" -I"$HERE/build/generated" -I"$HERE/third_party/simde" \
    -F"$OBS_FW" -framework libobs -Wl,-rpath,"$OBS_FW" \
    "$HERE/tests/smoke_test.c" -o "$OUT/smoke_test" || exit 1

# The Lua scripting module finds obslua.so next to the executable (../PlugIns), so the
# Lua run uses a copy of the harness inside an app-bundle-shaped folder that points at OBS's PlugIns.
LUA_HOST="$OUT/lua-host/Contents"
mkdir -p "$LUA_HOST/MacOS"
cp "$OUT/smoke_test" "$LUA_HOST/MacOS/smoke_test"
ln -sfn "$OBS_FW/../PlugIns" "$LUA_HOST/PlugIns"

python3 "$HERE/tests/make_test_png.py" solid "$OUT/ref_orange.png" 64 64 200 120 60
python3 "$HERE/tests/make_test_png.py" hgrad "$OUT/src_gradient.png" 1280 720
python3 "$HERE/tests/make_test_png.py" split "$OUT/ref_split.png" 512 288 0.75 48 48 48
python3 "$HERE/tests/make_test_png.py" split "$OUT/ref_bright.png" 512 288 0.75 200 200 200
python3 "$HERE/tests/make_test_png.py" ramp "$OUT/src_dim.png" 1280 720 40 120

export DYLD_FALLBACK_LIBRARY_PATH="$OBS_FW"
fails=0
TARGET="$BUNDLE"
HARNESS="$OUT/smoke_test"

run() {
    local name="$1"; shift
    if "$HARNESS" "$TARGET" "$@" > "$OUT/last.log" 2>&1; then
        echo "PASS  $name :: $(grep -o 'center_rgb=[0-9,]*' "$OUT/last.log")"
    else
        echo "FAIL  $name :: $(grep -o 'center_rgb=.*' "$OUT/last.log")"
        fails=$((fails + 1))
    fi
}

all_cases() {
    run "no reference, neutral (identity)"      ref=- src=- expect=1,0,255
    run "solid reference -> color transfer"     ref="$OUT/ref_orange.png" src=- expect=200,120,60
    run "no reference, brightness +50"          brightness=50 src=- expect=31,31,255
    run "saturation 0 -> grayscale (luma 18)"   saturation=0 src=- expect=18,18,18
    run "temperature +100 -> warm blue drop"    temperature=100 src=- expect=0,0,216
    run "mean/std transfer: bright tail"        ref="$OUT/ref_bright.png" src="$OUT/src_dim.png" probe=0.95 expect=250,250,250
    run "mean/std transfer: gradient -> two-tone" ref="$OUT/ref_split.png" src="$OUT/src_gradient.png" expect=99,99,99
}

echo "== C plugin"
all_cases

echo "== Lua script"
TARGET="$LUA_SCRIPT"
HARNESS="$LUA_HOST/MacOS/smoke_test"
all_cases

echo "failures: $fails"
exit $fails
