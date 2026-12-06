@echo off
rem Plays the film from the root of the repository. The figure and the score
rem module are found through JDBASIC_PATH.
cd /d "%~dp0..\..\.."
set JDBASIC_PATH=%CD%\jdbilms\cast;%CD%\jdb\demos\sound
build\jdBasic.exe jdbilmsdventilm.jdb %*
