#!/usr/bin/env bash
# snapshot_build.sh - copies the interpreter, the runtime and what -c links
# against from build/ into build_test/.
#
#   tools/snapshot_build.sh
#
# Test runs, measurements and agents use build_test/jdBasic.exe, so build/
# can be rebuilt while they run. -c in the copy links the runtime beside it,
# not the one in build/. A file a running copy holds is moved aside to
# <name>.old (Windows allows that for a loaded exe or DLL) and replaced, so
# the compiler, its runtime and its DLLs always come from the same build; a
# run that is under way keeps the files it opened. When a file can be neither
# moved nor replaced, the copy of the compiler is withdrawn as well, the
# script names the file and exits 1.
set -u
cd "$(dirname "$0")/.."

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) exe=jdBasic.exe; runtime="jdb_runtime.obj jdbrt.lib" ;;
    *)                    exe=jdbasic;     runtime="jdb_runtime.o libjdbrt.so" ;;
esac
[ -f "build/$exe" ] || { echo "snapshot: build/$exe is missing; build first" >&2; exit 1; }
mkdir -p build_test
rm -f build_test/*.old 2>/dev/null

# A mixed copy is worse than none: the compiler goes aside under a name of
# its own (a held .old may already be taken), the file is named, exit 1.
withdraw() {
    mv "build_test/$exe" "build_test/$exe.withdrawn.$$.old" 2>/dev/null || rm -f "build_test/$exe" 2>/dev/null
    if [ -f "build_test/$exe" ]; then
        echo "snapshot: $1 could not be replaced and build_test/$exe could not be withdrawn; do not use build_test/ until the next snapshot" >&2
    else
        echo "snapshot: $1 could not be replaced; build_test/$exe is withdrawn until the next snapshot" >&2
    fi
    exit 1
}
replace() {
    local src=$1 dst=build_test/${1##*/}
    [ -f "$src" ] || return 0
    [ -f "$dst" ] && [ ! "$src" -nt "$dst" ] && [ ! "$dst" -nt "$src" ] && return 0
    cp -p "$src" "$dst" 2>/dev/null && return 0
    [ -f "$dst" ] && mv "$dst" "$dst.$$.old" 2>/dev/null && cp -p "$src" "$dst" 2>/dev/null && return 0
    withdraw "$dst"
}
replace "build/$exe"
for f in $runtime help.txt jdbasic_default.ttf; do replace "build/$f"; done
for f in build/*.dll build/*.so; do
    [ -e "$f" ] && replace "$f"
done
echo "snapshot: build_test/ is current ($(./build_test/$exe --version | head -1))"
