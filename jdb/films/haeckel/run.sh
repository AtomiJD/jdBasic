#!/bin/sh
# Plays the film from its own folder, where the check pictures of
# FILM_MODE=STILLS are written. Arguments and the FILM_ and HAECKEL_
# variables pass through.
cd "$(dirname "$0")" || exit 1
../../../build/jdBasic.exe film.jdb "$@"
