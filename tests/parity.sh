#!/usr/bin/env bash
# Interpreter vs native-codegen parity matrix.
#
# Scope matters more than coverage here. The pre-commit gate is four curated
# suites under tests/gate (see .claude/skills/jdbgate); the rest of tests/ is,
# in its own README, "part regression bank, part scratch-pad". Sweeping all of
# it reports IMPORT helpers, model-dependent RAG tests and TUI tests from a
# build without the TUI flag as parity failures, which they are not.
#
# So the default is the set that can actually carry a parity signal, and every
# excluded file is counted in the summary rather than silently dropped.
#
#   parity.sh [-t SECONDS] [-j JOBS] [-o OUTFILE] [--all] [--net] [pattern]
#              [--update-baseline]
#
#   -j      tests run in parallel, 8 by default (-j 1 for a serial run); each
#           test compiles into its own folder under the work directory
#
#   --all   include the excluded directories too (needs models, network, a TTY
#           and a TUI-enabled build; expect reds that say nothing about parity)
#
#   --net   run only the tests that open the network (HTTP, NET, sockets).
#           Each sweep compiles into a fresh folder, so every compiled program
#           is new to the Windows firewall, which asks before it may listen;
#           unattended the prompt stalls the sweep. The default run leaves
#           these tests out and counts them; run --net with someone at the
#           machine to answer the prompts.
#
# The run is compared per test against the platform's baseline
# (tests/parity_baseline.tsv on Windows, parity_baseline.linux.tsv,
# parity_baseline.macos.tsv) and exits 1
# if any test got worse. A summary count cannot do that: one test regressing
# while another is fixed leaves the totals unchanged. Re-record the baseline
# with --update-baseline once a change is understood and intended.
#
# A test whose runtime depends on something outside the compiler is recorded
# at its WORST state, so it can only ever report FIXED and never a false
# regression. demos/demo_group_d and demos/dupfinder sit near the timeout
# under load. A test that drives Office over COM gets COM_TIMEOUT instead and
# stays a real signal - see the note there.
#
# Result columns: TEST | INTERP | NATIVE | VERDICT
#   INTERP/NATIVE: PASS (assert marker) OK (exit 0, nothing printed) FAIL
#                  (a failure marker in the output, whatever the exit code)
#                  FAIL:<code> TIMEOUT CFAIL
#   VERDICT:       OK | GAP (interp green, native red, and not by design) |
#                  DIVERGE (both green, the output differs) | NONDET (both
#                  green, the output differs, and so do two interpreter runs) |
#                  LOOSE (loose source: -c refused it as STRICT or EXPLICIT and
#                  the named variable really has no declaration) | UNSUPPORTED
#                  (the compiler, the runtime or the test itself said
#                  "interpreter-only") | BOTH_RED | NATIVE_ONLY | XFAIL |
#                  INTERP_ONLY / INTERP_RED (not in tools/native_sources.txt:
#                  only the interpreter runs it, green or red)
#
# Only the files that tools/native_sources.txt lists are compiled: they follow
# the rules of -c (every DIM, parameter and FUNC answer typed). Every other
# test is interpreter-only and runs on the interpreter alone.

set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# The interpreter is jdBasic.exe from build.bat and jdbasic from build.sh.
if [ -x "$REPO/build/jdBasic.exe" ]; then JDB="$REPO/build/jdBasic.exe"
elif [ -x "$REPO/build/jdbasic" ]; then JDB="$REPO/build/jdbasic"
else
    echo "parity: no interpreter in $REPO/build - build first" >&2; exit 1
fi

TIMEOUT=20
# A test that starts an Office application over COM is waiting on Office, not
# on jdBasic. Measured on one machine: 3 s with Excel already running, 66 s
# and 61 s cold. The ordinary timeout sits inside that spread, so a cold start
# would be reported as a regression. Only these tests pay the longer wait, and
# only when Office really is cold.
COM_TIMEOUT=180
# A test that runs jdBasic or -c as a child program runs a chain of them one
# after another: alone 15 s for 13 compiled cases, past 20 s once the
# machine is loaded. A test that starts OS.SELF$() keeps the ordinary
# timeout: compiled without a guard it starts itself again without end.
CHILD_TIMEOUT=90
# 16 jobs measured 5% faster than 8 on tests/regression (408 s against
# 431 s) and turned up a capture that read back empty under load.
JOBS=8
OUT=""
PATTERN=""
ALL=0
NET=0
UPDATE_BASELINE=0

while [ $# -gt 0 ]; do
    case "$1" in
        -t) TIMEOUT="$2"; shift 2 ;;
        -j) JOBS="$2"; shift 2 ;;
        -o) OUT="$2"; shift 2 ;;
        --all) ALL=1; shift ;;
        --net) NET=1; shift ;;
        --update-baseline) UPDATE_BASELINE=1; shift ;;
        *)  PATTERN="$1"; shift ;;
    esac
done

# Directories whose reds report the environment, not the backends: RAG/AI need
# local models, http needs the network, tui needs a TTY and a TUI-enabled
# build (without the flag there are no TUI.* symbols at all), forms needs a
# Windows FORMS build and opens real windows, and gfx needs a GFX build and a
# display for the same reason. wasm drives a browser against the page server.
EXCLUDE_DIRS='^tests/(rag|ai|http|tui|forms|gfx|wasm)/'
# A test opens the network when its source calls one of these, or when it
# lives under tests/net. A Node Bus node in the "lan" scope listens on every
# interface (the "local" scope stays on loopback and a local socket).
NET_DIRS='^tests/net/'
NET_CALLS='\b(HTTP\.(SERVER|GET|POST|PUT|DELETE|PATCH|HEAD|REQUEST|FETCH|DOWNLOAD)|NET\.[A-Z]|SOCKET\.|TCP\.|UDP\.|WS\.|WEBSOCKET)|NODE\.JOIN\([^)]*"lan"'

# Every sweep works in a folder of its own: two sweeps at once (two sessions,
# a farm gate) in one shared folder overwrite each other's exes and logs and
# report verdicts neither run earned. The exes (each with a copy of
# jdbrt.dll) go when the sweep ends; the logs stay for reading.
if [ -n "${PARITY_WORK:-}" ]; then
    WORK="$PARITY_WORK"
else
    WORK=$(mktemp -d "${TMPDIR:-/tmp}/jdb_parity.XXXXXX")
fi
mkdir -p "$WORK/exe" "$WORK/log"
trap 'rm -rf "$WORK/exe"' EXIT

# Classify one run: exit code + captured output -> status word.
classify() {
    local code="$1" log="$2"
    if [ "$code" = "124" ] || [ "$code" = "137" ]; then echo "TIMEOUT"; return; fi
    # The pass marker wins: a suite may print "Error #" while exercising TRY/CATCH
    # and still be green.
    # Suites name themselves in the marker ("ALL BNOT TESTS PASSED"), so the
    # pattern allows that middle word. The zero in the count needs a left
    # anchor, or "10 failed" carries "0 failed" inside it and every failure
    # count that ends in a zero reads as a pass.
    if grep -qE 'ALL [A-Z0-9 _-]*TESTS PASSED|(^|[^0-9])0 failed' "$log" 2>/dev/null; then echo "PASS"; return; fi
    # A test that counts its own failures and still exits 0 is only visible in
    # what it printed, and the bank prints it several ways: FAIL with a colon
    # and without, the count before the word and after it, and in German.
    # Three tests were failing in silence behind the narrower pattern.
    if grep -qE '(^|[[:space:]])FAIL([^A-Za-z]|$)|[1-9][0-9]* failed|failed [1-9]|gefallen [1-9]|=== FAILED' \
            "$log" 2>/dev/null; then echo "FAIL"; return; fi
    if [ "$code" = "0" ]; then echo "OK"; return; fi
    echo "FAIL:$code"
}

green() { case "$1" in PASS|OK) return 0 ;; *) return 1 ;; esac; }

# Two logs print the same, line endings and trailing blanks aside. The
# normalized copies go to files: under Git Bash a diff over two process
# substitutions can hang for good once diff stops reading early.
same_output() {
    tr -d '\r' < "$1" | sed 's/[[:space:]]*$//' > "$1.norm"
    tr -d '\r' < "$2" | sed 's/[[:space:]]*$//' > "$2.norm"
    cmp -s "$1.norm" "$2.norm"
    local rc=$?
    rm -f "$1.norm" "$2.norm"
    return $rc
}

# The backends disagree by design in two ways, and neither is a GAP. Prints
# LOOSE or UNSUPPORTED, or nothing when the disagreement is unexplained.
#   design_verdict <source> <compile log> <native log> <native status>
# UNSUPPORTED rests on one phrase: every refusal in llvm_codegen.cpp and
# vm_bridge.cpp says "interpreter-only", and a test that skips its native half
# through OS.FEATURE("INTERPRETER") prints the same words.
# LOOSE is checked, not trusted: an "undeclared variable" that the source does
# declare somewhere is the compiler missing a declaration, which stays a GAP.
design_verdict() {
    local src="$1" clog="$2" nlog="$3" nstat="$4" first name base
    if grep -qa 'interpreter-only' "$clog" "$nlog" 2>/dev/null; then echo "UNSUPPORTED"; return; fi
    [ "$nstat" = "CFAIL" ] || return 0
    first=$(grep -a -m1 -E 'error at [0-9]+:' "$clog")
    case "$first" in
        *"STRICT: untyped DIM "*) echo "LOOSE" ;;
        *"undeclared variable '"*)
            name=$(printf '%s\n' "$first" | sed "s/.*undeclared variable '\([^']*\)'.*/\1/"); base=${name%\$}
            if ! grep -qiE "^[[:space:]]*(DIM|CONST|STATIC|GLOBAL|SHARED|FUNC|SUB|ASYNC|DECLARE)[^A-Za-z0-9_].*(^|[^A-Za-z0-9_])${base}([^A-Za-z0-9_]|\$)|^[[:space:]]*FOR[[:space:]]+(EACH[[:space:]]+)?${base}\\$?[[:space:]]*(=|IN[[:space:]])" "$src"; then
                echo "LOOSE"
            fi ;;
    esac
}

# Runs a program in DIR with a deadline and answers 124 when the deadline
# ended it, as timeout does.
#   run_capped SECONDS DIR PROGRAM [ARGS...]
# timeout ends only the process it started. A test that starts processes of
# its own (OS.EXEC, OS.SPAWN) leaves them running, and a compiled test that
# starts OS.SELF$() starts itself again without end. On Windows the deadline
# therefore ends the whole process tree through taskkill /T while the tree
# is still connected; elsewhere timeout does the job.
run_capped() {
    local secs="$1" dir="$2"; shift 2
    if [ ! -r /proc/self/winpid ] || ! command -v taskkill >/dev/null 2>&1; then
        ( cd "$dir" && exec timeout -k 2 "$secs" "$@" )
        return
    fi
    ( cd "$dir" && exec "$@" ) &
    local pid=$! winpid="" rc watch
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        [ -r "/proc/$pid/winpid" ] && { winpid=$(cat "/proc/$pid/winpid" 2>/dev/null); break; }
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.05
    done
    (
        n=0
        while kill -0 "$pid" 2>/dev/null; do
            if [ "$n" -ge "$secs" ]; then
                [ -n "$winpid" ] && taskkill //F //T //PID "$winpid" >/dev/null 2>&1
                kill -9 "$pid" 2>/dev/null
                exit 1
            fi
            sleep 1
            n=$((n + 1))
        done
        exit 0
    ) </dev/null >/dev/null 2>&1 &
    watch=$!
    wait "$pid"; rc=$?
    wait "$watch" || rc=124
    return "$rc"
}

run_one() {
    local rel="$1"
    local id="${rel//\//_}"; id="${id%.jdb}"

    local abs="$REPO/$rel"
    local ilog="$WORK/log/$id.interp.txt"
    local clog="$WORK/log/$id.compile.txt"
    local nlog="$WORK/log/$id.native.txt"
    # Each test gets its own folder: -c copies jdbrt.dll next to the exe, and
    # a copy landing while another test's exe starts from the same folder
    # makes that exe fail to load.
    local exe="$WORK/exe/$id/$id.exe"
    mkdir -p "$WORK/exe/$id"

    # Capture each exit status into a plain variable on its own line: a `local`
    # declaration is itself a command and would overwrite $? before it is read.
    local istat nstat verdict irc crc nrc

    # Read from the source rather than a list of file names, which would go
    # stale the next time a COM test is added.
    local tmo="$TIMEOUT" started=$SECONDS
    case "$(test_class "$abs")" in
        com)   tmo="$COM_TIMEOUT" ;;
        child) tmo="$CHILD_TIMEOUT" ;;
    esac

    # Run from the repo root, the way the gate does - tests reference their
    # fixtures repo-relative ("tests/foo.json"), so a per-test cwd breaks
    # working tests and makes them look like parity failures.
    run_capped "$tmo" "$REPO" "$JDB" "$rel" >"$ilog" 2>&1 </dev/null
    irc=$?
    istat=$(classify "$irc" "$ilog")

    if ! native_listed "$rel"; then
        if green "$istat"; then verdict="INTERP_ONLY"; else verdict="INTERP_RED"; fi
        printf '%s\t%s\t%s\t%s\n' "$rel" "$istat" "-" "$verdict"
        printf '%d\t%s\n' $((SECONDS - started)) "$rel" >> "$WORK/times.tsv"
        return
    fi

    timeout -k 2 90 "$JDB" -c -o "$exe" "$abs" >"$clog" 2>&1 </dev/null
    crc=$?
    if [ "$crc" -ne 0 ] || [ ! -f "$exe" ]; then
        nstat="CFAIL"
        : >"$nlog"
    else
        run_capped "$tmo" "$REPO" "$exe" >"$nlog" 2>&1 </dev/null
        nrc=$?
        nstat=$(classify "$nrc" "$nlog")
    fi

    case "$rel" in
        *_bad.jdb|*_invalid.jdb)
            # Negative tests: STRICT/EXPLICIT must reject them at compile time.
            if [ "$nstat" = "CFAIL" ]; then
                printf '%s\t%s\t%s\t%s\n' "$rel" "$istat" "$nstat" "XFAIL"
                return
            fi ;;
    esac
    if green "$istat" && green "$nstat"; then
        verdict="OK"
        # Green on both sides is not yet the same answer: a test without
        # asserts, or one whose asserts miss a value, prints what each
        # backend computed. Different output is DIVERGE, unless the
        # interpreter disagrees with itself on a second run (time, random
        # numbers, addresses), which is NONDET and says nothing either way.
        if ! same_output "$ilog" "$nlog"; then
            local ilog2="$WORK/log/$id.interp2.txt"
            run_capped "$tmo" "$REPO" "$JDB" "$rel" >"$ilog2" 2>&1 </dev/null
            if same_output "$ilog" "$ilog2"; then verdict="DIVERGE"; else verdict="NONDET"; fi
        fi
        # A test that skipped its native half says so; green on both sides
        # then proves nothing about parity.
        grep -qa 'interpreter-only' "$nlog" 2>/dev/null && verdict="UNSUPPORTED"
    elif green "$istat"; then
        verdict=$(design_verdict "$abs" "$clog" "$nlog" "$nstat")
        [ -n "$verdict" ] || verdict="GAP"
    elif green "$nstat"; then verdict="NATIVE_ONLY"
    else verdict="BOTH_RED"
    fi

    printf '%s\t%s\t%s\t%s\n' "$rel" "$istat" "$nstat" "$verdict"
    printf '%d\t%s\n' $((SECONDS - started)) "$rel" >> "$WORK/times.tsv"
}

# The class of a test, read from its source rather than a list of names that
# would go stale: com drives an Office application, child starts jdBasic
# itself, plain is everything else.
test_class() {
    if grep -qiI 'CREATEOBJECT' "$1" 2>/dev/null; then echo com; return; fi
    if grep -qiE 'OS\.(EXEC|SPAWN)' "$1" 2>/dev/null &&
       grep -qiE '"-c"|jdbasic' "$1" 2>/dev/null; then echo child; return; fi
    echo plain
}

# The globs of tools/native_sources.txt, one per line.
NATIVE_GLOBS=$(grep -vE '^[[:space:]]*(#|$)' "$REPO/tools/native_sources.txt" | tr -d '\r')
native_listed() {
    local g slashes="${1//[^\/]/}"
    while IFS= read -r g; do
        # In [[ == ]] a * also matches '/'; a glob without ** stays in its
        # own folder, so the path must have as many '/' as the glob.
        if [[ "$g" != *"**"* ]] && [ "${g//[^\/]/}" != "$slashes" ]; then continue; fi
        [[ "$1" == $g ]] && return 0
    done <<< "$NATIVE_GLOBS"
    return 1
}

export -f run_one run_capped classify green same_output design_verdict native_listed test_class
export REPO JDB WORK TIMEOUT COM_TIMEOUT CHILD_TIMEOUT NATIVE_GLOBS

cd "$REPO" || exit 1
# tests/_scratch holds retired files that run in neither backend (see the
# README there). They are kept for reference, never swept.
FOUND=$(git ls-files -- tests | grep '\.jdb$' | grep -v '^tests/_scratch/')

# A module exists to be IMPORTed. Running one standalone proves nothing about
# either backend, so drop those before anything else.
HELPERS=""
LIST=""
while IFS= read -r f; do
    [ -n "$f" ] || continue
    if head -40 "$f" 2>/dev/null | grep -qiE '^[[:space:]]*(EXPORT[[:space:]]+)?MODULE[[:space:]]'; then
        HELPERS="$HELPERS$f"$'\n'
    else
        LIST="$LIST$f"$'\n'
    fi
done <<< "$FOUND"
N_HELPERS=$(printf '%s' "$HELPERS" | grep -c . || true)

N_ENV=0
if [ "$ALL" -eq 0 ]; then
    N_ENV=$(printf '%s' "$LIST" | grep -cE "$EXCLUDE_DIRS" || true)
    LIST=$(printf '%s' "$LIST" | grep -vE "$EXCLUDE_DIRS" || true)
fi

# Split off the tests that open the network: left out by default, the only
# ones run with --net. OUT_OF_SCOPE keeps their names for the baseline.
NET_LIST=""
REST_LIST=""
while IFS= read -r f; do
    [ -n "$f" ] || continue
    if printf '%s\n' "$f" | grep -qE "$NET_DIRS" || grep -qiE "$NET_CALLS" "$f" 2>/dev/null; then
        NET_LIST="$NET_LIST$f"$'\n'
    else
        REST_LIST="$REST_LIST$f"$'\n'
    fi
done <<< "$LIST"
N_NET=$(printf '%s' "$NET_LIST" | grep -c . || true)
if [ "$NET" -eq 1 ]; then
    LIST="$NET_LIST"; OUT_OF_SCOPE="$REST_LIST"
else
    LIST="$REST_LIST"; OUT_OF_SCOPE="$NET_LIST"
fi

[ -n "$PATTERN" ] && LIST=$(printf '%s\n' "$LIST" | grep -- "$PATTERN")

TOTAL=$(printf '%s\n' "$LIST" | grep -c .)

echo "parity: $TOTAL tests, timeout ${TIMEOUT}s (COM ${COM_TIMEOUT}s, child ${CHILD_TIMEOUT}s), jobs $JOBS, work $WORK" >&2

RESULTS="$WORK/results.tsv"
if [ "$JOBS" -gt 1 ]; then
    printf '%s\n' "$LIST" | xargs -P "$JOBS" -I{} bash -c 'run_one "$@"' _ {} > "$RESULTS"
else
    : > "$RESULTS"
    n=0
    while IFS= read -r rel; do
        [ -n "$rel" ] || continue
        n=$((n+1))
        printf '\r[%d/%d] %-60s' "$n" "$TOTAL" "$rel" >&2
        run_one "$rel" >> "$RESULTS"
    done <<< "$LIST"
    echo >&2
fi

sort -o "$RESULTS" "$RESULTS"
[ -n "$OUT" ] && cp "$RESULTS" "$OUT"

echo
echo "=== SCOPE ==="
printf '%-34s %d\n' "run" "$TOTAL"
printf '%-34s %d\n' "skipped: IMPORT helpers" "$N_HELPERS"
if [ "$ALL" -eq 0 ]; then
    printf '%-34s %d   (rag/ai/http/tui/forms/gfx/wasm - rerun with --all)\n' \
        "skipped: needs environment" "$N_ENV"
fi
if [ "$NET" -eq 1 ]; then
    printf '%-34s %d   (--net: only the tests that open the network)\n' "network tests" "$N_NET"
else
    printf '%-34s %d   (open the network - rerun with --net while someone answers the firewall)\n' \
        "skipped: network" "$N_NET"
fi
echo
echo "=== SUMMARY ==="
awk -F'\t' '{v[$4]++} END {for (k in v) printf "%-12s %d\n", k, v[k]}' "$RESULTS" | sort
echo
echo "=== PARITY GAPS (interp green, native red or printing something else) ==="
echo "note: loose source that STRICT/EXPLICIT refuses is LOOSE, a construct the"
echo "      compiler names as interpreter-only is UNSUPPORTED, a test whose"
echo "      interpreter output changes from run to run is NONDET; they sit in the"
echo "      summary above. What is listed here needs a look: GAP (native red) or"
echo "      DIVERGE (both green, different output)."
awk -F'\t' '$4=="GAP" || $4=="DIVERGE" {printf "%-52s interp=%-6s native=%-6s %s\n", $1, $2, $3, $4}' "$RESULTS"
echo
echo "=== SLOWEST (seconds per test: interpreter, compile and compiled run together) ==="
sort -rn "$WORK/times.tsv" 2>/dev/null | head -8 | awk -F'\t' '{printf "%4d  %s\n", $1, $2}'
echo

# Compare against the recorded baseline. A summary count alone hides the case
# where one test regresses while another is fixed, so compare per test.
# One baseline per platform: the Windows one carries the COM and FORMS tests,
# the others their own flag set and binary names.
case "$(uname -s)" in
    Linux)  BASELINE="$REPO/tests/parity_baseline.linux.tsv" ;;
    Darwin) BASELINE="$REPO/tests/parity_baseline.macos.tsv" ;;
    *)      BASELINE="$REPO/tests/parity_baseline.tsv" ;;
esac
rank() { case "$1" in OK|XFAIL|NONDET|INTERP_ONLY) echo 0 ;; LOOSE|UNSUPPORTED) echo 1 ;; NATIVE_ONLY) echo 2 ;; GAP|DIVERGE) echo 3 ;; *) echo 4 ;; esac; }

if [ "$UPDATE_BASELINE" -eq 1 ]; then
    # The rows of the tests this run left out (network or not) stay as recorded.
    {
        cat "$RESULTS"
        if [ -f "$BASELINE" ]; then
            awk -F'\t' 'NR==FNR { if ($0 != "") keep[$0]=1; next } ($1 in keep)' \
                <(printf '%s' "$OUT_OF_SCOPE") "$BASELINE"
        fi
    } | sort > "$WORK/baseline.new"
    cp "$WORK/baseline.new" "$BASELINE"
    echo "baseline updated: $BASELINE"
elif [ -f "$BASELINE" ] && [ -z "$PATTERN" ] && [ "$ALL" -eq 0 ]; then
    echo "=== VS BASELINE ==="
    worse=0; better=0; gone=0; added=0
    while IFS=$'\t' read -r rel istat nstat verdict; do
        [ -n "$rel" ] || continue
        old=$(awk -F'\t' -v r="$rel" '$1==r {print $4}' "$BASELINE")
        if [ -z "$old" ]; then
            added=$((added+1))
            [ "$(rank "$verdict")" -gt 0 ] && \
                printf '  NEW+RED   %-46s %s\n' "$rel" "$verdict"
        elif [ "$(rank "$verdict")" -gt "$(rank "$old")" ]; then
            worse=$((worse+1)); printf '  REGRESSED %-46s %s -> %s\n' "$rel" "$old" "$verdict"
        elif [ "$(rank "$verdict")" -lt "$(rank "$old")" ]; then
            better=$((better+1)); printf '  FIXED     %-46s %s -> %s\n' "$rel" "$old" "$verdict"
        fi
    done < "$RESULTS"
    gone=$(comm -23 <(cut -f1 "$BASELINE" | sort) \
                    <({ cut -f1 "$RESULTS"; printf '%s' "$OUT_OF_SCOPE"; } | sort) | grep -c . || true)
    printf '  regressed %d, fixed %d, new %d, removed %d\n' "$worse" "$better" "$added" "$gone"
    [ "$worse" -eq 0 ] && echo "  no regression against the baseline"
else
    echo "=== VS BASELINE ==="
    echo "  skipped (no baseline, or a pattern/--all narrowed the run)"
fi
echo
echo "results: $RESULTS"
[ "${worse:-0}" -gt 0 ] && exit 1
exit 0
