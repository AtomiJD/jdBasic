@echo off
rem Plays the film in a window. "run.bat check" plays it without one and
rem checks it; frame numbers behind "check" are kept as pictures in stills.
rem It needs a jdBasic with OPENGL and JOLT: FILM_JDBASIC names one, else
rem the one in build is taken.
cd /d "%~dp0"
if not defined FILM_JDBASIC set "FILM_JDBASIC=..\..\..\build\jdBasic.exe"
"%FILM_JDBASIC%" film.jdb %*
if errorlevel 1 pause
