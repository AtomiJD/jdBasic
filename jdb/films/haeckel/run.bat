@echo off
rem Plays the film from its own folder, where the check pictures of
rem FILM_MODE=STILLS are written. Arguments and the FILM_ and HAECKEL_
rem variables pass through.
cd /d "%~dp0"
..\..\..\build\jdBasic.exe film.jdb %*
if errorlevel 1 pause
