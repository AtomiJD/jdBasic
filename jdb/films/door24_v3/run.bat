@echo off
rem Plays the film from the root of the repository. The figure and the parts
rem of the set are found through JDBASIC_PATH. JDBASIC names the program to
rem run it with; it needs a build with GFX OPENGL SOUND.
cd /d "%~dp0..\..\.."
set JDBASIC_PATH=%CD%\jdb\films\door24_v3;%CD%\jdb\films\cast
if "%JDBASIC%"=="" set JDBASIC=build\jdBasic.exe
"%JDBASIC%" jdb\films\door24_v3\film.jdb %*
