#!/bin/sh
# Plays the film from the root of the repository. The figure and the score
# module are found through JDBASIC_PATH.
cd "$(dirname "$0")/../../.." || exit 1
here=$(pwd -W 2>/dev/null || pwd)
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) sep=";" ;; *) sep=":" ;; esac
JDBASIC_PATH="$here/jdb/films/cast$sep$here/jdb/demos/sound" build/jdBasic.exe jdb/films/advent/film.jdb "$@"
