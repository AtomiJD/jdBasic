#!/bin/sh
# Runs one asset script in Blender on the render machine and fetches what it
# writes. The machine comes from the environment, never from this file:
#   ENDLOS_RENDER_HOST   user@host for ssh/scp
#   ENDLOS_BLENDER       path of the Blender binary there (default below)
#   ENDLOS_REMOTE_DIR    work directory there (default endlos_assets)
# Usage (from jdb/endlos): sh assets/blender/build.sh worker.py OUT1 [OUT2 ...]
# Each OUT is a path below jdb/endlos; it is passed to the script as an
# argument (remote side under the work directory) and copied back.
set -e
: "${ENDLOS_RENDER_HOST:?set ENDLOS_RENDER_HOST to user@host}"
BL="${ENDLOS_BLENDER:-opt/blender-5.3.1-linux-x64/blender}"
RD="${ENDLOS_REMOTE_DIR:-endlos_assets}"
SCRIPT="$1"
shift
HERE="$(dirname "$0")"
ssh "$ENDLOS_RENDER_HOST" "mkdir -p $RD/out"
scp -q "$HERE"/*.py "$ENDLOS_RENDER_HOST:$RD/"
ARGS=""
for o in "$@"; do ARGS="$ARGS out/$(basename "$o")"; done
ssh "$ENDLOS_RENDER_HOST" "cd $RD && ~/$BL -b --factory-startup --python $SCRIPT -- $ARGS 2>&1 | grep -E 'STATS|Error|Traceback|line [0-9]+|^  |Warning' | grep -v 'Blender quit' || true"
for o in "$@"; do scp -q "$ENDLOS_RENDER_HOST:$RD/out/$(basename "$o")" "$o"; done
ssh "$ENDLOS_RENDER_HOST" "cd $RD/out && sha256sum $(for o in "$@"; do printf '%s ' "$(basename "$o")"; done)"
