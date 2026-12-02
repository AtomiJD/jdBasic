#!/usr/bin/env bash
# Checks a typed-DIM rewrite (tools/jdb_type_dims.jdb) against the sources
# as they are: the set is rewritten from a trace into WORKDIR/new, and every
# test of the set runs interpreted and compiled in both trees. A test whose
# four results agree pair by pair is "same"; the others are listed.
#
#   tools/type_dims_compare.sh lib|gate|book TRACE.tsv WORKDIR [JOBS]
#
#   lib   lib/*.jdb against the self tests in tests/jdlibs
#   gate  tests/gate/*.jdb against its five suites
#   book  the book's recipes against their *_test.jdb
#
# JOBS tests run at a time (default 8). -c copies the runtime DLLs beside
# the exe it writes, so two compiles never share a directory: a lib or gate
# test compiles into a directory of its own, and the book runs one job per
# recipe directory. Results go to WORKDIR/<set>.tsv:
#   test  orig-interp  orig-compiled  new-interp  new-compiled
set -u
set_name=${1:?lib, gate or book}
trace=${2:?trace file}
work=${3:?work directory}
jobs=${4:-8}
root=$(cd "$(dirname "$0")/.." && pwd)
export J="$root/build/jdBasic.exe" ROOT="$root"
[ -x "$J" ] || { echo "no $J: build first"; exit 1; }
mkdir -p "$work" && work=$(cd "$work" && pwd)
export WORK="$work"
new="$work/new"
case "$new" in /*/new) rm -rf "$new" ;; *) echo "bad work directory"; exit 1 ;; esac
mkdir -p "$new"

counts() { grep -aoE "[0-9]+ passed, [0-9]+ failed|RESULTS?:.*|ALL TESTS PASSED" | tail -1; }
export -f counts

# run DIR FILE interp|compiled [EXE_DIR]: the counts the test prints
run_test() {
    local d=$1 f=$2 mode=$3 x=${4:-}
    if [ "$mode" = interp ]; then
        (cd "$d" && timeout 120 "$J" "$f" 2>&1 | counts)
        return
    fi
    local own=0
    if [ -z "$x" ]; then x=$(mktemp -d "$WORK/x_XXXX"); own=1; fi
    if (cd "$d" && "$J" -c -o "$x/t.exe" "$f" > "$x/t.log" 2>&1); then
        (cd "$d" && timeout 120 "$x/t.exe" 2>&1 | counts)
    else
        echo "CFAIL $(grep -ai error "$x/t.log" | head -1)"
    fi
    if [ $own = 1 ]; then rm -rf "$x"; else rm -f "$x/t.exe" "$x/t.log"; fi
}
export -f run_test

plan() {
    (cd "$root" && "$J" tools/jdb_type_dims.jdb plan "$trace" --set "$1" --write-to "$new" 2>&1 | tail -1 | cut -c1-300)
}

summary() {
    awk -F'\t' '{st=($2==$4 && $3==$5) ? "same" : "DIFF"; c[st]++; if (st=="DIFF") print "DIFF\t"$0}
                END{print "same: "c["same"]+0", diff: "c["DIFF"]+0}' "$1"
}

case "$set_name" in
lib)
    orig="$work/orig/lib"
    case "$orig" in /*/orig/lib) rm -rf "$orig" ;; esac
    mkdir -p "$orig"
    cp "$root"/lib/*.jdb "$orig/"
    plan "lib/*.jdb"
    for d in "$orig" "$new/lib"; do
        cp "$root"/tests/jdlibs/*_selftest.jdb "$d/"
        cp -r "$root/tests/jdlibs/fixtures" "$d/"
    done
    one_lib() {
        local s=$1 m=${1%_selftest.jdb}
        printf "%s\t%s\t%s\t%s\t%s\n" "$m" \
            "$(run_test "$WORK/orig/lib" "$s" interp)" "$(run_test "$WORK/orig/lib" "$s" compiled)" \
            "$(run_test "$WORK/new/lib" "$s" interp)" "$(run_test "$WORK/new/lib" "$s" compiled)"
    }
    export -f one_lib
    (cd "$orig" && ls *_selftest.jdb) | xargs -P "$jobs" -I{} bash -c 'one_lib "$@"' _ {} | sort > "$work/lib.tsv"
    summary "$work/lib.tsv"
    ;;
gate)
    mkdir -p "$new/tests"
    cp -r "$root/tests/gate" "$new/tests/gate"
    plan "tests/gate/*.jdb"
    one_suite() {
        local f=$1 i_o i_n
        # The loose native_test is interpreter-only; its strict twin is compiled only.
        if [ "$f" = native_test.strict.jdb ]; then i_o=-; i_n=-; else
            i_o=$(run_test "$ROOT/tests/gate" "$f" interp); i_n=$(run_test "$WORK/new/tests/gate" "$f" interp); fi
        printf "%s\t%s\t%s\t%s\t%s\n" "${f%.jdb}" "$i_o" "$(run_test "$ROOT/tests/gate" "$f" compiled)" \
            "$i_n" "$(run_test "$WORK/new/tests/gate" "$f" compiled)"
    }
    export -f one_suite
    printf "%s\n" comprehensive_test.jdb native_test.jdb native_test.strict.jdb test_apl_complete.jdb test_apl_pipelines.jdb \
        | xargs -P "$jobs" -I{} bash -c 'one_suite "$@"' _ {} | sort > "$work/gate.tsv"
    summary "$work/gate.tsv"
    ;;
book)
    rel=jdb/demos/automate_book/recipes
    mkdir -p "$new/$(dirname $rel)"
    cp -r "$root/$rel" "$new/$rel"
    plan "$rel/**/*.jdb"
    export REL=$rel
    # Some recipes need their exe in their own directory; the tests of one
    # directory share it, so one job takes a whole directory.
    one_dir() {
        local dir=$1 t n
        for t in $(cd "$ROOT/$REL" && find "$dir" -maxdepth 1 -name "*_test.jdb" | sed 's|^\./||' | sort); do
            n=$(basename "$t")
            printf "%s\t%s\t%s\t%s\t%s\n" "$t" \
                "$(JDBASIC_PATH="$ROOT/$REL/lib" run_test "$ROOT/$REL/$dir" "$n" interp)" \
                "$(JDBASIC_PATH="$ROOT/$REL/lib" run_test "$ROOT/$REL/$dir" "$n" compiled "$ROOT/$REL/$dir")" \
                "$(JDBASIC_PATH="$WORK/new/$REL/lib" run_test "$WORK/new/$REL/$dir" "$n" interp)" \
                "$(JDBASIC_PATH="$WORK/new/$REL/lib" run_test "$WORK/new/$REL/$dir" "$n" compiled "$WORK/new/$REL/$dir")"
        done
    }
    export -f one_dir
    (cd "$root/$rel" && find . -name "*_test.jdb" -printf "%h\n" | sort -u) \
        | xargs -P "$jobs" -I{} bash -c 'one_dir "$@"' _ {} | sort > "$work/book.tsv"
    summary "$work/book.tsv"
    ;;
*)
    echo "usage: tools/type_dims_compare.sh lib|gate|book TRACE.tsv WORKDIR [JOBS]"; exit 1 ;;
esac
