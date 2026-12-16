#!/bin/sh
# Plays the film in a window. "run.sh check" plays it without one and checks
# it; frame numbers behind "check" are kept as pictures in stills. It needs a
# jdBasic with OPENGL and JOLT: FILM_JDBASIC names one, else build is taken.
cd "$(dirname "$0")" || exit 1
"${FILM_JDBASIC:-../../../build/jdBasic.exe}" film.jdb "$@"
