#!/usr/bin/env bash
# Runs every pattern of tests/leak/leak_patterns.jdb and tests/leak/leak_server.jdb
# (when the build has HTTP) in both backends and
# judges whether the C heap grows with the passes (SYS.HEAP after 1/3, 2/3
# and all of them). A pattern leaks when both thirds grow by more than half
# a byte per pass; a one-off bump that is given back does not count.
#
#   tests/leak_check.sh [rounds]        (default 20000)
#
# Exit 1 when a pattern leaks that tests/leak/known_leaks.txt does not list.
# A listed pattern that has gone flat is reported as FIXED, to be taken off
# the list.
#
# Every run of a pattern is ended after JDB_LEAK_TIMEOUT seconds (default
# 180; the slowest pattern takes about 20) and reported as TIMEOUT, which
# fails the check and stops it there. The server patterns
# listen on the first free port from JDB_LEAK_PORT on; without it the port
# is derived from the path of the repo, so two worktrees start apart and a
# second run in the same tree moves to the next port. A server that finds
# no free port is reported as PORT-TAKEN. Each run works in a folder of its
# own, so two checks can run at once.

set -u
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
jdb="$repo/build/jdBasic.exe"
[ -x "$jdb" ] || jdb="$repo/build/jdbasic"
[ -x "$jdb" ] || jdb="$repo/build/jdBasic"
src="$here/leak/leak_patterns.jdb"
known="$here/leak/known_leaks.txt"
rounds="${1:-20000}"

if [ ! -x "$jdb" ]; then
    echo "build/jdBasic is missing" >&2
    exit 1
fi

limit="${JDB_LEAK_TIMEOUT:-180}"
export JDB_LEAK_TIMEOUT="$limit"
if [ -z "${JDB_LEAK_PORT:-}" ]; then
    sum=$(printf '%s' "$repo" | cksum | cut -d' ' -f1)
    # Slots of the 32 ports a server tries, below the ephemeral ports of
    # Linux (32768) and Windows (49152).
    JDB_LEAK_PORT=$(( 20000 + (sum % 370) * 32 ))
fi
export JDB_LEAK_PORT

work="$repo/build/_leak_check_$$"
rm -rf "$work"
mkdir -p "$work"

# compile_one <name> -> the compiled program of tests/leak/<name>.jdb
compile_one() {
    cp "$here/leak/$1.jdb" "$work/$1.jdb"
    ( cd "$work" && "$jdb" -c "$1.jdb" >"$work/compile_$1.log" 2>&1 )
    for cand in "$work/$1.exe" "$work/$1"; do
        [ -x "$cand" ] && [ ! -d "$cand" ] && echo "$cand" && return
    done
}
native=$(compile_one leak_patterns)
if [ -z "$native" ]; then
    echo "native compile failed:" >&2
    cat "$work/compile_leak_patterns.log" >&2
    exit 1
fi
patterns=$(sed -n 's/^\(ELSE\)\{0,1\}IF pattern\$ = "\([a-z_]*\)" THEN.*/\2/p' "$src")
patterns="$patterns number"

# A program with an HTTP handler is compiled differently as a whole, so its
# patterns live in a file of their own, which names them in a PATTERNS: row.
# A build without HTTP cannot compile it and has nothing to serve.
server_patterns=""
native_server=""
echo 'PRINT OS.FEATURE("HTTP")' > "$work/has_http.jdb"
if ( cd "$work" && "$jdb" has_http.jdb 2>&1 | grep -q TRUE ); then
    native_server=$(compile_one leak_server)
    if [ -z "$native_server" ]; then
        echo "native compile failed:" >&2
        cat "$work/compile_leak_server.log" >&2
        exit 1
    fi
    server_patterns=$(sed -n "s/^' PATTERNS: //p" "$here/leak/leak_server.jdb")
else
    echo "no HTTP in this build: the server patterns are skipped"
fi
patterns="$patterns $server_patterns"

is_known() {
    grep -qE "^$1[[:space:]]+$2([[:space:]]|\$)" "$known"
}

# judge <h1> <h2> <h3> -> "LEAK <bytes/pass>" or "flat"
judge() {
    local d1=$(( $2 - $1 )) d2=$(( $3 - $2 )) floor=$(( rounds / 2 ))
    if [ "$d1" -gt "$floor" ] && [ "$d2" -gt "$floor" ]; then
        echo "LEAK $(( ($3 - $1) / (2 * rounds) ))"
    else
        echo "flat"
    fi
}

# run_pattern <pattern> <backend> -> the HEAP line, TIMEOUT, PORT-TAKEN or
# nothing
run_pattern() {
    local file=leak_patterns bin="$native" out="$work/run_$1_$2.log" code
    case " $server_patterns " in *" $1 "*) file=leak_server; bin="$native_server" ;; esac
    if [ "$2" = interp ]; then
        ( cd "$work" && timeout "$limit" "$jdb" "$file.jdb" "$1" "$rounds" >"$out" 2>&1 )
    else
        ( cd "$work" && timeout "$limit" "$bin" "$1" "$rounds" >"$out" 2>&1 )
    fi
    code=$?
    if [ "$code" -eq 124 ] || [ "$code" -eq 137 ]; then
        echo TIMEOUT
    elif grep -q '^port taken' "$out"; then
        echo PORT-TAKEN
    else
        grep '^HEAP ' "$out"
    fi
}

# report_stuck <pattern> <backend> TIMEOUT|PORT-TAKEN
report_stuck() {
    if [ "$3" = TIMEOUT ]; then
        printf '%-10s %-8s %-12s ended after %s s\n' "$1" "$2" TIMEOUT "$limit"
        timed_out=1
    else
        printf '%-10s %-8s %-12s no free port from %s on\n' "$1" "$2" PORT-TAKEN "$JDB_LEAK_PORT"
        port_taken=1
    fi
}

new=0
timed_out=0
port_taken=0
printf '%-10s %-8s %-12s %s\n' pattern backend verdict "bytes/pass"
for p in $patterns; do
    for backend in interp native; do
        line=$(run_pattern "$p" "$backend")
        if [ "$line" = TIMEOUT ] || [ "$line" = PORT-TAKEN ]; then
            report_stuck "$p" "$backend" "$line"
            [ "$timed_out" -ne 0 ] && break 2
            continue
        fi
        set -- $line
        if [ $# -ne 5 ]; then
            printf '%-10s %-8s %-12s\n' "$p" "$backend" "NO-OUTPUT"
            new=1
            continue
        fi
        read -r verdict per <<<"$(judge "$3" "$4" "$5")"
        # A leak grows on every run. A run that grows once can catch a
        # passing allocation in both windows (closurefunc did, now and then,
        # with a bump of ~23 KB that is given back by the next window), so
        # a growing pattern runs twice more and counts only when both grow.
        if [ "$verdict" = LEAK ]; then
            first="$3 $4 $5"
            for again in 1 2; do
                line=$(run_pattern "$p" "$backend")
                if [ "$line" = TIMEOUT ] || [ "$line" = PORT-TAKEN ]; then
                    verdict=stuck
                    report_stuck "$p" "$backend" "$line"
                    break
                fi
                set -- $line
                if [ $# -ne 5 ] || [ "$(judge "$3" "$4" "$5" | cut -d' ' -f1)" != LEAK ]; then
                    verdict=flat
                    printf '%-10s %-8s %-12s heap %s once, flat on run %d\n' "$p" "$backend" "noise" "$first" "$((again + 1))"
                    break
                fi
            done
        fi
        if [ "$verdict" = stuck ]; then
            [ "$timed_out" -ne 0 ] && break 2
            continue
        fi
        if [ "$verdict" = LEAK ]; then
            if is_known "$backend" "$p"; then
                status="known"
            else
                status="NEW-LEAK"
                new=1
            fi
            printf '%-10s %-8s %-12s %s\n' "$p" "$backend" "$status" "$per"
        else
            status="ok"
            is_known "$backend" "$p" && status="FIXED"
            printf '%-10s %-8s %-12s\n' "$p" "$backend" "$status"
        fi
    done
done

rm -rf "$work"
if [ "$timed_out" -ne 0 ]; then
    echo "RESULT: TIMEOUT (a pattern ran longer than $limit s; the check stopped there)"
fi
if [ "$port_taken" -ne 0 ]; then
    echo "RESULT: port taken (no free port from $JDB_LEAK_PORT on)"
fi
if [ "$new" -ne 0 ]; then
    echo "RESULT: new leak (or a pattern that printed nothing)"
fi
if [ "$timed_out" -ne 0 ] || [ "$port_taken" -ne 0 ] || [ "$new" -ne 0 ]; then
    exit 1
fi
echo "RESULT: no new leak"
