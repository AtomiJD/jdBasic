// VM builtins: arithmetic, trigonometry, rounding, bits, RANDOM and the RNG.* generators.

#include "vm_internal.h"

// RNG.* generators: xoshiro256** seeded through splitmix64, one state per
// handle. The registry is process-wide, so ASYNC tasks share a handle.
struct RngState {
    uint64_t s[4];
};

static std::mutex g_rng_mtx;
static std::unordered_map<int64_t, RngState> g_rng_states;
static int64_t g_rng_next_id = 1;

static uint64_t rng_rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

static uint64_t rng_next64(RngState& st) {
    uint64_t* s = st.s;
    uint64_t result = rng_rotl(s[1] * 5, 7) * 9;
    uint64_t t = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rng_rotl(s[3], 45);
    return result;
}

static RngState& rng_lookup(int64_t handle, const char* who) {
    auto it = g_rng_states.find(handle);
    if (it == g_rng_states.end())
        throw std::runtime_error(std::string(who) + ": unknown generator handle " + std::to_string(handle));
    return it->second;
}

static double rng_unit(RngState& st) {
    return (double)(rng_next64(st) >> 11) * (1.0 / 9007199254740992.0);
}

void VM::register_math_builtins() {
    // ── Math ─────────────────────────────────────────────────
    register_native("ABS", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::abs(args[0].to_double()));
    });
    register_native("SQR", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::sqrt(args[0].to_double()));
    });
    register_native("INT", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(static_cast<int64_t>(args[0].to_double()));
    });
    register_native("SIN", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::sin(args[0].to_double()));
    });
    // Angles: the math builtins take radians, the graphics builtins degrees.
    register_native("RADIANS", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(args[0].to_double() * (3.14159265358979323846 / 180.0));
    });
    register_native("DEGREES", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(args[0].to_double() * (180.0 / 3.14159265358979323846));
    });
    register_native("COS", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::cos(args[0].to_double()));
    });
    register_native("TAN", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::tan(args[0].to_double()));
    });
    register_native("LOG", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::log(args[0].to_double()));
    });
    register_native("EXP", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::exp(args[0].to_double()));
    });
    register_native("RND", 0, -1, [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value::make_f64(static_cast<double>(rand()) / ((double)RAND_MAX + 1.0));
    });
    register_native("LOG10", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::log10(args[0].to_double()));
    });
    register_native("GCD", 2, -1, [](const std::vector<Value>& args) -> Value {
        int64_t r = args[0].to_int();
        for (size_t i = 1; i < args.size(); i++) r = jdb_num::gcd(r, args[i].to_int());
        return Value::make_i64(r);
    });
    register_native("LCM", 2, -1, [](const std::vector<Value>& args) -> Value {
        int64_t r = args[0].to_int();
        for (size_t i = 1; i < args.size(); i++) r = jdb_num::lcm(r, args[i].to_int());
        return Value::make_i64(r);
    });
    // ROTL(x, n, [bits=64]) and ROTR rotate within a width of 8, 16, 32 or 64 bits.
    register_native("ROTL", 2, 3, [](const std::vector<Value>& args) -> Value {
        int w = (args.size() >= 3) ? (int)args[2].to_int() : 64;
        if (!jdb_num::rotation_width_ok(w)) throw std::runtime_error("ROTL: bits must be 8, 16, 32 or 64");
        return Value::make_i64((int64_t)jdb_num::rotl((uint64_t)args[0].to_int(), args[1].to_int(), w));
    });
    register_native("ROTR", 2, 3, [](const std::vector<Value>& args) -> Value {
        int w = (args.size() >= 3) ? (int)args[2].to_int() : 64;
        if (!jdb_num::rotation_width_ok(w)) throw std::runtime_error("ROTR: bits must be 8, 16, 32 or 64");
        return Value::make_i64((int64_t)jdb_num::rotr((uint64_t)args[0].to_int(), args[1].to_int(), w));
    });
    // FAC answers a whole number while n! fits one and a double beyond.
    register_native("FAC", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t n = args[0].to_int();
        double r = jdb_num::fac(n);
        if (n < 0 || jdb_num::fac_is_whole(n)) return Value::make_i64((int64_t)r);
        return Value::make_f64(r);
    });
    register_native("FLOOR", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::floor(args[0].to_double()));
    });
    register_native("CEIL", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::ceil(args[0].to_double()));
    });
    register_native("ROUND", 1, 2, [](const std::vector<Value>& args) -> Value {
        double places = (args.size() >= 2) ? (double)args[1].to_int() : 0.0;
        return Value::make_f64(jdb_num::round_places(args[0].to_double(), places));
    });
    register_native("CLAMP", 3, 3, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(jdb_num::clamp(args[0].to_double(), args[1].to_double(), args[2].to_double()));
    });
    register_native("TRUNC", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::trunc(args[0].to_double()));
    });
    register_native("SIGN", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(jdb_num::sign(args[0].to_double()));
    });
    register_native("LERP", 3, 3, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(jdb_num::lerp(args[0].to_double(), args[1].to_double(), args[2].to_double()));
    });

    register_native("SHL", 2, 2, [](const std::vector<Value>& args) -> Value {
        if (args[0].type == ValueType::STRING || args[1].type == ValueType::STRING)
            throw std::runtime_error(std::string("SHL") + jdb_num::BIT_TEXT_OPERAND);
        return Value::make_i64(jdb_num::shift_left(args[0].to_int(), args[1].to_int()));
    });
    register_native("SHR", 2, 2, [](const std::vector<Value>& args) -> Value {
        if (args[0].type == ValueType::STRING || args[1].type == ValueType::STRING)
            throw std::runtime_error(std::string("SHR") + jdb_num::BIT_TEXT_OPERAND);
        return Value::make_i64(jdb_num::shift_right(args[0].to_int(), args[1].to_int()));
    });

    // ── 1. Additional Math ─────────────────────────────────────

    register_native("ASIN", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::asin(args[0].to_double()));
    });
    register_native("ACOS", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::acos(args[0].to_double()));
    });
    register_native("ATAN", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::atan(args[0].to_double()));
    });
    register_native("ATAN2", 2, 2, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::atan2(args[0].to_double(), args[1].to_double()));
    });
    // POW(base, exp) answers what base ^ exp answers, cell by cell for arrays.
    // It takes its arrays whole so that two arrays meet under the shape rule
    // of the operator.
    extra_no_vectorize.insert("POW");
    register_native("POW", 2, 2, [this](const std::vector<Value>& args) -> Value {
        const Value& a = args[0];
        const Value& b = args[1];
        if (a.type == ValueType::ARRAY || b.type == ValueType::ARRAY)
            return array_arithmetic(a, b, OpCode::POW);
        if (a.type == ValueType::STRING || b.type == ValueType::STRING)
            return Value::make_string(a.to_string() + b.to_string());
        return arithmetic(a, b, OpCode::POW);
    });
    register_native("SINH", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::sinh(args[0].to_double()));
    });
    register_native("COSH", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::cosh(args[0].to_double()));
    });
    register_native("TANH", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(std::tanh(args[0].to_double()));
    });
    register_native("SGN", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(jdb_num::sign(args[0].to_double()));
    });
    // Math constants, readable as MATH.PI or MATH.PI().
    register_const("MATH.PI", Value::make_f64(3.14159265358979323846));
    register_const("MATH.E", Value::make_f64(2.71828182845904523536));
    register_native("MATH.PI", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args; return Value::make_f64(3.14159265358979323846);
    });
    register_native("MATH.E", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args; return Value::make_f64(2.71828182845904523536);
    });
    register_native("RANDOM", [](const std::vector<Value>& args) -> Value {
        double lo = 0.0, hi = 1.0;
        if (args.size() == 1)      { hi = args[0].to_double(); }
        else if (args.size() >= 2) { lo = args[0].to_double(); hi = args[1].to_double(); }
        return Value::make_f64(lo + (double)rand() / ((double)RAND_MAX + 1.0) * (hi - lo));
    });
    register_native("RANDOMSEED", 1, -1, [](const std::vector<Value>& args) -> Value {
        srand((unsigned)args[0].to_int()); return Value::make_none();
    });

    // RNG.NEW(seed) -> handle of an independent, reproducible generator.
    register_native("RNG.NEW", 1, 1, [](const std::vector<Value>& args) -> Value {
        uint64_t x = (uint64_t)args[0].to_int();
        RngState st;
        for (int i = 0; i < 4; i++) {
            x += 0x9E3779B97F4A7C15ull;
            uint64_t z = x;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            st.s[i] = z ^ (z >> 31);
        }
        std::lock_guard<std::mutex> lock(g_rng_mtx);
        int64_t id = g_rng_next_id++;
        g_rng_states[id] = st;
        return Value::make_i64(id);
    });

    // RNG.NEXT(h) -> a double in [0, 1) with 53 random bits.
    register_native("RNG.NEXT", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_rng_mtx);
        return Value::make_f64(rng_unit(rng_lookup(args[0].to_int(), "RNG.NEXT")));
    });

    // RNG.INT(h, lo, hi) -> an integer in lo..hi inclusive, without modulo bias.
    register_native("RNG.INT", 3, 3, [](const std::vector<Value>& args) -> Value {
        int64_t lo = args[1].to_int(), hi = args[2].to_int();
        if (lo > hi) throw std::runtime_error("RNG.INT: lo must not be greater than hi");
        std::lock_guard<std::mutex> lock(g_rng_mtx);
        RngState& st = rng_lookup(args[0].to_int(), "RNG.INT");
        uint64_t range = (uint64_t)hi - (uint64_t)lo + 1;
        if (range == 0) return Value::make_i64((int64_t)rng_next64(st));
        uint64_t threshold = (0 - range) % range;
        uint64_t x = rng_next64(st);
        while (x < threshold) x = rng_next64(st);
        return Value::make_i64((int64_t)((uint64_t)lo + x % range));
    });

    // RNG.FILL(h, n) -> an array of n doubles in [0, 1).
    register_native("RNG.FILL", 2, 2, [](const std::vector<Value>& args) -> Value {
        int64_t n = args[1].to_int();
        if (n < 0) throw std::runtime_error("RNG.FILL: count must not be negative");
        std::lock_guard<std::mutex> lock(g_rng_mtx);
        RngState& st = rng_lookup(args[0].to_int(), "RNG.FILL");
        Value r = Value::make_array();
        auto& out = r.as_array()->elements;
        out.reserve((size_t)n);
        for (int64_t i = 0; i < n; i++) out.push_back(Value::make_f64(rng_unit(st)));
        return r;
    });

    // RNG.FREE(h) releases a generator; later use of the handle is an error.
    register_native("RNG.FREE", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_rng_mtx);
        g_rng_states.erase(args[0].to_int());
        return Value::make_none();
    });
}
