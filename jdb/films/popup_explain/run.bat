@echo off
rem Plays the film from its own folder, where it finds assets/. Arguments and
rem the FILM_ and POPUP_ variables pass through.
cd /d "%~dp0"
..\..\..\build\jdBasic.exe film.jdb %*
