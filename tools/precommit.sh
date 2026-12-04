#!/usr/bin/env bash
# precommit.sh - the commit checks at once, on what is staged, so the
# commit afterwards finds their results and does not wait again.
#
#   git add <files>
#   tools/precommit.sh
#   git commit -m "..."
#
# First the build (tools/verify.sh --build-only, which also refreshes
# build_test/). Then three checks run side by side:
#   gate    tools/verify.sh: the four suites on both backends and the smokes,
#           skipped while its marker is newer than every changed code file;
#           stamps .claude/.tests_ok
#   memory  tools/hooks/check_memory.ps1: tests/memory_check.sh when the
#           native compiler or runtime is staged; stamps .claude/.memcheck_ok
#   review  tools/hooks/review_commit.ps1: the review agent on the staged
#           diff; keeps its verdict in .claude/.reviews/
# The hooks are run as the commit would run them, so a staged change that
# passes here passes there. Logs go to tmp/precommit/. Exit 0 when all
# three pass, 1 otherwise.
set -u
cd "$(dirname "$0")/.."
root=$(pwd -W 2>/dev/null || pwd)
logs=tmp/precommit
mkdir -p "$logs"

if git diff --cached --quiet; then
    echo "precommit: nothing is staged; stage the commit's files first" >&2
    exit 1
fi

# The gate runs on the working tree. Code that is changed but not staged is
# tested with this commit without going into it; that is right only when it
# is committed in the same round, so it is named.
unstaged=$(git diff --name-only | grep -E '\.(jdb|cpp|cc|c|h|hpp)$')
if [ -n "$unstaged" ]; then
    echo "precommit: WARNING - the gate also sees these changed files, which are not staged:"
    printf '%s\n' "$unstaged" | sed 's/^/    /'
    echo "precommit: commit them in this round, or set them aside before trusting the gate for this commit"
fi

t0=$(date +%s)
if ! tools/verify.sh --build-only > "$logs/build.log" 2>&1; then
    tail -20 "$logs/build.log"
    echo "precommit: build failed ($logs/build.log)"
    exit 1
fi
echo "precommit: build ready in $(( $(date +%s) - t0 ))s"

# A hook reads the tool call from stdin; this is the call of a plain commit
# of what is staged.
run_hook() {
    printf '{"tool_input":{"command":"git commit"}}' |
        CLAUDE_PROJECT_DIR="$root" powershell -NoProfile -ExecutionPolicy Bypass -File "tools/hooks/$1"
}

# The gate stays valid while no changed code file is newer than its marker,
# so the next ticket of a round does not run it again.
gate_fresh() {
    local marker=.claude/.tests_ok entry st f skip=0
    [ -f "$marker" ] || return 1
    # -z keeps paths with spaces or other characters unquoted; a rename
    # carries its old path as an extra entry, which is skipped.
    while IFS= read -r -d '' entry; do
        if [ "$skip" = 1 ]; then skip=0; continue; fi
        st=${entry:0:2}; f=${entry:3}
        case "$st" in R*|C*) skip=1 ;; esac
        case "$f" in *.jdb|*.cpp|*.cc|*.c|*.h|*.hpp) ;; *) continue ;; esac
        # A deleted code file has no time to compare; the gate runs.
        [ -f "$f" ] || return 1
        [ "$f" -nt "$marker" ] && return 1
    done < <(git status --porcelain=v1 -z -uall)
    return 0
}

# Each check runs in the background and writes its own seconds beside its
# log, so the report shows how long each one took, not when it was waited for.
timed() {
    local name=$1; shift
    local s; s=$(date +%s)
    "$@" > "$logs/$name.log" 2>&1
    local code=$?
    echo $(( $(date +%s) - s )) > "$logs/$name.secs"
    return $code
}
gate_skip() {
    echo "gate is current (.claude/.tests_ok is newer than every changed code file)"
}

declare -A pid
if gate_fresh; then
    timed gate gate_skip & pid[gate]=$!
else
    timed gate tools/verify.sh & pid[gate]=$!
fi
timed memory run_hook check_memory.ps1 & pid[memory]=$!
timed review run_hook review_commit.ps1 & pid[review]=$!

failed=0
for k in gate memory review; do
    wait "${pid[$k]}"; code=$?
    secs=$(cat "$logs/$k.secs" 2>/dev/null || echo "?")
    if [ "$code" = 0 ]; then
        echo "precommit: $k OK (${secs}s)"
    else
        echo "precommit: $k FAILED (${secs}s), $logs/$k.log:"
        tail -15 "$logs/$k.log" | sed 's/^/    /'
        failed=1
    fi
done
# Findings below HIGH do not block, but are worth a look before the commit.
grep -q '"systemMessage"' "$logs/review.log" 2>/dev/null &&
    echo "precommit: review notes in $logs/review.log"
echo "precommit: $( [ "$failed" = 0 ] && echo READY || echo NOT READY ) after $(( $(date +%s) - t0 ))s"
exit "$failed"
