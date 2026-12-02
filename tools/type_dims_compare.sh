#!/usr/bin/env bash
# Checks a typed-DIM rewrite (tools/jdb_type_dims.jdb) against the sources
# as they are: the set is copied to WORKDIR/orig, rewritten from a trace into
# WORKDIR/new, and every test of the set runs interpreted and compiled in
# both copies. A test whose four results agree pair by pair is "same"; the
# others are listed. Nothing runs in the source tree.
#
#   tools/type_dims_compare.sh lib|gate|book TRACE.tsv WORKDIR [JOBS]
#
#   lib   lib/*.jdb against the self tests in tests/jdlibs
#   gate  tests/gate/*.jdb against its five suites
#   book  the book's recipes against their *_test.jdb
#
# JOBS tests run at a time (default 8). -c copies the runtime DLLs beside
# the exe it writes, so two compiles never share a directory: a lib test
# compiles into a directory of its own, the book runs one job per recipe
# directory, and the gate suites, which share scratch files, run one after
# the other in each copy. Results go to WORKDIR/<set>.tsv:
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
orig="$work/orig"
new="$work/new"
# Only a directory this tool made (its marker) or an empty one is cleared.
if [ -n "$(ls -A "$work")" ] && [ ! -f "$work/.type_dims_compare" ]; then
    echo "$work is not empty and was not made by this tool"; exit 1
fi
touch "$work/.type_dims_compare"
rm -rf "$orig" "$new"
mkdir -p "$orig" "$new"

counts() { grep -aoE "[0-9]+ passed, [0-9]+ failed|RESULTS?:.*|ALL TESTS PASSED" | tail -1; }
export -f counts

# run_test DIR FILE interp|compiled [EXE_DIR]: the counts the test prints.
# Without EXE_DIR the exe goes to a directory of its own.
run_test() {
    local d=$1 f=$2 mode=$3 x=${4:-}
    if [ "$mode" = interp ]; then
        (cd "$d" && timeout 120 "$J" "$f" 2>&1 | counts)
        return
    fi
    local own=0 exe=__tdc_test.exe log=__tdc_test.log
    if [ -z "$x" ]; then x=$(mktemp -d "$WORK/x_XXXX"); own=1; fi
    if (cd "$d" && timeout 300 "$J" -c -o "$x/$exe" "$f" > "$x/$log" 2>&1); then
        (cd "$d" && timeout 120 "$x/$exe" 2>&1 | counts)
    else
        echo "CFAIL $(grep -ai error "$x/$log" | head -1)"
    fi
    if [ $own = 1 ]; then rm -rf "$x"; else rm -f "$x/$exe" "$x/$log"; fi
}
export -f run_test

# plan GLOB: the rewrite of the set into WORKDIR/new; stops unless the
# codemod reports at least one file it typed
plan() {
    local said
    said=$(cd "$root" && "$J" tools/jdb_type_dims.jdb plan "$trace" --set "$1" --write-to "$new" 2>&1 | tail -1)
    echo "${said:0:300}"
    case "$said" in *": files 0,"*|*": files 0") echo "the rewrite typed no file"; exit 1 ;; *": files "*) ;; *) echo "the rewrite failed"; exit 1 ;; esac
}

summary() {
    awk -F'\t' '{st=($2==$4 && $3==$5) ? "same" : "DIFF"; c[st]++; if (st=="DIFF") print "DIFF\t"$0}
                END{print "same: "c["same"]+0", diff: "c["DIFF"]+0}' "$1"
}

case "$set_name" in
lib)
    mkdir -p "$orig/lib"
    cp "$root"/lib/*.jdb "$orig/lib/"
    plan "lib/*.jdb"
    for d in "$orig/lib" "$new/lib"; do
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
    (cd "$orig/lib" && ls *_selftest.jdb) | xargs -P "$jobs" -I{} bash -c 'one_lib "$@"' _ {} | sort > "$work/lib.tsv"
    summary "$work/lib.tsv"
    ;;
gate)
    mkdir -p "$orig/tests" "$new/tests"
    cp -r "$root/tests/gate" "$orig/tests/gate"
    cp -r "$root/tests/gate" "$new/tests/gate"
    plan "tests/gate/*.jdb"
    # side TREE: the five suites one after the other, one column pair per suite
    one_side() {
        local d="$WORK/$1/tests/gate" f i
        for f in comprehensive_test native_test native_test.strict test_apl_complete test_apl_pipelines; do
            # The loose native_test is the interpreter's; its strict twin is compiled only.
            if [ $f = native_test.strict ]; then i=-; else i=$(run_test "$d" $f.jdb interp); fi
            printf "%s\t%s\t%s\n" "$f" "$i" "$(run_test "$d" $f.jdb compiled)"
        done
    }
    export -f one_side
    printf "orig\nnew\n" | xargs -P 2 -I{} bash -c 'one_side "$@" > "$WORK/gate_$1.part"' _ {}
    join -t "$(printf '\t')" <(sort "$work/gate_orig.part") <(sort "$work/gate_new.part") > "$work/gate.tsv"
    rm -f "$work/gate_orig.part" "$work/gate_new.part"
    summary "$work/gate.tsv"
    ;;
book)
    rel=jdb/demos/automate_book/recipes
    mkdir -p "$orig/$(dirname $rel)" "$new/$(dirname $rel)"
    cp -r "$root/$rel" "$orig/$rel"
    cp -r "$root/$rel" "$new/$rel"
    plan "$rel/**/*.jdb"
    export REL=$rel
    # Some recipes need their exe in their own directory; the tests of one
    # directory share it, so one job takes a whole directory.
    one_dir() {
        local dir=$1 t n side out
        for t in $(cd "$WORK/orig/$REL" && find "$dir" -maxdepth 1 -name "*_test.jdb" | sed 's|^\./||' | sort); do
            n=$(basename "$t")
            out="$t"
            for side in orig new; do
                out="$out	$(JDBASIC_PATH="$WORK/$side/$REL/lib" run_test "$WORK/$side/$REL/$dir" "$n" interp)"
                out="$out	$(JDBASIC_PATH="$WORK/$side/$REL/lib" run_test "$WORK/$side/$REL/$dir" "$n" compiled "$WORK/$side/$REL/$dir")"
            done
            printf "%s\n" "$out"
        done
    }
    export -f one_dir
    (cd "$orig/$rel" && find . -name "*_test.jdb" -printf "%h\n" | sort -u) \
        | xargs -P "$jobs" -I{} bash -c 'one_dir "$@"' _ {} | sort > "$work/book.tsv"
    summary "$work/book.tsv"
    ;;
*)
    echo "usage: tools/type_dims_compare.sh lib|gate|book TRACE.tsv WORKDIR [JOBS]"; exit 1 ;;
esac
