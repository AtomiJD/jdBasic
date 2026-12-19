#pragma once
#include <string>

// Version info - updated by release builds.
// `/DJDBASIC_BUILD_NUM=` and `/DJDBASIC_BUILD_DATE=` are injected by
// build.bat under the RELEASE flag; the fallbacks below kick in only
// for non-RELEASE builds (dev builds, --lint, IDE indexers). Guarded
// with #ifndef so the command-line define isn't redefined here - that
// was the source of the C4005 warning seen in every TU that included
// version.h.
#ifndef JDBASIC_VERSION
#define JDBASIC_VERSION    "1.4"
#endif
#ifndef JDBASIC_BUILD_NUM
#define JDBASIC_BUILD_NUM  "0"
#endif
#ifndef JDBASIC_BUILD_DATE
#define JDBASIC_BUILD_DATE "dev"
#endif

// Feature flags (set by compiler directives)
inline std::string jdbasic_features() {
    std::string f;
#ifdef COM
    if (!f.empty()) f += ", ";
    f += "COM";
#endif
#ifdef HTTP
    if (!f.empty()) f += ", ";
    f += "HTTP";
#endif
#ifdef NET
    if (!f.empty()) f += ", ";
    f += "NET";
#endif
#ifdef USE_SERIAL
    if (!f.empty()) f += ", ";
    f += "Serial";
#endif
#ifdef GFX
    if (!f.empty()) f += ", ";
    f += "GFX";
#endif
#ifdef IMGUI
    if (!f.empty()) f += ", ";
    f += "ImGui";
#endif
#ifdef FORMS
    if (!f.empty()) f += ", ";
    f += "Forms";
#endif
#ifdef OPENGL
    if (!f.empty()) f += ", ";
    f += "GL3.3";
#endif
#if defined(OPENGL) && defined(JOLT)
    if (!f.empty()) f += ", ";
    f += "Jolt";
#endif
#if defined(OPENGL) && defined(MESHOPT)
    if (!f.empty()) f += ", ";
    f += "meshopt";
#endif
#ifdef SOUND_DSP
    if (!f.empty()) f += ", ";
    f += "Sound";
#endif
#ifdef MINIAUDIO
    if (!f.empty()) f += ", ";
    f += "MiniAudio";
#endif
#ifdef FX
    if (!f.empty()) f += ", ";
    f += "FX";
#endif
#ifdef MIDI
    if (!f.empty()) f += ", ";
    f += "MIDI";
#endif
#ifdef ONNX
    if (!f.empty()) f += ", ";
    f += "ONNX";
#endif
#ifdef LLM
    if (!f.empty()) f += ", ";
    f += "LLM";
#endif
#ifdef MCPSERVER
    if (!f.empty()) f += ", ";
    f += "MCP";
#endif
#ifdef SQLITE
    if (!f.empty()) f += ", ";
    f += "SQLite";
#endif
#ifdef JDB_USE_UIA
    if (!f.empty()) f += ", ";
    f += "UIA";
#endif
#ifdef PYTHON
    if (!f.empty()) f += ", ";
    f += "Python";
#endif
#ifdef LLVM_CODEGEN
    if (!f.empty()) f += ", ";
    f += "NativeC";
#endif
#ifdef FTXUI
    if (!f.empty()) f += ", ";
    f += "FTXUI";
#endif
#ifdef TUI
    if (!f.empty()) f += ", ";
    f += "TUI";
#endif
    if (f.empty()) f = "Core";
    return f;
}

inline std::string jdbasic_os() {
#if defined(__EMSCRIPTEN__)
    return "Web";
#elif defined(_WIN32)
  #if defined(_WIN64)
    return "win32 64-bit";
  #else
    return "win32 32-bit";
  #endif
#elif defined(__linux__)
    return "linux";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "unknown";
#endif
}

inline std::string jdbasic_banner() {
    std::string b;
    b += "jdBasic v" JDBASIC_VERSION " (Build " JDBASIC_BUILD_NUM ", " JDBASIC_BUILD_DATE "), OS: " + jdbasic_os() + "\n";
    b += "Features: " + jdbasic_features() + "\n";
    b += "Copyright (c) 2025-2026 Computerwelt AI Solutions LLC.\n";
    b += "All Rights Reserved.\n";
    b += "Type HELP for more infos.\n";
#ifndef __EMSCRIPTEN__
    // Function-key workspace / history / search shortcuts and EXIT are console
    // features the browser REPL does not have.
    b += "[F1-F4 / Ctrl+F1-F4] Workspace  [F5] Run  [F7] History  [F8] Search  EXIT to Quit\n";
#endif
    return b;
}
