// The output buffer of the program that hosts the VM. A compiled program on
// Windows has a C runtime of its own, apart from the one in jdbrt.dll, so only
// code of the program can flush what its PRINT wrote.
#pragma once
#include <atomic>
#include <cstddef>

namespace host_output {
// Set by the bridge for a compiled program, null in the interpreter.
inline std::atomic<void (*)()> flush_hook{nullptr};
// Writes text into the program's own stdout. Set by the bridge for a
// compiled program, null in the interpreter.
inline std::atomic<void (*)(const char*, size_t)> write_hook{nullptr};
// How many OUTPUT.CAPTURE_BEGIN of the compiled program are open. While one
// is, what the VM prints goes through write_hook, so the capture holds it.
inline std::atomic<int> capture_depth{0};
}
