#!/bin/sh
# Plays the film from its own folder, where it finds assets/. Arguments and
# the FILM_ and POPUP_ variables pass through.
cd "$(dirname "$0")" || exit 1
../../../build/jdBasic.exe film.jdb "$@"
