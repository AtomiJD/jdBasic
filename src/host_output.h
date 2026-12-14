// The output buffer of the program that hosts the VM. A compiled program on
// Windows has a C runtime of its own, apart from the one in jdbrt.dll, so only
// code of the program can flush what its PRINT wrote.
#pragma once
#include <atomic>

namespace host_output {
// Set by the bridge for a compiled program, null in the interpreter.
inline std::atomic<void (*)()> flush_hook{nullptr};
}
