@echo off
rem Plays the film. The figure and the score module are found through JDBASIC_PATH.
cd /d "%~dp0"
set JDBASIC_PATH=%~dp0..\cast;%~dp0..\..\demos\sound
..\..\..uild\jdBasic.exe film.jdb %*
