@echo off
setlocal enabledelayedexpansion

REM build_jd3d.bat - the jd3d-kit pack for Windows: the folder for building
REM 3D games and simulations with a coding agent (rules, hooks, skills, MCP
REM tools, asset library, project template) with a jdBasic in runtime\ that
REM has the SCENE engine.
REM
REM   build_jd3d.bat                release build (bumps build_number.txt)
REM   build_jd3d.bat DEV            the same without RELEASE, a dry run
REM   build_jd3d.bat [DEV] <kit>    the kit checkout, else JD3D_KIT, else ..\jd3d-kit
REM
REM The kit is a repository of its own. This script builds the runtime,
REM brings the reference and the shared skills of this checkout into the kit
REM (tools\sync_from_cc.jdb), lets the kit pack what it ships
REM (tools\pack.jdb: the files git tracks), puts the runtime into runtime\,
REM runs the kit's self test inside the pack and zips it.
REM A release build stops when the kit has uncommitted changes, which the
REM sync can cause: run DEV first, commit the kit, then build the release.
REM
REM No SOUND: it puts the sound into the deviceless pull mode and replaces
REM the audio output GFX brings. No NATIVEC: projects of the kit run
REM interpreted, so the pack has no jdbrt.dll and no LLVM.

pushd "%~dp0"

set BUNDLE=jd3d-kit-windows-x64
set OUT=release\%BUNDLE%
set ZIP=release\%BUNDLE%.zip
set FLAGS=GFX IMGUI HTTP MCPSERVER OPENGL JOLT MESHOPT
set REL=RELEASE
set KIT=%JD3D_KIT%
if "%KIT%"=="" set KIT=..\jd3d-kit

:args
if "%~1"=="" goto args_done
if /I "%~1"=="DEV" (set REL=) else (set KIT=%~1)
shift
goto args
:args_done

if not exist "%KIT%\tools\pack.jdb" (
    echo %KIT% is not a jd3d-kit checkout - give its folder or set JD3D_KIT.
    exit /b 1
)
for %%I in ("%KIT%") do set KIT=%%~fI
set HERE=%CD%

echo === build_jd3d: compile [%FLAGS% %REL%] ===
call .\build.bat %FLAGS% %REL%
if errorlevel 1 (
    echo BUILD FAILED - pack not assembled.
    exit /b 1
)
if not exist build\jdBasic.exe (
    echo build\jdBasic.exe missing - pack not assembled.
    exit /b 1
)

echo.
echo === build_jd3d: sync reference and skills into %KIT% ===
build\jdBasic.exe "%KIT%\tools\sync_from_cc.jdb" "%HERE%"
if errorlevel 1 (
    echo SYNC FAILED - pack not assembled.
    exit /b 1
)

echo.
echo === build_jd3d: pack the kit into %OUT% ===
if exist "%OUT%" rmdir /S /Q "%OUT%"
mkdir "%OUT%"
pushd "%KIT%"
"%HERE%\build\jdBasic.exe" tools\pack.jdb "%HERE%\%OUT%"
set PACKED=!errorlevel!
popd
if not "!PACKED!"=="0" (
    echo KIT PACK FAILED - pack not assembled.
    exit /b 1
)
if defined REL (
    findstr /C:"uncommitted" "%OUT%\PACK_INFO.txt" >nul
    if not errorlevel 1 (
        echo The kit has uncommitted changes - commit them there, then build the release again.
        type "%OUT%\PACK_INFO.txt"
        exit /b 1
    )
)

echo.
echo === build_jd3d: runtime into %OUT%\runtime ===
set RT=%OUT%\runtime
mkdir "%RT%"
mkdir "%RT%\lib"
copy /Y build\jdBasic.exe          "%RT%\" >nul
copy /Y build\SDL3.dll             "%RT%\" >nul
copy /Y build\SDL3_ttf.dll         "%RT%\" >nul
copy /Y build\SDL3_image.dll       "%RT%\" >nul
copy /Y build\SDL3_mixer.dll       "%RT%\" >nul
REM Default font for GFX TEXT - looked up next to the EXE at runtime.
copy /Y build\jdbasic_default.ttf  "%RT%\" >nul
copy /Y build\libssl-3-x64.dll     "%RT%\" >nul
copy /Y build\libcrypto-3-x64.dll  "%RT%\" >nul
copy /Y LICENSE.txt                "%RT%\" >nul
copy /Y THIRD_PARTY_LICENSES.txt   "%RT%\" >nul
REM help.txt next to the exe serves jdb_doc and HELP.
copy /Y help.txt                   "%RT%\" >nul
if errorlevel 1 goto failed
REM The modules for IMPORT, found next to the EXE; the kit's tools stand on them.
copy /Y lib\*.jdb "%RT%\lib\" >nul
if errorlevel 1 goto failed
copy /Y lib\*.md  "%RT%\lib\" >nul
if errorlevel 1 goto failed
REM App-local VC++ runtime so the pack runs on a clean Windows without the redist installed.
copy /Y "%SystemRoot%\System32\vcruntime140.dll"   "%RT%\" >nul
copy /Y "%SystemRoot%\System32\vcruntime140_1.dll" "%RT%\" >nul
copy /Y "%SystemRoot%\System32\msvcp140.dll"       "%RT%\" >nul
for %%F in (jdBasic.exe SDL3.dll SDL3_ttf.dll SDL3_image.dll SDL3_mixer.dll jdbasic_default.ttf libssl-3-x64.dll libcrypto-3-x64.dll help.txt lib\assetlib.jdb lib\playtest.jdb lib\texgen.jdb) do (
    if not exist "%RT%\%%F" (
        echo runtime\%%F missing in the pack.
        goto failed
    )
)

echo.
echo === build_jd3d: check the pack from inside it ===
pushd "%OUT%"
set CLAUDE_PROJECT_DIR=%CD%
runtime\jdBasic.exe .claude\hooks\session_start.jdb > "%HERE%\release\%BUNDLE%.check.txt"
set CLAUDE_PROJECT_DIR=
type "%HERE%\release\%BUNDLE%.check.txt"
findstr /C:"runtime has what runtime.lock asks for" "%HERE%\release\%BUNDLE%.check.txt" >nul
if errorlevel 1 (
    popd
    echo The runtime of the pack lacks what runtime.lock asks for.
    goto failed
)
runtime\jdBasic.exe tools\selftest.jdb
set TESTED=!errorlevel!
popd
del "release\%BUNDLE%.check.txt"
if not "!TESTED!"=="0" (
    echo The self test of the kit is red inside the pack.
    goto failed
)

for /f "tokens=*" %%L in ('build\jdBasic.exe --version ^| findstr /b "jdBasic"') do set VERSIONLINE=%%L

echo.
echo === build_jd3d: zip ===
if exist "%ZIP%" del "%ZIP%"
powershell -NoProfile -Command "Compress-Archive -Path '%OUT%\*' -DestinationPath '%ZIP%' -Force"
if errorlevel 1 (
    echo ZIP FAILED.
    exit /b 1
)

for %%I in ("%ZIP%") do set ZIPSIZE=%%~zI
powershell -NoProfile -Command "(Get-FileHash -Algorithm SHA256 '%ZIP%').Hash" > "%ZIP%.sha256"
set /p HASH=<"%ZIP%.sha256"

echo.
echo BUNDLE OK  (!VERSIONLINE!)
type "%OUT%\PACK_INFO.txt"
echo   %ZIP%   (!ZIPSIZE! bytes)
echo   sha256  !HASH!
popd
endlocal
exit /b 0

:failed
echo PACK FAILED - %OUT% is incomplete, no zip written.
popd
endlocal
exit /b 1
