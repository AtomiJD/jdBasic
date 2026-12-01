#!/usr/bin/env bash
# Scoreboard for epic #1261 stage 5: how much of the untyped-value class -c
# gets right. Run from the repo root, one job at a time. Extra environment
# (JDB_VARIANT=1, JDB_RC_RULE=1) goes to the compiler as given.
#   repro    each tests/variant/repro/t<id>.jdb prints the same with -c as
#            interpreted
#   variant  tests/regression/test_variant_type.jdb compiles and passes natively
#   none     failed checks of tests/regression/test_none_equality.jdb natively
#   df       tests/jdlibs/df_selftest.jdb compiled under JDB_RC_RULE=1, poisoned
cd "$(dirname "$0")/../../.." || exit 2
export PATH="$PWD/build:$PATH"
JDB=./build/jdBasic.exe
[ -x "$JDB" ] || JDB=./build/jdbasic
same=0; total=0; list=""
for f in tests/variant/repro/t*.jdb; do
    total=$((total+1))
    exe="${f%.jdb}.exe"; rm -f "$exe"
    want=$(timeout 60 "$JDB" "$f" 2>&1 | tr -d '\r')
    if ! timeout 180 "$JDB" -c "$f" >/dev/null 2>&1; then list="$list $(basename "$f" .jdb):CFAIL"; continue; fi
    got=$(timeout 60 "./$exe" 2>&1 | tr -d '\r'); rm -f "$exe"
    if [ "$want" = "$got" ]; then same=$((same+1)); else list="$list $(basename "$f" .jdb):DIFF"; fi
done
echo "repro   $same of $total print the same${list:+ (off:$list)}"
f=tests/regression/test_variant_type.jdb; exe="${f%.jdb}.exe"; rm -f "$exe"
if timeout 180 "$JDB" -c "$f" >/dev/null 2>&1; then
    echo "variant $(timeout 60 "./$exe" 2>&1 | grep RESULTS)"; rm -f "$exe"
else echo "variant does not compile"; fi
f=tests/regression/test_none_equality.jdb; exe="${f%.jdb}.exe"; rm -f "$exe"
if timeout 180 "$JDB" -c "$f" >/dev/null 2>&1; then
    echo "none    $(timeout 60 "./$exe" 2>&1 | grep RESULTS)"; rm -f "$exe"
else echo "none    does not compile"; fi
f=tests/jdlibs/df_selftest.jdb; exe="${f%.jdb}.exe"; rm -f "$exe"
if JDB_RC_RULE=1 timeout 300 "$JDB" -c "$f" >/dev/null 2>&1; then
    JDB_RC_POISON=1 timeout 120 "./$exe" >/dev/null 2>&1; rc=$?; rm -f "$exe"
    echo "df      rule+poison exit $rc"
else echo "df      does not compile"; fi
