@echo off
setlocal enabledelayedexpansion

REM The build runs at below-normal priority on half of the logical cores:
REM the script starts itself again through tools\build_limit.ps1, which
REM sets both for every process below it. JDB_BUILD_FULL=1 or a CI runner
REM (CI is set) builds on all cores.
if not defined JDB_BUILD_LIMITED if not defined JDB_BUILD_FULL if not defined CI (
    set JDB_BUILD_LIMITED=1
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build_limit.ps1" "%~f0" %*
    exit /b !errorlevel!
)
REM Build the jdBasic Runtime DLL (jdbrt.dll)
REM This DLL exposes all VM builtins via a C-API for native-compiled executables.

if not defined MSVC set MSVC=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC\14.44.35207
if not defined SDK set SDK=C:\Program Files (x86)\Windows Kits\10
if not defined SDKV set SDKV=10.0.26100.0
set "CC=%MSVC%\bin\Hostx64\x64\cl.exe"

if not exist build mkdir build

set DEFS=/DNDEBUG /DJDRT_EXPORTS
set EXTRA_SRC=
set EXTRA_INC=
set EXTRA_LIB=user32.lib ws2_32.lib iphlpapi.lib gdi32.lib windowscodecs.lib ole32.lib
set EXTRA_LIBPATH=

REM Parse arguments for optional modules.
REM Pass HEADLESS to forbid GFX/IMGUI/OPENGL/HTTP/COM in this build - useful
REM for embed hosts (Godot, etc.) that don't want SDL/ImGui/OpenSSL pulled in.
set HEADLESS=
for %%A in (%*) do (
    if /I "%%A"=="HEADLESS" (
        set HEADLESS=1
        set DEFS=!DEFS! /DHEADLESS
        echo [+] HEADLESS (no GFX, no IMGUI, no OpenGL, no HTTP)
    )
)

for %%A in (%*) do (
    if /I "%%A"=="COM" (
        if defined HEADLESS (
            echo [skip] COM ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DCOM
            set EXTRA_SRC=!EXTRA_SRC! src\com.cpp
            echo [+] COM
        )
    )
    if /I "%%A"=="HTTP" (
        if defined HEADLESS (
            echo [skip] HTTP ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DHTTP
            set EXTRA_SRC=!EXTRA_SRC! src\http.cpp
            set EXTRA_INC=!EXTRA_INC! /I"C:\Program Files\OpenSSL-Win64\include"
            set EXTRA_LIB=!EXTRA_LIB! "C:\Program Files\OpenSSL-Win64\lib\VC\x64\MD\libssl.lib" "C:\Program Files\OpenSSL-Win64\lib\VC\x64\MD\libcrypto.lib"
            echo [+] HTTP
        )
    )
    if /I "%%A"=="NET" (
        set DEFS=!DEFS! /DNET
        set EXTRA_SRC=!EXTRA_SRC! src\net.cpp src\node.cpp
        echo [+] NET
    )
    if /I "%%A"=="GFX" (
        if defined HEADLESS (
            echo [skip] GFX ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DGFX
            set EXTRA_SRC=!EXTRA_SRC! src\graphics.cpp src\sprites.cpp src\tiledmap.cpp
            set EXTRA_INC=!EXTRA_INC! /Ilibs\SDL3-3.4.8\include /Ilibs\SDL3_ttf-3.2.2\include /Ilibs\SDL3_image-3.4.4\include /Ilibs\SDL3_mixer-3.2.2\include /Ilibs\SDL3_mixer-3.2.2\include\SDL3_mixer
            set EXTRA_LIBPATH=!EXTRA_LIBPATH! /LIBPATH:libs\SDL3-3.4.8\lib\x64 /LIBPATH:libs\SDL3_ttf-3.2.2\lib\x64 /LIBPATH:libs\SDL3_image-3.4.4\lib\x64 /LIBPATH:libs\SDL3_mixer-3.2.2\lib\x64
            set EXTRA_LIB=!EXTRA_LIB! SDL3.lib SDL3_ttf.lib SDL3_image.lib SDL3_mixer.lib
            echo [+] GFX
        )
    )
    if /I "%%A"=="IMGUI" (
        if defined HEADLESS (
            echo [skip] IMGUI ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DIMGUI
            set EXTRA_SRC=!EXTRA_SRC! libs\imgui\imgui.cpp libs\imgui\imgui_draw.cpp libs\imgui\imgui_tables.cpp libs\imgui\imgui_widgets.cpp libs\imgui\backends\imgui_impl_sdl3.cpp libs\imgui\backends\imgui_impl_sdlrenderer3.cpp
            set EXTRA_INC=!EXTRA_INC! /Ilibs\imgui /Ilibs\imgui\backends
            echo [+] ImGui
        )
    )
    if /I "%%A"=="FORMS" (
        if defined HEADLESS (
            echo [skip] FORMS ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DFORMS
            set EXTRA_SRC=!EXTRA_SRC! src\forms_win32.cpp
            set EXTRA_LIB=!EXTRA_LIB! comctl32.lib
            echo [+] Forms - native Win32 windows and controls
        )
    )
    if /I "%%A"=="OPENGL" (
        if defined HEADLESS (
            echo [skip] OPENGL ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DOPENGL
            set EXTRA_SRC=!EXTRA_SRC! src\opengl.cpp src\scene.cpp src\scene_core.cpp src\scene_shapes.cpp src\scene_file.cpp src\scene_gltf.cpp src\scene_model.cpp src\scene_font.cpp src\scene_pick.cpp src\scene_tape.cpp src\scene_gl.cpp
            set EXTRA_LIB=!EXTRA_LIB! opengl32.lib
            set HAVE_OPENGL=1
            echo [+] OpenGL 3.3 Core
        )
    )
    if /I "%%A"=="JOLT" (
        if defined HEADLESS (
            echo [skip] JOLT ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DJOLT /DJPH_CROSS_PLATFORM_DETERMINISTIC /DJPH_OBJECT_LAYER_BITS=16 /DJPH_USE_SSE4_1 /DJPH_USE_SSE4_2
            set EXTRA_INC=!EXTRA_INC! /Ilibs\jolt
            set EXTRA_LIBPATH=!EXTRA_LIBPATH! /LIBPATH:libs\jolt\out\Distribution
            set EXTRA_LIB=!EXTRA_LIB! Jolt.lib
            set EXTRA_SRC=!EXTRA_SRC! src\scene_physics.cpp
            set HAVE_JOLT=1
            echo [+] Jolt Physics
        )
    )
    if /I "%%A"=="MESHOPT" (
        if defined HEADLESS (
            echo [skip] MESHOPT ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DMESHOPT
            set EXTRA_SRC=!EXTRA_SRC! libs\meshoptimizer\vertexcodec.cpp libs\meshoptimizer\indexcodec.cpp libs\meshoptimizer\vertexfilter.cpp
            set HAVE_MESHOPT=1
            echo [+] meshoptimizer
        )
    )
    if /I "%%A"=="SERIAL" (
        set DEFS=!DEFS! /DUSE_SERIAL
        set EXTRA_SRC=!EXTRA_SRC! src\serial.cpp
        echo [+] Serial
    )
    if /I "%%A"=="LLM" (
        if defined HEADLESS (
            echo [skip] LLM ignored in HEADLESS build
        ) else (
            set DEFS=!DEFS! /DLLM
            set EXTRA_INC=!EXTRA_INC! /Ilibs\llama
            set EXTRA_LIBPATH=!EXTRA_LIBPATH! /LIBPATH:libs\llama
            set EXTRA_LIB=!EXTRA_LIB! llama.lib ggml.lib ggml-base.lib
            echo [+] LLM - llama.cpp
        )
    )
    if /I "%%A"=="ONNX" (
        set DEFS=!DEFS! /DONNX
        set EXTRA_INC=!EXTRA_INC! /Ilibs\onnxruntime\include
        set EXTRA_LIBPATH=!EXTRA_LIBPATH! /LIBPATH:libs\onnxruntime\lib
        set EXTRA_LIB=!EXTRA_LIB! onnxruntime.lib
        echo [+] ONNX Runtime - AI Inference
    )
    if /I "%%A"=="SOUND" (
        REM Sequencer DSP without an SDL device - the host pulls via SOUND.RENDER.
        set DEFS=!DEFS! /DSOUND_DSP
        echo [+] SOUND - sequencer DSP, pull mode, no device
    )
    if /I "%%A"=="FX" (
        set DEFS=!DEFS! /DFX
        echo [+] FX - WAV I/O + effects chain, self-contained no external libs
    )
    if /I "%%A"=="MINIAUDIO" (
        set DEFS=!DEFS! /DMINIAUDIO
        set EXTRA_INC=!EXTRA_INC! /Ilibs\miniaudio
        echo [+] MINIAUDIO - realtime audio device engine
    )
    if /I "%%A"=="MIDI" (
        set DEFS=!DEFS! /DMIDI /D__WINDOWS_MM__
        set EXTRA_SRC=!EXTRA_SRC! libs\rtmidi\RtMidi.cpp
        set EXTRA_INC=!EXTRA_INC! /Ilibs\rtmidi
        set EXTRA_LIB=!EXTRA_LIB! winmm.lib
        echo [+] MIDI - RtMidi WinMM
    )
    if /I "%%A"=="PYTHON" (
        set DEFS=!DEFS! /DPYTHON
        set WANT_PYTHON=1
        echo [+] Python - embedded CPython interpreter
    )
    if /I "%%A"=="UIA" (
        set DEFS=!DEFS! /DJDB_USE_UIA
        set EXTRA_SRC=!EXTRA_SRC! src\uia.cpp
        echo [+] UIA - Windows UI Automation client
    )
    if /I "%%A"=="SQLITE" (
        set DEFS=!DEFS! /DSQLITE
        set EXTRA_SRC=!EXTRA_SRC! src\sql.cpp
        set EXTRA_INC=!EXTRA_INC! /Ibridges\sqlitebridge
        set WANT_SQLITE=1
        echo [+] SQLite - embedded database engine
    )
    if /I "%%A"=="FTXUI" (
        REM /D UNICODE/_UNICODE matches the ftxui.lib ABI (same rule as build.bat).
        set DEFS=!DEFS! /DFTXUI /DUNICODE /D_UNICODE
        set EXTRA_INC=!EXTRA_INC! /Ilibs\ftxui\include
        if not exist libs\ftxui\build\ftxui.lib (
            echo [+] FTXUI lib missing - building one-time...
            call build_ftxui.bat
        )
        set EXTRA_LIB=!EXTRA_LIB! libs\ftxui\build\ftxui.lib
        set HAVE_FTXUI=1
        echo [+] FTXUI
    )
    if /I "%%A"=="TUI" (
        set DEFS=!DEFS! /DTUI /DUNICODE /D_UNICODE
        set EXTRA_SRC=!EXTRA_SRC! src\tui.cpp src\tui_state.cpp
        set WANT_TUI=1
        echo [+] TUI
    )
)

REM MESHOPT decodes meshes for SCENE, which comes with OPENGL.
if defined HAVE_MESHOPT if not defined HAVE_OPENGL (
    echo [!] MESHOPT needs OPENGL - aborting. Pass GFX OPENGL MESHOPT together.
    exit /b 1
)

REM TUI implies FTXUI, pull the lib in if only TUI was passed.
if defined WANT_TUI if not defined HAVE_FTXUI (
    set DEFS=!DEFS! /DFTXUI /DUNICODE /D_UNICODE
    set EXTRA_INC=!EXTRA_INC! /Ilibs\ftxui\include
    if not exist libs\ftxui\build\ftxui.lib (
        echo [+] FTXUI lib missing - building one-time...
        call build_ftxui.bat
    )
    set EXTRA_LIB=!EXTRA_LIB! libs\ftxui\build\ftxui.lib
    set HAVE_FTXUI=1
    echo [+] TUI implies FTXUI - lib auto-enabled
)

REM PYTHON embeds CPython. Resolve the interpreter home the way build.bat does
REM - JDB_PYTHON_HOME wins, else the per-user pythoncore package - and wire its
REM headers plus import lib.
if defined WANT_PYTHON (
    if defined JDB_PYTHON_HOME (
        set "PYHOME=%JDB_PYTHON_HOME%"
    ) else (
        set "PYHOME=%LOCALAPPDATA%\python\pythoncore-3.14-64"
    )
    if not exist "!PYHOME!\include\Python.h" (
        echo [!] PYTHON needs CPython dev headers at !PYHOME!\include\Python.h
        echo     Set JDB_PYTHON_HOME to a Python install with include\ + libs\
        exit /b 1
    )
    set EXTRA_INC=!EXTRA_INC! /I"!PYHOME!\include"
    set EXTRA_LIBPATH=!EXTRA_LIBPATH! /LIBPATH:"!PYHOME!\libs"
    set EXTRA_LIB=!EXTRA_LIB! python314.lib
    echo [+] Python home: !PYHOME!
)

REM ftxui.lib is /MD; mixing /MT vm_bridge with /MD ftxui hits LNK2038.
REM Match the CRT whenever FTXUI is in the mix.
set CRT_FLAG=/MT
if defined HAVE_FTXUI set CRT_FLAG=/MD
REM Jolt.lib is built /MD as well.
if defined HAVE_JOLT set CRT_FLAG=/MD

REM SQLITE: the amalgamation obj must match the DLL's CRT, so each CRT
REM variant gets its own cached obj (build.bat's /MD exe reuses sqlite3.obj).
if defined WANT_SQLITE (
    if not exist bridges\sqlitebridge\sqlite3.c (
        echo [!] SQLITE needs the amalgamation - download sqlite3.c/sqlite3.h
        echo     from https://sqlite.org/download.html into bridges\sqlitebridge\
        exit /b 1
    )
    if "!CRT_FLAG!"=="/MD" (
        if not exist build\sqlite3.obj (
            echo [+] Compiling SQLite amalgamation one-time /MD...
            "%CC%" /nologo /c /O2 /MD /I"%MSVC%\include" /I"%SDK%\Include\%SDKV%\ucrt" /I"%SDK%\Include\%SDKV%\um" /I"%SDK%\Include\%SDKV%\shared" /Ibridges\sqlitebridge /Fo:build\sqlite3.obj bridges\sqlitebridge\sqlite3.c
        )
        set EXTRA_LIB=!EXTRA_LIB! build\sqlite3.obj
    ) else (
        if not exist build\sqlite3_mt.obj (
            echo [+] Compiling SQLite amalgamation one-time /MT...
            "%CC%" /nologo /c /O2 /MT /I"%MSVC%\include" /I"%SDK%\Include\%SDKV%\ucrt" /I"%SDK%\Include\%SDKV%\um" /I"%SDK%\Include\%SDKV%\shared" /Ibridges\sqlitebridge /Fo:build\sqlite3_mt.obj bridges\sqlitebridge\sqlite3.c
        )
        set EXTRA_LIB=!EXTRA_LIB! build\sqlite3_mt.obj
    )
)

echo Building jdbrt.dll ...

REM /MP16: parallel compile with 16 processes; see build.bat.
"%CC%" /std:c++17 /O2 /fp:fast /EHa /MP16 %CRT_FLAG% %DEFS% /LD ^
  /I"%MSVC%\include" ^
  /I"%SDK%\Include\%SDKV%\ucrt" ^
  /I"%SDK%\Include\%SDKV%\um" ^
  /I"%SDK%\Include\%SDKV%\shared" ^
  /Isrc /Ilibs\eigen !EXTRA_INC! ^
  src\vm_bridge.cpp src\vm.cpp src\vm_builtins_math.cpp src\vm_builtins_string.cpp src\vm_builtins_data.cpp src\vm_builtins_array.cpp src\vm_builtins_datetime.cpp src\vm_builtins_codec.cpp src\vm_builtins_console.cpp src\vm_builtins_file.cpp src\vm_builtins_system.cpp src\vm_builtins_async.cpp src\lexer.cpp src\parser.cpp src\compiler.cpp src\console.cpp src\editor.cpp src\dap.cpp src\ffi.cpp src\sound.cpp src\audio_fx.cpp src\midi.cpp src\audio_io.cpp src\gui.cpp src\ai.cpp src\llm.cpp src\channels.cpp src\file_streams.cpp src\pcode.cpp src\jdb_embed_api.cpp src\numerics.cpp src\screencap.cpp src\image_meta.cpp src\pybridge.cpp !EXTRA_SRC! ^
  /Fe:build\jdbrt.dll ^
  /Fo:build\ ^
  /link ^
  /LIBPATH:"%MSVC%\lib\x64" ^
  /LIBPATH:"%SDK%\Lib\%SDKV%\ucrt\x64" ^
  /LIBPATH:"%SDK%\Lib\%SDKV%\um\x64" ^
  !EXTRA_LIBPATH! ^
  !EXTRA_LIB!

if %ERRORLEVEL%==0 (
    echo.
    echo BUILD OK: build\jdbrt.dll
    echo   Exports: jdrt_*       native-EXE  -^> runtime bridge
    echo            jdb_embed_*  host app    -^> embedded VM
    REM Copy llama.cpp runtime DLLs next to jdbrt so AI.* loads work.
    if exist libs\llama\llama.dll (
        copy /Y libs\llama\llama.dll build\ >nul 2>&1
        copy /Y libs\llama\ggml.dll build\ >nul 2>&1
        copy /Y libs\llama\ggml-base.dll build\ >nul 2>&1
        copy /Y libs\llama\ggml-cpu*.dll build\ >nul 2>&1
        copy /Y libs\llama\ggml-cuda.dll build\ >nul 2>&1
        copy /Y libs\llama\cublas64_12.dll build\ >nul 2>&1
        copy /Y libs\llama\cublasLt64_12.dll build\ >nul 2>&1
        copy /Y libs\llama\cudart64_12.dll build\ >nul 2>&1
        echo LLM DLLs copied to build\
    )
) else (
    echo.
    echo BUILD FAILED
)
