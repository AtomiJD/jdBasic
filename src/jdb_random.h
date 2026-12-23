#pragma once
// The generator behind RND, RANDOM, SHUFFLE and the RNG.* handles:
// xoshiro256** with its state filled through splitmix64. RND, RANDOM and
// SHUFFLE share one process-wide state, which RANDOMSEED sets; the
// interpreter and the compiled runtime draw from the same code, so a seed
// gives the same numbers on both backends and on every platform.

#include <cstdint>
#include <mutex>

namespace jdb_random {

struct State {
    uint64_t s[4];
};

inline uint64_t rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

inline State from_seed(uint64_t x) {
    State st;
    for (int i = 0; i < 4; i++) {
        x += 0x9E3779B97F4A7C15ull;
        uint64_t z = x;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        st.s[i] = z ^ (z >> 31);
    }
    return st;
}

inline uint64_t next64(State& st) {
    uint64_t* s = st.s;
    uint64_t result = rotl(s[1] * 5, 7) * 9;
    uint64_t t = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= t;
    s[3] = rotl(s[3], 45);
    return result;
}

// A double in [0, 1) with 53 random bits.
inline double unit(State& st) {
    return (double)(next64(st) >> 11) * (1.0 / 9007199254740992.0);
}

// A whole number in [0, n) without modulo bias, for n >= 1. It draws at
// least once, also for n = 1.
inline uint64_t below(State& st, uint64_t n) {
    uint64_t threshold = (0 - n) % n;
    uint64_t x = next64(st);
    while (x < threshold) x = next64(st);
    return x % n;
}

// The shared state. Without RANDOMSEED it starts from seed 1, so a program
// draws the same sequence on every run.
inline std::mutex& shared_mutex() {
    static std::mutex m;
    return m;
}

inline State& shared_state() {
    static State st = from_seed(1);
    return st;
}

inline void seed(int64_t value) {
    std::lock_guard<std::mutex> lock(shared_mutex());
    shared_state() = from_seed((uint64_t)value);
}

inline double next_unit() {
    std::lock_guard<std::mutex> lock(shared_mutex());
    return unit(shared_state());
}

inline uint64_t next_below(uint64_t n) {
    std::lock_guard<std::mutex> lock(shared_mutex());
    return below(shared_state(), n);
}

}  // namespace jdb_random
