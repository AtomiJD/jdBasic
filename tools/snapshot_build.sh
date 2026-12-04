#!/usr/bin/env bash
# Copies what jdBasic needs to run and to compile (-c) from build/ to
# build_test/, so the test author can work while build/ is rebuilt.
set -u
cd "$(dirname "$0")/.."
mkdir -p build_test
for f in build/*.exe build/*.dll build/*.lib build/jdb_runtime.obj build/help.txt build/*.ttf; do
    [ -f "$f" ] && cp -u "$f" build_test/
done
if [ ! -e build_test/lib ]; then
    cmd //c "mklink /J build_test\lib lib" > /dev/null
fi
build_test/jdBasic.exe --version | head -2
