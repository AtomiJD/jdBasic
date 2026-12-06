@echo off
rem Plays the film from the root of the repository. The figure, the score
rem module and the parts shared with the first version are found through
rem JDBASIC_PATH.
cd /d "%~dp0..\..\.."
set JDBASIC_PATH=%CD%\jdbilms\cast;%CD%\jdb\demos\sound;%CD%\jdbilmsdvent
build\jdBasic.exe jdbilms\door24_v2ilm.jdb %*
