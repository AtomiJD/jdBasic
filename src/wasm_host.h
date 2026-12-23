// How the interpreter shares the browser's one thread with the page, and how
// the page ends a running program. Empty outside the Emscripten build.
#pragma once
#ifdef __EMSCRIPTEN__

// Set by jdb_break() from the page, cleared when the next run starts. While
// it is set no code runs: every loop that waits ends, and the VM halts.
extern bool g_wasm_break;

// Waits at least ms milliseconds while the page keeps working.
void wasm_sleep(int ms);

// The same in slices, so that a stop ends a long wait.
void wasm_wait(int ms);

// Gives the page a turn when the last one is longer than ms ago.
void wasm_turn_after(double ms);

// Called by the VM every few hundred opcodes with its opcode counter; gives
// the page a turn when one is due. True when the program has to end.
bool wasm_tick(int& tick_counter);

#endif  // __EMSCRIPTEN__
