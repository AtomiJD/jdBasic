// TAPE.*: the input of a session frame by frame, recorded to a file, played
// back from it, or fed by the program.
#if defined(OPENGL)
#include <SDL3/SDL.h>

#include "vm.h"
#include "errors.h"
#include "scene_core.h"
#include "scene_file.h"
#include "scene_tape.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern void gfx_tape_switch(bool on);
extern std::vector<SDL_Event> gfx_tape_take();
extern void gfx_tape_hand_out(const SDL_Event& ev);
extern bool gfx_tape_key(int scancode);
extern bool gfx_tape_button(int button);
extern float gfx_tape_mouse(int axis);

namespace {

const size_t kMostEntries = 10000000;
const size_t kLargestFile = 512u * 1024u * 1024u;
const size_t kMostInFrame = 10000;
const size_t kLongestLine = 200;
const double kFarthest = 1000000;

enum class Mode { Off, Record, Replay, Bot };
enum class Kind : uint8_t { Frame, KeyDown, KeyUp, Move, ButtonDown, ButtonUp, Quit };

// One line of a tape: the start of a frame or one event in it.
struct Entry {
    Kind kind = Kind::Frame;
    int32_t a = 0, b = 0;
    float x = 0, y = 0;
};

struct Tape {
    Mode mode = Mode::Off;
    std::string path;
    double step = 1.0 / 60.0;
    std::vector<Entry> entries;
    std::vector<Entry> fed;
    size_t at = 0;
    int64_t frame = 0;
    int64_t frames = 0;
    int64_t events = 0;
};

Tape g_tape;
bool g_in_frame = false;
// The VM whose program started the mode; its reset ends it.
VM* g_owner = nullptr;
// The side of the thread that started the mode, as scene::thread_side names
// it; the frames, the fed input and the stop are its alone.
const void* g_side = nullptr;
std::recursive_mutex g_lock;

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

const char* mode_name(Mode m) {
    switch (m) {
        case Mode::Record: return "record";
        case Mode::Replay: return "replay";
        case Mode::Bot: return "bot";
        default: return "off";
    }
}

double number_in(const Value& v, const char* what, const char* fn) {
    switch (v.type) {
        case ValueType::BYTE: case ValueType::INT16: case ValueType::INT32: case ValueType::INT64:
        case ValueType::FLOAT16: case ValueType::FLOAT32: case ValueType::FLOAT64:
            break;
        default:
            fail(fn, std::string(what) + " must be a number");
    }
    const double d = v.to_double();
    if (!std::isfinite(d)) fail(fn, std::string(what) + " must be a finite number");
    return d;
}

std::string text_in(const Value& v, const char* what, const char* fn) {
    if (v.type != ValueType::STRING) fail(fn, std::string(what) + " must be a string");
    return v.as_string()->data;
}

bool flag_in(const Value& v, const char* fn) {
    if (v.type != ValueType::BOOLEAN) fail(fn, "\"down\" must be TRUE or FALSE");
    return v.to_bool();
}

double step_in(const std::vector<Value>& args, size_t index, const char* fn) {
    if (args.size() <= index) return 1.0 / 60.0;
    const double step = number_in(args[index], "the step", fn);
    if (step < 0.001 || step > 1) fail(fn, "the step must be between 0.001 and 1 second");
    return step;
}

// Raises on a thread other than the one that started the mode that is on.
void one_thread(const char* fn) {
    if (g_tape.mode != Mode::Off && scene::thread_side() != g_side)
        fail(fn, "a tape is used from one thread, the one that started it");
}

void begin(Mode mode, VM* owner, const char* fn) {
    if (g_tape.mode != Mode::Off) fail(fn, std::string("a tape is on already (") + mode_name(g_tape.mode) + ")");
    g_tape = Tape();
    g_tape.mode = mode;
    g_owner = owner;
    g_side = scene::thread_side();
    gfx_tape_switch(true);
    scene::clock_set(0);
}

SDL_Event event_of(const Entry& e) {
    SDL_Event ev;
    std::memset(&ev, 0, sizeof(ev));
    switch (e.kind) {
        case Kind::KeyDown:
        case Kind::KeyUp:
            ev.type = e.kind == Kind::KeyDown ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            ev.key.scancode = (SDL_Scancode)e.a;
            ev.key.key = (SDL_Keycode)(uint32_t)e.b;
            ev.key.down = e.kind == Kind::KeyDown;
            break;
        case Kind::Move:
            ev.type = SDL_EVENT_MOUSE_MOTION;
            ev.motion.x = e.x;
            ev.motion.y = e.y;
            break;
        case Kind::ButtonDown:
        case Kind::ButtonUp:
            ev.type = e.kind == Kind::ButtonDown ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            ev.button.button = (Uint8)e.a;
            ev.button.down = e.kind == Kind::ButtonDown;
            ev.button.x = e.x;
            ev.button.y = e.y;
            break;
        default:
            ev.type = SDL_EVENT_QUIT;
            break;
    }
    return ev;
}

// What the window sent, as an entry. FALSE for what a tape does not keep.
bool entry_of(const SDL_Event& ev, Entry& e) {
    switch (ev.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if ((int)ev.key.scancode < 1 || (int)ev.key.scancode >= SDL_SCANCODE_COUNT) return false;
            e.kind = ev.type == SDL_EVENT_KEY_DOWN ? Kind::KeyDown : Kind::KeyUp;
            e.a = (int32_t)ev.key.scancode;
            e.b = (int32_t)(uint32_t)ev.key.key;
            return true;
        case SDL_EVENT_MOUSE_MOTION:
            e.kind = Kind::Move;
            e.x = ev.motion.x;
            e.y = ev.motion.y;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (ev.button.button < 1 || ev.button.button > 5) return false;
            e.kind = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? Kind::ButtonDown : Kind::ButtonUp;
            e.a = ev.button.button;
            e.x = ev.button.x;
            e.y = ev.button.y;
            break;
        case SDL_EVENT_QUIT:
            e.kind = Kind::Quit;
            return true;
        default:
            return false;
    }
    return std::isfinite(e.x) && std::isfinite(e.y) && std::fabs(e.x) <= kFarthest && std::fabs(e.y) <= kFarthest;
}

// A key that is down is not pressed again, one that is up not let go.
bool changes_state(const Entry& e) {
    if (e.kind == Kind::KeyDown) return !gfx_tape_key(e.a);
    if (e.kind == Kind::KeyUp) return gfx_tape_key(e.a);
    if (e.kind == Kind::ButtonDown) return !gfx_tape_button(e.a);
    if (e.kind == Kind::ButtonUp) return gfx_tape_button(e.a);
    return true;
}

void keep(const Entry& e, const char* fn) {
    if (g_tape.mode != Mode::Record) return;
    if (g_tape.entries.size() >= kMostEntries) fail(fn, "a tape holds at most 10000000 frames and events");
    g_tape.entries.push_back(e);
}

void hand_out(const Entry& e, const char* fn) {
    if (!changes_state(e)) return;
    keep(e, fn);
    gfx_tape_hand_out(event_of(e));
    g_tape.events++;
}

// ── the file ────────────────────────────────────────────

void write_file(const char* fn) {
    std::string out;
    char line[96];
    std::snprintf(line, sizeof(line), "jdtape 1 %.17g\n", g_tape.step);
    out += line;
    for (const Entry& e : g_tape.entries) {
        switch (e.kind) {
            case Kind::Frame: std::snprintf(line, sizeof(line), "f\n"); break;
            case Kind::KeyDown: std::snprintf(line, sizeof(line), "kd %d %u\n", e.a, (unsigned)e.b); break;
            case Kind::KeyUp: std::snprintf(line, sizeof(line), "ku %d %u\n", e.a, (unsigned)e.b); break;
            case Kind::Move: std::snprintf(line, sizeof(line), "mm %.9g %.9g\n", e.x, e.y); break;
            case Kind::ButtonDown: std::snprintf(line, sizeof(line), "md %d %.9g %.9g\n", e.a, e.x, e.y); break;
            case Kind::ButtonUp: std::snprintf(line, sizeof(line), "mu %d %.9g %.9g\n", e.a, e.x, e.y); break;
            default: std::snprintf(line, sizeof(line), "q\n"); break;
        }
        out += line;
    }
    scene::write_file(g_tape.path, out, fn);
}

// The numbers of one line after its word. FALSE when one is missing, is not
// a number, or something follows the last.
bool numbers_of(const char* text, double* out, int count) {
    const char* p = text;
    for (int i = 0; i < count; i++) {
        char* end = nullptr;
        const double d = std::strtod(p, &end);
        if (end == p || !std::isfinite(d)) return false;
        out[i] = d;
        p = end;
    }
    while (*p == ' ' || *p == '\t') p++;
    return *p == 0;
}

bool whole(double d, double lo, double hi) { return d >= lo && d <= hi && d == std::floor(d); }

void read_file(const std::string& path, const char* fn) {
    std::ifstream f(scene::file_path(path, fn), std::ios::binary);
    if (!f) fail(fn, "cannot read " + path);
    std::string data;
    char block[65536];
    while (f.read(block, sizeof(block)) || f.gcount() > 0) {
        if (data.size() + (size_t)f.gcount() > kLargestFile) fail(fn, "a tape is at most 512 MB");
        data.append(block, (size_t)f.gcount());
    }

    std::vector<Entry> entries;
    int64_t frames = 0;
    double step = 0;
    size_t start = 0;
    int64_t number = 0;
    size_t in_frame = 0;
    while (start < data.size()) {
        size_t end = data.find('\n', start);
        if (end == std::string::npos) end = data.size();
        if (end - start > kLongestLine) fail(fn, "line " + std::to_string(number + 1) + " of the tape is too long");
        std::string line = data.substr(start, end - start);
        start = end + 1;
        number++;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find('\0') != std::string::npos) fail(fn, "line " + std::to_string(number) + " of the tape is not text");
        const std::string where = "line " + std::to_string(number) + " of the tape: ";
        if (number == 1) {
            double head[2];
            if (line.compare(0, 7, "jdtape ") != 0 || !numbers_of(line.c_str() + 7, head, 2))
                fail(fn, path + " is not a tape");
            if (head[0] != 1) fail(fn, where + "not a tape of version 1");
            if (head[1] < 0.001 || head[1] > 1) fail(fn, where + "the step must be between 0.001 and 1 second");
            step = head[1];
            continue;
        }
        if (line.empty()) continue;
        if (entries.size() >= kMostEntries) fail(fn, where + "a tape holds at most 10000000 frames and events");
        Entry e;
        double v[3];
        if (line == "f") {
            frames++;
            in_frame = 0;
        } else if (++in_frame > kMostInFrame) {
            fail(fn, where + "a frame holds at most 10000 events");
        } else if (frames == 0) {
            fail(fn, where + "an event before the first frame");
        } else if (line == "q") {
            e.kind = Kind::Quit;
        } else if (line.compare(0, 3, "kd ") == 0 || line.compare(0, 3, "ku ") == 0) {
            if (!numbers_of(line.c_str() + 3, v, 2) || !whole(v[0], 1, SDL_SCANCODE_COUNT - 1) || !whole(v[1], 0, 4294967295.0))
                fail(fn, where + "a key needs a scancode from 1 to 511 and a keycode");
            e.kind = line[1] == 'd' ? Kind::KeyDown : Kind::KeyUp;
            e.a = (int32_t)v[0];
            e.b = (int32_t)(uint32_t)v[1];
        } else if (line.compare(0, 3, "mm ") == 0) {
            if (!numbers_of(line.c_str() + 3, v, 2) || std::fabs(v[0]) > kFarthest || std::fabs(v[1]) > kFarthest)
                fail(fn, where + "a move needs two numbers within 1000000");
            e.kind = Kind::Move;
            e.x = (float)v[0];
            e.y = (float)v[1];
        } else if (line.compare(0, 3, "md ") == 0 || line.compare(0, 3, "mu ") == 0) {
            if (!numbers_of(line.c_str() + 3, v, 3) || !whole(v[0], 1, 5) || std::fabs(v[1]) > kFarthest || std::fabs(v[2]) > kFarthest)
                fail(fn, where + "a button needs a number from 1 to 5 and a position within 1000000");
            e.kind = line[1] == 'd' ? Kind::ButtonDown : Kind::ButtonUp;
            e.a = (int32_t)v[0];
            e.x = (float)v[1];
            e.y = (float)v[2];
        } else {
            fail(fn, where + "not a line of a tape");
        }
        entries.push_back(e);
    }
    if (number == 0) fail(fn, path + " is not a tape");
    g_tape.entries.swap(entries);
    g_tape.frames = frames;
    g_tape.step = step;
}

void feed(const Entry& e, const char* fn) {
    if (g_tape.mode == Mode::Off) fail(fn, "no tape is on");
    one_thread(fn);
    if (g_tape.mode == Mode::Replay) fail(fn, "a replay takes its input from the file");
    if (g_tape.fed.size() >= kMostInFrame) fail(fn, "a frame holds at most 10000 events");
    g_tape.fed.push_back(e);
}

}  // namespace

void tape_reset(VM* who) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (g_tape.mode == Mode::Off || who != g_owner) return;
    g_tape = Tape();
    g_in_frame = false;
    g_owner = nullptr;
    gfx_tape_switch(false);
}

void register_tape_builtins(VM& vm) {
    VM* self = &vm;
    // The VM of the program gets its builtins on the thread the program
    // starts on. One that gets them on another thread belongs to a task
    // that runs beside the program.
    static std::once_flag once;
    static std::thread::id first;
    std::call_once(once, [] { first = std::this_thread::get_id(); });
    if (std::this_thread::get_id() != first) scene::thread_runs_apart();

    vm.register_native("TAPE.RECORD", 1, 2, [self](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.RECORD";
        const std::string path = text_in(args[0], "the path", fn);
        if (path.empty()) fail(fn, "the path is empty");
        const double step = step_in(args, 1, fn);
        begin(Mode::Record, self, fn);
        g_tape.path = path;
        g_tape.step = step;
        return Value::make_none();
    });

    vm.register_native("TAPE.REPLAY", 1, 1, [self](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.REPLAY";
        const std::string path = text_in(args[0], "the path", fn);
        if (g_tape.mode != Mode::Off) fail(fn, std::string("a tape is on already (") + mode_name(g_tape.mode) + ")");
        Tape fresh;
        g_tape = fresh;
        try {
            read_file(path, fn);
        } catch (...) {
            g_tape = Tape();
            throw;
        }
        g_tape.mode = Mode::Replay;
        g_tape.path = path;
        g_owner = self;
        g_side = scene::thread_side();
        gfx_tape_switch(true);
        scene::clock_set(0);
        return Value::make_none();
    });

    vm.register_native("TAPE.BOT", 0, 1, [self](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.BOT";
        const double step = step_in(args, 0, fn);
        begin(Mode::Bot, self, fn);
        g_tape.step = step;
        return Value::make_none();
    });

    vm.register_native("TAPE.FRAME", 0, 0, [self](const std::vector<Value>&) -> Value {
        std::unique_lock<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.FRAME";
        if (g_tape.mode == Mode::Off) fail(fn, "no tape is on");
        one_thread(fn);
        if (g_in_frame) fail(fn, "a handler cannot begin a frame");
        // The flag is taken back under the lock, which the handlers run without.
        struct InFrame {
            InFrame() { g_in_frame = true; }
            ~InFrame() {
                std::lock_guard<std::recursive_mutex> again(g_lock);
                g_in_frame = false;
            }
        } in_frame;
        const std::vector<SDL_Event> from_window = gfx_tape_take();
        if (g_tape.mode == Mode::Replay) {
            if (g_tape.frame >= g_tape.frames) return Value::make_bool(false);
            g_tape.frame++;
            scene::clock_set((double)g_tape.frame * g_tape.step);
            // The entry at the cursor is the line "f" of this frame.
            g_tape.at++;
            while (g_tape.at < g_tape.entries.size() && g_tape.entries[g_tape.at].kind != Kind::Frame)
                hand_out(g_tape.entries[g_tape.at++], fn);
        } else {
            if (g_tape.mode == Mode::Record && g_tape.entries.size() + kMostInFrame + 1 > kMostEntries)
                fail(fn, "the tape is full");
            size_t given = 0;
            g_tape.frame++;
            g_tape.frames = g_tape.frame;
            scene::clock_set((double)g_tape.frame * g_tape.step);
            keep(Entry(), fn);
            if (g_tape.mode == Mode::Record) {
                for (const SDL_Event& ev : from_window) {
                    Entry e;
                    if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.repeat) continue;
                    if (given < kMostInFrame && entry_of(ev, e) && changes_state(e)) {
                        hand_out(e, fn);
                        given++;
                    }
                }
            }
            std::vector<Entry> fed;
            fed.swap(g_tape.fed);
            for (const Entry& e : fed) {
                if (given >= kMostInFrame || !changes_state(e)) continue;
                hand_out(e, fn);
                given++;
            }
        }
        hold.unlock();
        self->event_poll();
        return Value::make_bool(true);
    });

    vm.register_native("TAPE.KEY", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.KEY";
        const std::string name = text_in(args[0], "the key", fn);
        const bool down = flag_in(args[1], fn);
        const SDL_Scancode code = SDL_GetScancodeFromName(name.c_str());
        if (code == SDL_SCANCODE_UNKNOWN || (int)code >= SDL_SCANCODE_COUNT) fail(fn, "\"" + name + "\" is not a key");
        Entry e;
        e.kind = down ? Kind::KeyDown : Kind::KeyUp;
        e.a = (int32_t)code;
        e.b = (int32_t)(uint32_t)SDL_GetKeyFromScancode(code, SDL_KMOD_NONE, false);
        feed(e, fn);
        return Value::make_none();
    });

    vm.register_native("TAPE.MOUSE", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.MOUSE";
        const double x = number_in(args[0], "x", fn);
        const double y = number_in(args[1], "y", fn);
        if (std::fabs(x) > kFarthest || std::fabs(y) > kFarthest) fail(fn, "the position must be within 1000000");
        Entry e;
        e.kind = Kind::Move;
        e.x = (float)x;
        e.y = (float)y;
        feed(e, fn);
        return Value::make_none();
    });

    vm.register_native("TAPE.BUTTON", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.BUTTON";
        const double button = number_in(args[0], "the button", fn);
        const bool down = flag_in(args[1], fn);
        if (!whole(button, 1, 5)) fail(fn, "the button is a number from 1 to 5");
        Entry e;
        e.kind = down ? Kind::ButtonDown : Kind::ButtonUp;
        e.a = (int32_t)button;
        e.x = gfx_tape_mouse(0);
        e.y = gfx_tape_mouse(1);
        for (const Entry& earlier : g_tape.fed) {
            if (earlier.kind == Kind::Frame || earlier.kind == Kind::KeyDown || earlier.kind == Kind::KeyUp || earlier.kind == Kind::Quit) continue;
            e.x = earlier.x;
            e.y = earlier.y;
        }
        feed(e, fn);
        return Value::make_none();
    });

    vm.register_native("TAPE.STOP", 0, 0, [](const std::vector<Value>&) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        const char* fn = "TAPE.STOP";
        if (g_tape.mode == Mode::Off) return Value::make_i64(0);
        one_thread(fn);
        const int64_t frames = g_tape.frame;
        const bool recorded = g_tape.mode == Mode::Record;
        gfx_tape_switch(false);
        try {
            if (recorded) write_file(fn);
        } catch (...) {
            g_tape = Tape();
            throw;
        }
        g_tape = Tape();
        return Value::make_i64(frames);
    });

    vm.register_native("TAPE.INFO", 0, 0, [](const std::vector<Value>&) -> Value {
        std::lock_guard<std::recursive_mutex> hold(g_lock);
        Value m = Value::make_object();
        m.as_object()->lower_keys = true;
        ObjectObj* fields = m.as_object();
        fields->set("mode", Value::make_string(mode_name(g_tape.mode)));
        fields->set("frame", Value::make_i64(g_tape.frame));
        fields->set("frames", Value::make_i64(g_tape.frames));
        fields->set("step", Value::make_f64(g_tape.mode == Mode::Off ? 0.0 : g_tape.step));
        fields->set("events", Value::make_i64(g_tape.events));
        return m;
    });
}
#endif
