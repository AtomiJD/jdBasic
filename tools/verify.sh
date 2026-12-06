#!/usr/bin/env bash
# verify.sh - one command after a change: build what is out of date, then
# run the gate with the GUI smokes.
#
#   tools/verify.sh [--build] [--build-only] [--no-smokes] [--parity]
#
# Run from anywhere in the repository. The interpreter and the runtime
# library are each rebuilt when a source under src/ is newer than them, or
# both with --build; a change to .jdb files alone builds nothing. A build
# is copied to build_test/ (tools/snapshot_build.sh); --build-only stops
# there. Then tools/gate_run.jdb runs the four suites on both backends and
# the smokes, one GATE {...} line per step, and stamps the marker the commit
# hook reads when all of it is green. Exit 0 = green, 1 = a gate step failed, 2 = the
# build failed.
#
# Build flags on Windows: JDB_BUILD_FLAGS, default
# "HTTP NET COM GFX IMGUI NATIVEC MCPSERVER". Elsewhere ./build.sh runs
# with the environment as it is.
set -u
cd "$(dirname "$0")/.."

force=0
build_only=0
smokes=--smokes
parity=
for arg in "$@"; do
    case "$arg" in
        --build) force=1 ;;
        --build-only) build_only=1 ;;
        --no-smokes) smokes= ;;
        --parity) parity=--parity ;;
        *) echo "verify.sh: unknown argument $arg" >&2; exit 2 ;;
    esac
done

# True when the file is missing or a source is newer than it.
out_of_date() {
    [ ! -f "$1" ] && return 0
    [ -n "$(find src -maxdepth 1 -type f \( -name '*.cpp' -o -name '*.h' \) -newer "$1" -print -quit)" ]
}

# Runs one build script; a locked binary gets a second try.
build_step() {
    local log
    log=$("$@" 2>&1)
    if ! printf '%s\n' "$log" | grep -q "BUILD OK"; then
        sleep 5
        log=$("$@" 2>&1)
    fi
    if printf '%s\n' "$log" | grep -q "BUILD OK"; then
        echo "VERIFY built with $1"
        return 0
    fi
    printf '%s\n' "$log" | tail -15
    echo "VERIFY $1 did not end with BUILD OK"
    return 1
}

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        jdb=build/jdBasic.exe
        read -r -a flags <<< "${JDB_BUILD_FLAGS:-HTTP NET COM GFX IMGUI NATIVEC MCPSERVER}"
        if [ "$force" = 1 ] || out_of_date build/jdBasic.exe; then
            build_step ./build.bat "${flags[@]}" || exit 2
        fi
        if [ "$force" = 1 ] || out_of_date build/jdbrt.dll; then
            build_step ./build_rt.bat "${flags[@]}" || exit 2
        fi
        ;;
    *)
        jdb=build/jdbasic
        if [ "$force" = 1 ] || out_of_date "$jdb"; then
            ./build.sh || { echo "VERIFY build.sh failed"; exit 2; }
        fi
        ;;
esac

# The gate does not depend on the copy: a failed snapshot fails only
# --build-only (exit 3), which is what tools/precommit.sh waits for.
copy_exe="build_test/${jdb#build/}"
snap=0
if [ ! -f "$copy_exe" ] || [ "$jdb" -nt "$copy_exe" ] ||
   [ -n "$(find build -maxdepth 1 \( -name 'jdb_runtime.*' -o -name 'jdbrt.*' -o -name '*.dll' -o -name '*.so' -o -name help.txt \) -newer "$copy_exe" -print -quit)" ]; then
    tools/snapshot_build.sh 2>&1 | sed "s/^/VERIFY /"
    snap=${PIPESTATUS[0]}
fi
if [ "$build_only" = 1 ]; then
    [ "$snap" = 0 ] || exit 3
    exit 0
fi

"$jdb" --version | sed -n 's/^Features: */VERIFY features: /p'
# unquoted: an option that is off leaves no argument behind
"$jdb" tools/gate_run.jdb $smokes $parity
