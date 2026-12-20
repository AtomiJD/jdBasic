#!/bin/sh
# Plays the film from the root of the repository. The figure and the parts
# of the set are found through JDBASIC_PATH. JDBASIC names the program to
# run it with; it needs a build with GFX OPENGL SOUND.
cd "$(dirname "$0")/../../.." || exit 1
here=$(pwd -W 2>/dev/null || pwd)
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) sep=";" ;; *) sep=":" ;; esac
JDBASIC_PATH="$here/jdb/films/door24_v3$sep$here/jdb/films/cast" "${JDBASIC:-build/jdBasic.exe}" jdb/films/door24_v3/film.jdb "$@"
