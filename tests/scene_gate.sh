#!/usr/bin/env bash
# Runs the SCENE tests (tests/regression/test_scene*.jdb) with the interpreter
# on a virtual display with software rendering, so the pictures do not depend
# on a graphics card. Linux; needs xvfb-run and Mesa's llvmpipe, and a build
# copied into build_test/, where the tests look for the default font:
#
#   bash tools/get_sdl3.sh && bash tools/get_jolt.sh
#   HTTP=0 GFX=1 OPENGL=1 JOLT=1 MESHOPT=1 ./build.sh
#   bash tools/snapshot_build.sh
#   bash tests/scene_gate.sh [-j JOBS] [-t SECONDS] [-b BINARY] [test.jdb ...]
#
# A test is green when it exits 0, prints "RESULTS: n passed, 0 failed" with
# n above 0 and says nowhere that it left checks out. A test that prints 0
# failed because the build lacks a feature or the machine draws no picture is
# red. The output of every test is kept in tmp/scene_gate/.

set -u

# Tests that cannot run on such a machine, one per line: name, then reason.
LEFT_OUT=""

# What a test prints when it leaves checks out. Lines of a check (PASS:,
# FAIL:) are not searched.
SKIPPED='nothing to (check|compare)|^skipped|needs? (a build with|the [A-Z]+ build flag)|built without|gives no GL (context|window)|draws no picture|no picture can be drawn|does not draw (here|on this machine)|fell back to fxaa|(is|are) (left out|not checked|not compared|not tried)|not beside the program'

if [ "${1:-}" = "--one" ]; then
    # --one <binary> <seconds> <log directory> <test>: one line, "ok" or "RED"
    bin=$2; limit=$3; logs=$4; test=$5
    name=$(basename "$test" .jdb)
    log="$logs/$name.log"
    from=$(date +%s%N)
    timeout -k 10 "$limit" "$bin" "$test" > "$log" 2>&1 < /dev/null
    rc=$?
    took=$(( ($(date +%s%N) - from) / 100000000 ))
    results=$(grep -a '^RESULTS:' "$log" | tail -n 1)
    left=$(grep -avE '^ *(PASS|FAIL):' "$log" | grep -aE "$SKIPPED" | head -n 1)
    why=""
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then why="no end within $limit s"
    elif [ "$rc" -gt 128 ]; then why="crashed (exit $rc)"
    elif [ "$rc" -ne 0 ]; then why="exit $rc"
    elif [ -z "$results" ]; then why="no RESULTS line"
    elif ! printf '%s\n' "$results" | grep -qE '^RESULTS: *[1-9][0-9]* passed, *0 failed *$'; then why="not all passed"
    fi
    if [ -n "$left" ]; then why="${why:+$why; }left checks out: $left"; fi
    verdict=ok; [ -n "$why" ] && verdict=RED
    printf '%-4s %-34s %4d.%ds  %s%s\n' "$verdict" "$name" $((took / 10)) $((took % 10)) "$results" "${why:+  <- $why}"
    exit 0
fi

self=$(realpath "$0")
if [ "${SCENE_GATE_DISPLAY:-}" != "1" ]; then
    if ! command -v xvfb-run > /dev/null; then echo "scene gate: xvfb-run is missing" >&2; exit 1; fi
    unset WAYLAND_DISPLAY
    export SCENE_GATE_DISPLAY=1 LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe
    export __GLX_VENDOR_LIBRARY_NAME=mesa SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy
    exec xvfb-run -a -s "-screen 0 1280x1024x24" bash "$self" "$@"
fi

root=$(dirname "$(dirname "$self")")
jobs=4; limit=180; bin="$root/build_test/jdbasic"
while getopts "j:t:b:" opt; do
    case "$opt" in
        j) jobs=$OPTARG ;;
        t) limit=$OPTARG ;;
        b) bin=$(realpath "$OPTARG") ;;
        *) echo "usage: tests/scene_gate.sh [-j JOBS] [-t SECONDS] [-b BINARY] [test.jdb ...]" >&2; exit 2 ;;
    esac
done
shift $((OPTIND - 1))
if [ ! -x "$bin" ]; then echo "scene gate: $bin is missing; build, then tools/snapshot_build.sh" >&2; exit 1; fi

tests=()
for t in "$@"; do tests+=("$(realpath "$t")"); done
cd "$root" || exit 1
logs=tmp/scene_gate
mkdir -p "$logs"
rm -f "$logs"/*.log "$logs"/features.jdb
red=0

# A flag that is missing can change what a test checks without a word.
cat > "$logs/features.jdb" <<'EOF'
DIM flag$ AS STRING
FOR EACH flag$ IN ["OPENGL", "JOLT", "MESHOPT"]
    IF NOT OS.FEATURE(flag$) THEN PRINT "RED  the build has no "; flag$
NEXT flag$
PRINT "features read"
EOF
features=$(timeout 60 "$bin" "$logs/features.jdb" 2>&1 < /dev/null)
if [ "$features" != "features read" ]; then printf '%s\n' "$features"; red=$((red + 1)); fi

if [ "${#tests[@]}" -eq 0 ]; then
    while read -r name reason; do
        [ -z "$name" ] && continue
        echo "left out: $name - $reason"
        if [ ! -f "tests/regression/$name.jdb" ]; then echo "RED  $name is left out but does not exist"; red=$((red + 1)); fi
    done <<< "$LEFT_OUT"
    [ -z "$LEFT_OUT" ] && echo "left out: none"
    for t in tests/regression/test_scene*.jdb; do
        [ -f "$t" ] || continue
        if grep -qE "^$(basename "$t" .jdb)( |\$)" <<< "$LEFT_OUT"; then continue; fi
        tests+=("$t")
    done
fi
if [ "${#tests[@]}" -eq 0 ]; then echo "scene gate: no test found" >&2; exit 1; fi

table="$logs/table.log"
printf '%s\0' "${tests[@]}" | xargs -0 -P "$jobs" -n1 bash "$self" --one "$bin" "$limit" "$logs" | tee "$table"

# Every test has to have its line, and every line that is not "ok" counts.
green=$(grep -c '^ok ' "$table")
red=$((red + ${#tests[@]} - green))
while read -r _ name _; do
    echo "=== $name"
    grep -avE '^ *PASS:' "$logs/$name.log" | tail -n 60
done < <(grep '^RED ' "$table")
echo "SCENE GATE: $green of ${#tests[@]} tests green, $red red"
[ "$red" -eq 0 ]
