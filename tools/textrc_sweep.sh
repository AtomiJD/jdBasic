#!/usr/bin/env bash
# Text counts sweep: every program of tests/gate and tests/regression that
# compiles with -c is compiled without and with JDB_TEXT_RC=1 and run four
# times (off, on, off+poison, on+poison); exit codes and outputs are compared.
#
#   textrc_sweep.sh [-j JOBS] [-t SECONDS] [-w WORKDIR] [pattern]
#
# Run from anywhere; it works on the checkout it lives in
# and uses build/jdBasic.exe there. Resumable: a test with a line in
# WORKDIR/result.tsv is not run again. Nothing is deleted.
#
# result.tsv columns (tab separated):
#   file verdict c_off c_on rc_off rc_on rc_offP rc_onP plain poison
#   entered freed live foreign text_slots tagged left_out two_kinds tag_slot out_of_reach
# verdict: SKIP:<reason> | NOCOMPILE (off compile fails: not a -c program today)
#          | REFUSED (compiles off, not with counts) | SAME | NONDET (off
#          differs from itself too) | DIFF
# Every run has JDB_RC_STATS=1, which is where the entered and freed columns
# come from. A test that captures the output of a child program sees the
# child's statistics lines too and may fail for that reason in all four runs.
# Left out, each with its reason in the verdict: the lan node tests, programs
# that start themselves (OS.SELF$), CREATEOBJECT, network calls, windows and
# devices, models and Python, keyboard input, and EXPORT MODULE files.
# plain / poison: SAME or the kind of difference (EXIT, STDOUT, STDERR, HANG).
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
JDB="$REPO/build/jdBasic.exe"
JOBS=3
TMO=30
WORK="$REPO/tmp/textrc_sweep"
PATTERN=""
while [ $# -gt 0 ]; do
    case "$1" in
        -j) JOBS="$2"; shift 2 ;;
        -t) TMO="$2"; shift 2 ;;
        -w) WORK="$2"; shift 2 ;;
        *)  PATTERN="$1"; shift ;;
    esac
done
[ -x "$JDB" ] || { echo "sweep: no $JDB - build first" >&2; exit 1; }
mkdir -p "$WORK/log"
RES="$WORK/result.tsv"
touch "$RES"

NET_CALLS='\b(HTTP\.(SERVER|GET|POST|PUT|DELETE|PATCH|HEAD|REQUEST|FETCH|DOWNLOAD)|NET\.[A-Z]|SOCKET\.|TCP\.|UDP\.|WS\.|WEBSOCKET)|NODE\.JOIN\([^)]*"lan"'

# The reason a test is left out, read from its name and source; empty = run it.
skip_reason() {
    local rel="$1" src="$REPO/$1"
    case "$rel" in
        tests/regression/test_1707*|tests/regression/test_1708*|tests/regression/test_1711*|tests/regression/test_1744*|tests/regression/test_1895*)
            echo lan; return ;;
    esac
    # the four suites of the gate are compiled and run by every gate run
    case "$rel" in
        tests/gate/comprehensive_test.jdb|tests/gate/native_test.strict.jdb|tests/gate/test_apl_complete.jdb|tests/gate/test_apl_pipelines.jdb) return ;;
    esac
    if grep -qiE 'OS\.SELF' "$src"; then echo starts-itself; return; fi
    if grep -qiE 'CREATEOBJECT' "$src"; then echo com; return; fi
    if grep -qiE "$NET_CALLS" "$src"; then echo network; return; fi
    if grep -qiE '\b(SCREEN|WINDOW)\b|\b(GFX|GL|FORM|SCENE|IMGUI|GUI|SPRITE|TUI|DESK|CDP|AUDIO|SOUND|MIDI|SERIAL|TILEMAP|CAMERA)\.' "$src"; then echo window-or-device; return; fi
    if grep -qiE '\b(AI|LLM|ONNX|RAG|EMBED|PY|PYTHON)\b[.$(]' "$src"; then echo model-or-python; return; fi
    if grep -viE "^[[:space:]]*(REM\b|')" "$src" | grep -qiE '^[[:space:]]*(LINE[[:space:]]+)?INPUT\b|\b(INKEY\$|GETKEY|WAITKEY|INPUT_HIDDEN\$)'; then echo keyboard; return; fi
    if grep -qiE '^[[:space:]]*EXPORT[[:space:]]+MODULE' "$src"; then echo module; return; fi
}

# stderr without the two statistics lines the switches add
clean_err() { tr -d '\r' < "$1" | grep -vE '^(TEXTRC|RCSTATS) ' ; }

# compare two runs: prints SAME, or EXIT / HANG / STDOUT / STDERR joined by '+'
cmp_runs() {
    local a="$1" b="$2" ra="$3" rb="$4" d=""
    if [ "$ra" != "$rb" ]; then
        if [ "$rb" = 124 ] || [ "$rb" = 137 ]; then d="HANG"; else d="EXIT"; fi
    fi
    # a program that prints its own file name prints the mode with it
    sed 's/\.\(off\|on\)\.exe/.exe/g' "$a.out" > "$a.out.n"; sed 's/\.\(off\|on\)\.exe/.exe/g' "$b.out" > "$b.out.n"
    cmp -s "$a.out.n" "$b.out.n" || d="${d:+$d+}STDOUT"
    clean_err "$a.err" > "$a.err.n"; clean_err "$b.err" > "$b.err.n"
    cmp -s "$a.err.n" "$b.err.n" || d="${d:+$d+}STDERR"
    echo "${d:-SAME}"
}

run_one() {
    local rel="$1" wk="$2"
    local id="${rel//\//_}"; id="${id%.jdb}"
    local L="$WORK/log/$id" X="$WORK/exe/w$wk"
    mkdir -p "$X"
    local why; why=$(skip_reason "$rel")
    if [ -n "$why" ]; then printf '%s\tSKIP:%s\n' "$rel" "$why" >> "$RES"; return; fi

    local coff con
    ( cd "$REPO" && timeout -k 2 180 "$JDB" -c -o "$X/$id.off.exe" "$rel" ) > "$L.off.c" 2>&1 </dev/null; coff=$?
    [ -f "$X/$id.off.exe" ] || coff=${coff/#0/1}
    if [ "$coff" != 0 ]; then printf '%s\tNOCOMPILE\t%s\n' "$rel" "$coff" >> "$RES"; return; fi
    ( cd "$REPO" && JDB_TEXT_RC=1 JDB_TEXT_RC_DEBUG=1 timeout -k 2 180 "$JDB" -c -o "$X/$id.on.exe" "$rel" ) > "$L.on.c" 2> "$L.on.dbg" </dev/null; con=$?
    [ -f "$X/$id.on.exe" ] || con=${con/#0/1}

    # slots the counts leave out, by reason
    local slots tagged left two tagslot reach
    slots=$(sed -n 's/^text slots \([0-9]*\), tagged \([0-9]*\), left out \([0-9]*\).*/\1/p' "$L.on.dbg" | tail -1)
    tagged=$(sed -n 's/^text slots \([0-9]*\), tagged \([0-9]*\), left out \([0-9]*\).*/\2/p' "$L.on.dbg" | tail -1)
    left=$(sed -n 's/^text slots \([0-9]*\), tagged \([0-9]*\), left out \([0-9]*\).*/\3/p' "$L.on.dbg" | tail -1)
    two=$(grep -c 'left out (two kinds)' "$L.on.dbg")
    tagslot=$(grep -c 'left out (tag slot)' "$L.on.dbg")
    reach=$(grep -c 'out of reach:' "$L.on.dbg")

    if [ "$con" != 0 ]; then
        printf '%s\tREFUSED\t%s\t%s\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t%s\t%s\t%s\t%s\t%s\t%s\n' "$rel" "$coff" "$con" \
            "${slots:--}" "${tagged:--}" "${left:--}" "$two" "$tagslot" "$reach" >> "$RES"; return
    fi

    # a test that runs the compiler as a child program runs a chain of them
    local TMO="$TMO"
    if grep -qiE 'OS\.(EXEC|SPAWN)' "$REPO/$rel" && grep -qiE '"-c"|jdbasic' "$REPO/$rel"; then TMO=$((TMO * 4)); fi
    local r1 r2 r3 r4
    ( cd "$REPO" && JDB_RC_STATS=1 timeout -k 2 "$TMO" "$X/$id.off.exe" ) > "$L.off.out" 2> "$L.off.err" </dev/null; r1=$?
    ( cd "$REPO" && JDB_RC_STATS=1 timeout -k 2 "$TMO" "$X/$id.on.exe" ) > "$L.on.out" 2> "$L.on.err" </dev/null; r2=$?
    ( cd "$REPO" && JDB_RC_STATS=1 JDB_RC_POISON=1 timeout -k 2 "$TMO" "$X/$id.off.exe" ) > "$L.offP.out" 2> "$L.offP.err" </dev/null; r3=$?
    ( cd "$REPO" && JDB_RC_STATS=1 JDB_RC_POISON=1 timeout -k 2 "$TMO" "$X/$id.on.exe" ) > "$L.onP.out" 2> "$L.onP.err" </dev/null; r4=$?

    local plain poison verdict=SAME
    plain=$(cmp_runs "$L.off" "$L.on" "$r1" "$r2")
    poison=$(cmp_runs "$L.offP" "$L.onP" "$r3" "$r4")
    if [ "$plain" != SAME ] || [ "$poison" != SAME ]; then
        verdict=DIFF
        # a program that differs from itself without the counts says nothing
        local r5 self
        ( cd "$REPO" && JDB_RC_STATS=1 timeout -k 2 "$TMO" "$X/$id.off.exe" ) > "$L.off2.out" 2> "$L.off2.err" </dev/null; r5=$?
        self=$(cmp_runs "$L.off" "$L.off2" "$r1" "$r5")
        [ "$self" != SAME ] && verdict=NONDET
    fi

    local t ent fr live foreign
    t=$(grep -a '^TEXTRC ' "$L.on.err" | tail -1)
    live=$(printf '%s' "$t" | sed -n 's/.*live=\([0-9]*\).*/\1/p')
    ent=$(printf '%s' "$t" | sed -n 's/.*entered=\([0-9]*\).*/\1/p')
    fr=$(printf '%s' "$t" | sed -n 's/.*freed=\([0-9]*\).*/\1/p')
    foreign=$(printf '%s' "$t" | sed -n 's/.*foreign_drops=\([0-9]*\).*/\1/p')
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$rel" "$verdict" "$coff" "$con" \
        "$r1" "$r2" "$r3" "$r4" "$plain" "$poison" "${ent:--}" "${fr:--}" "${live:--}" "${foreign:--}" \
        "${slots:--}" "${tagged:--}" "${left:--}" "$two" "$tagslot" "$reach" >> "$RES"
}

cd "$REPO"
LIST="$WORK/list.txt"
ls tests/gate/*.jdb tests/regression/*.jdb | { if [ -n "$PATTERN" ]; then grep -E "$PATTERN"; else cat; fi; } > "$LIST"

worker() {
    local k="$1" n=0 rel
    while IFS= read -r rel; do
        n=$((n + 1))
        [ $((n % JOBS)) -eq "$k" ] || continue
        grep -qF "$rel"$'\t' "$RES" && continue
        run_one "$rel" "$k"
    done < "$LIST"
}

for k in $(seq 0 $((JOBS - 1))); do worker "$k" & done
wait
echo "sweep done: $(wc -l < "$RES") lines in $RES"
cut -f2 "$RES" | sed 's/:.*//' | sort | uniq -c
