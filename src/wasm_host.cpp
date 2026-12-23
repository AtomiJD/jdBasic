// The browser side of a running program: turns for the page and the stop
// request. See wasm_host.h.
#ifdef __EMSCRIPTEN__
#include "wasm_host.h"
#include <emscripten.h>

bool g_wasm_break = false;
static double g_last_turn = 0;   // when the page last had the thread
static double g_last_tick = 0;

// One turn for the page: painting, input, timers. A message comes back in
// well under a millisecond. A timer would take four, as browsers hold nested
// timers back, and a whole second in a tab that is not shown.
EM_ASYNC_JS(void, jdb_turn_js, (void), {
    if (typeof window === 'undefined' || typeof MessageChannel === 'undefined') {
        await new Promise(done => setTimeout(done, 0));
        return;
    }
    if (!Module.jdbTurn) Module.jdbTurn = new MessageChannel();
    const turn = Module.jdbTurn;
    await new Promise(done => { turn.port1.onmessage = done; turn.port2.postMessage(0); });
});

void wasm_sleep(int ms) {
    emscripten_sleep(ms > 0 ? (unsigned)ms : 0);
    g_last_turn = emscripten_get_now();
}

void wasm_wait(int ms) {
    const double end = emscripten_get_now() + ms;
    do {
        double left = end - emscripten_get_now();
        wasm_sleep(left > 50 ? 50 : left > 0 ? (int)(left + 0.999) : 0);
    } while (!g_wasm_break && emscripten_get_now() < end);
}

static void give_turn() {
    jdb_turn_js();
    g_last_turn = emscripten_get_now();
}

void wasm_turn_after(double ms) {
    if (emscripten_get_now() - g_last_turn >= ms) give_turn();
}

bool wasm_tick(int& tick_counter) {
    if (g_wasm_break) return true;
    // Opcodes that work on big arrays take milliseconds each: the next look
    // at the clock then comes after twenty of them.
    const double now = emscripten_get_now();
    if (now - g_last_tick > 25) tick_counter = 180;
    g_last_tick = now;
    const double waited = now - g_last_turn;
    if (waited < 50) return false;
#ifdef OPENGL
    // The browser shows and clears a WebGL canvas at every turn, so a turn in
    // the middle of a frame would flicker. GL.FLIP gives its own.
    extern bool gl_is_active();
    if (gl_is_active() && waited < 500) return false;
#endif
    give_turn();
    g_last_tick = g_last_turn;
    return g_wasm_break;
}

extern "C" {

// Asks the running program to end; the page calls it while the program has
// given the thread away.
EMSCRIPTEN_KEEPALIVE
void jdb_break() { g_wasm_break = true; }

}  // extern "C"
#endif  // __EMSCRIPTEN__
