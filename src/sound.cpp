#include "sound.h"
#include "sound_pattern.h"
#include "sound_sing.h"
#include "sound_vocoder.h"
#include "vm.h"
#include "errors.h"

#if !defined(GFX) && !defined(SOUND_DSP)
// Stub when neither the SDL device (GFX) nor the standalone DSP (SOUND_DSP) is built.
void sound_shutdown() {}
void sound_midi_push(const unsigned char*, size_t) {}
int sound_render(float*, int) { return 0; }
void sound_input_push(const float*, int, bool) {}
void sound_input_reset(int) {}
bool sound_attach_output(bool, int64_t) { return false; }
bool sound_clock_anchor(double*, int64_t*, double*) { return false; }
void register_sound_builtins(VM& vm) {
    vm.register_native("SOUND.INIT", [](const std::vector<Value>&) -> Value {
        throw jdError(ErrCode::RUNTIME_ERROR, "SOUND requires a GFX or SOUND build");
    });
}
#else // GFX or SOUND_DSP

// DSP core compiles for both builds; SDL (the audio device) only under GFX.
#ifdef GFX
#include <SDL3/SDL.h>
// The SDL stream lock while SOUND.INIT owns the device; otherwise (PULL)
// a mutex shared with whatever renders, such as an outside device thread.
static void snd_lock();
static void snd_unlock();
#define SND_LOCK()   snd_lock()
#define SND_UNLOCK() snd_unlock()
#else
#define SND_LOCK()   ((void)0)
#define SND_UNLOCK() ((void)0)
#endif
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <algorithm>
#include <mutex>
#include <atomic>
#include <chrono>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static constexpr int SAMPLE_RATE = 44100;
static constexpr int NUM_TRACKS = 16;
static constexpr int MAX_VOICES = 64;
static constexpr int MAX_SFX_CHANNELS = 16;

// The clock anchor as other threads read it without the audio lock (a
// seqlock: odd while the audio thread writes). Plain atomics, so they stay
// readable while the program shuts down.
static std::atomic<uint32_t> g_anchor_seq{0};
static std::atomic<bool>     g_anchor_valid{false};
static std::atomic<double>   g_anchor_cycle{0.0};
static std::atomic<int64_t>  g_anchor_ns{0};
static std::atomic<double>   g_anchor_cps{0.5};

// ── Note Map ────────────────────────────────────────────────────

static std::unordered_map<std::string, int> g_note_map;

static void init_note_map() {
    if (!g_note_map.empty()) return;
    const char* names[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    const char* flats[] = {"C","DB","D","EB","E","F","GB","G","AB","A","BB","B"};
    for (int oct = 0; oct <= 8; oct++) {
        for (int n = 0; n < 12; n++) {
            int midi = (oct + 1) * 12 + n;
            g_note_map[std::string(names[n]) + std::to_string(oct)] = midi;
            g_note_map[std::string(flats[n]) + std::to_string(oct)] = midi;
        }
    }
}

static float midi_to_freq(int midi) {
    return 440.0f * std::pow(2.0f, (midi - 69) / 12.0f);
}

static int note_name_to_midi(const std::string& name) {
    std::string upper = name;
    std::transform(upper.begin(), upper.end(), upper.begin(), ::toupper);
    auto it = g_note_map.find(upper);
    if (it != g_note_map.end()) return it->second;
    return -1;
}

static float resolve_note(const std::string& s) {
    int midi = note_name_to_midi(s);
    if (midi >= 0) return midi_to_freq(midi);
    try { return std::stof(s); } catch (...) { return 0; }
}

// ── Scale Library ───────────────────────────────────────────────

struct Scale {
    std::vector<int> intervals;
};

static const std::unordered_map<std::string, std::vector<int>> g_scales = {
    {"CHROMATIC", {0,1,2,3,4,5,6,7,8,9,10,11}},
    {"MAJOR", {0,2,4,5,7,9,11}}, {"MINOR", {0,2,3,5,7,8,10}},
    {"DORIAN", {0,2,3,5,7,9,10}}, {"PHRYGIAN", {0,1,3,5,7,8,10}},
    {"LYDIAN", {0,2,4,6,7,9,11}}, {"MIXOLYDIAN", {0,2,4,5,7,9,10}},
    {"LOCRIAN", {0,1,3,5,6,8,10}},
    {"PENT_MAJ", {0,2,4,7,9}}, {"PENT_MIN", {0,3,5,7,10}},
    {"BLUES", {0,3,5,6,7,10}}, {"ARABIC", {0,1,4,5,7,8,11}},
};

// ── Waveforms ───────────────────────────────────────────────────

enum class Waveform { SINE, SQUARE, SAW, TRIANGLE, NOISE, SAMPLE, WAVETABLE };

static Waveform parse_waveform(const std::string& s) {
    if (s == "SINE") return Waveform::SINE;
    if (s == "SQUARE") return Waveform::SQUARE;
    if (s == "SAW") return Waveform::SAW;
    if (s == "TRIANGLE") return Waveform::TRIANGLE;
    if (s == "NOISE") return Waveform::NOISE;
    if (s == "SAMPLE") return Waveform::SAMPLE;
    if (s == "WAVETABLE") return Waveform::WAVETABLE;
    return Waveform::SINE;
}

static float poly_blep(float t, float dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}

// ── ADSR Envelope ───────────────────────────────────────────────

enum class EnvState { OFF, ATTACK, DECAY, SUSTAIN, RELEASE };

struct Envelope {
    float attack = 0.01f, decay = 0.1f, sustain = 0.7f, release = 0.3f;
    EnvState state = EnvState::OFF;
    float level = 0.0f;

    void gate_on() { state = EnvState::ATTACK; }
    void gate_off() { if (state != EnvState::OFF) state = EnvState::RELEASE; }

    float process(float dt) {
        switch (state) {
            case EnvState::ATTACK:
                level += dt / std::max(attack, 0.001f);
                if (level >= 1.0f) { level = 1.0f; state = EnvState::DECAY; }
                break;
            case EnvState::DECAY:
                level -= dt / std::max(decay, 0.001f);
                if (level <= sustain) {
                    level = sustain;
                    // Percussive / one-shot envelopes (sustain ≈ 0) should
                    // self-terminate so the voice slot can be reused. With
                    // sustain > 0 we hold for gate_off.
                    if (sustain <= 0.0001f) state = EnvState::OFF;
                    else state = EnvState::SUSTAIN;
                }
                break;
            case EnvState::SUSTAIN: break;
            case EnvState::RELEASE:
                level -= dt / std::max(release, 0.001f);
                if (level <= 0.0f) { level = 0.0f; state = EnvState::OFF; }
                break;
            case EnvState::OFF: break;
        }
        return level;
    }
};

// ── Sound Chunk (loaded WAV) ────────────────────────────────────

struct SoundChunk {
    std::vector<float> data; // interleaved stereo
    int sample_rate = SAMPLE_RATE;
};

// ── SFX Channel ─────────────────────────────────────────────────

struct SfxChannel {
    int sample_id = -1;
    size_t position = 0;
    bool active = false;
    bool looping = false;
};

// ── Voice (active sound generator) ──────────────────────────────

struct Voice {
    int track = -1;
    float frequency = 440.0f;
    float phase = 0.0f;
    Envelope env;
    // FM
    float fm_phase = 0.0f;
    // Unison phases, and the second oscillator's
    float unison_phases[16] = {};
    float osc2_phase = 0.0f;
    float osc2_phases[16] = {};
    // LFO
    float lfo_phase = 0.0f;
    // Filter state: one-pole, and the two SVF integrators per channel
    float filter_l = 0.0f, filter_r = 0.0f;
    float svf_l1 = 0.0f, svf_l2 = 0.0f, svf_r1 = 0.0f, svf_r2 = 0.0f;
    Envelope fenv;
    // EQ state
    float eq_lo_l = 0.0f, eq_lo_r = 0.0f;
    float eq_hi_l = 0.0f, eq_hi_r = 0.0f;
    // Ring mod
    float ring_phase = 0.0f;
    // Bitcrush
    float crush_counter = 0.0f;
    float crush_hold_l = 0.0f, crush_hold_r = 0.0f;
    // Sample playback
    int sample_id = -1;
    float sample_rate_ratio = 1.0f;
    double sample_pos = 0.0;
    // Granular: up to 16 grains, each its read position, step, age and length
    struct Grain { double pos = 0.0, step = 1.0; int64_t age = 0, len = 0; bool on = false; };
    Grain grains[16];
    double grain_clock = 1.0;
    float sample_gain = 1.0f;
    float pan = -1.0f;  // below 0: the track pan
    float gain = 1.0f;     // per-event level
    bool sample_loop = false;
    // Sequencer timing: frames until the onset, then frames until gate-off
    bool seq_controlled = false;
    int64_t delay_frames = 0;
    int64_t gate_frames = -1;
    // Kit choke group, and whether the onset still has to cut the group
    int choke = 0;
    bool choke_pending = false;
    // Formant band-passes: channel, formant, the two SVF integrators
    float fmt_s[2][3][2] = {};
    // Glide: the sounding frequency, its step per frame and the frames left
    float glide_cur = 0.0f, glide_ratio = 1.0f;
    int64_t glide_left = 0;
    // Singing: the syllable on this note and the vocoder's bands
    jdsing::VoiceState sing;
    // Vocoder: the modulator position, filter states and band levels
    jdvoc::State voc;
    // MIDI input: the key and channel that started the voice, whether its
    // key is up, and whether the sustain pedal holds it
    int midi_note = -1, midi_ch = 0, midi_zone = -1;
    bool midi_released = false, midi_sustained = false;
    // Cutoff factor from the key velocity, and the mod-wheel vibrato phase
    float vel_cutoff = 1.0f;
    float wheel_phase = 0.0f;
};

// ── Parameter modulation ────────────────────────────────────────

enum ModParam { MP_CUTOFF, MP_RESONANCE, MP_GAIN, MP_PAN, MP_DETUNE, MP_FM,
                MP_CRUSH, MP_REVERB, MP_DELAY, MP_FENV, MP_VOWEL, MP_PITCH,
                MP_ATTACK, MP_DECAY, MP_SUSTAIN, MP_RELEASE, MP_LFORATE, MP_LFODEPTH, MP_WTPOS, MP_GRAINPOS, MP_COUNT };

// The parameter names SOUND.MOD and SOUND.CCMAP take, or -1
static int mod_param_from_name(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);
    static const std::pair<const char*, int> params[] = {
        {"CUTOFF", MP_CUTOFF}, {"RESONANCE", MP_RESONANCE}, {"GAIN", MP_GAIN},
        {"PAN", MP_PAN}, {"DETUNE", MP_DETUNE}, {"FM", MP_FM}, {"CRUSH", MP_CRUSH},
        {"REVERB", MP_REVERB}, {"DELAY", MP_DELAY}, {"FENV", MP_FENV},
        {"VOWEL", MP_VOWEL}, {"PITCH", MP_PITCH}, {"ATTACK", MP_ATTACK},
        {"DECAY", MP_DECAY}, {"SUSTAIN", MP_SUSTAIN}, {"RELEASE", MP_RELEASE},
        {"LFORATE", MP_LFORATE}, {"LFODEPTH", MP_LFODEPTH}, {"WTPOS", MP_WTPOS}, {"GRAINPOS", MP_GRAINPOS}};
    for (auto& p : params) if (name == p.first) return p.second;
    return -1;
}
static const char* MOD_PARAM_NAMES =
    "CUTOFF, RESONANCE, GAIN, PAN, DETUNE, FM, CRUSH, REVERB, DELAY, FENV, VOWEL, PITCH, "
    "ATTACK, DECAY, SUSTAIN, RELEASE, LFORATE, LFODEPTH, WTPOS";
enum class ModShape { NONE, SINE, COSINE, SAW, ISAW, TRI, SQUARE, RAND, PERLIN };

// A parameter moving between lo and hi, one period every `cycles` cycles.
struct ModSlot {
    ModShape shape = ModShape::NONE;
    float lo = 0.0f, hi = 1.0f, cycles = 1.0f, offset = 0.0f;
    float base = 0.0f;  // the value before modulation, restored when it stops
};

static float hash01(int64_t i) {
    return (float)(jdpat::hash32(0x9e3779b9u, i) / 4294967295.0);
}

// 0..1 at time x, in periods
static float mod_signal(ModShape sh, double x) {
    double fl = std::floor(x);
    float fr = (float)(x - fl);
    switch (sh) {
        case ModShape::SINE:   return 0.5f + 0.5f * std::sin(2.0f * (float)M_PI * fr);
        case ModShape::COSINE: return 0.5f + 0.5f * std::cos(2.0f * (float)M_PI * fr);
        case ModShape::SAW:    return fr;
        case ModShape::ISAW:   return 1.0f - fr;
        case ModShape::TRI:    return fr < 0.5f ? 2.0f * fr : 2.0f - 2.0f * fr;
        case ModShape::SQUARE: return fr < 0.5f ? 0.0f : 1.0f;
        case ModShape::RAND:   return hash01((int64_t)fl);
        case ModShape::PERLIN: {
            float a = hash01((int64_t)fl), b = hash01((int64_t)fl + 1);
            float s = fr * fr * fr * (fr * (fr * 6.0f - 15.0f) + 10.0f);
            return a + (b - a) * s;
        }
        default: return 0.0f;
    }
}

// ── Wavetables ──────────────────────────────────────────────────

// A wavetable: `frames` single-cycle waves of WT_LEN samples, each kept in
// WT_LEVELS band-limited copies. Level l holds the harmonics up to
// WT_LEN / 2 >> l, so a note picks the richest copy that stays under Nyquist.
static constexpr int WT_LEN = 2048;
static constexpr int WT_LEVELS = 11;

struct Wavetable {
    int frames = 0;
    std::vector<float> data;   // [frame][level][WT_LEN]
    const float* wave(int frame, int level) const {
        return &data[((size_t)frame * WT_LEVELS + level) * WT_LEN];
    }
};

// In-place radix-2 FFT of n (a power of two) complex values; inverse
// without the 1/n scale.
static void wt_fft(std::vector<float>& re, std::vector<float>& im, bool inverse) {
    size_t n = re.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2.0 * M_PI / (double)len * (inverse ? 1.0 : -1.0);
        float wr = (float)std::cos(ang), wi = (float)std::sin(ang);
        for (size_t i = 0; i < n; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (size_t k = 0; k < len / 2; k++) {
                size_t a = i + k, b = i + k + len / 2;
                float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr; cr = nr;
            }
        }
    }
}

// Builds the table from single-cycle frames of any length: each is resampled
// to WT_LEN, its DC removed, and the whole table scaled to a peak of 1.
static std::shared_ptr<const Wavetable> make_wavetable(const std::vector<std::vector<float>>& src) {
    auto wt = std::make_shared<Wavetable>();
    wt->frames = (int)src.size();
    wt->data.assign((size_t)wt->frames * WT_LEVELS * WT_LEN, 0.0f);
    std::vector<float> re(WT_LEN), im(WT_LEN), lr(WT_LEN), li(WT_LEN);
    float peak = 0.0f;
    for (int f = 0; f < wt->frames; f++) {
        const auto& s = src[f];
        size_t m = s.size();
        for (int i = 0; i < WT_LEN; i++) {
            double x = (double)i * m / WT_LEN;
            size_t i0 = (size_t)x % m, i1 = (i0 + 1) % m;
            float fr = (float)(x - std::floor(x));
            re[i] = s[i0] * (1.0f - fr) + s[i1] * fr;
            im[i] = 0.0f;
        }
        wt_fft(re, im, false);
        re[0] = im[0] = 0.0f;
        for (int l = 0; l < WT_LEVELS; l++) {
            int keep = (WT_LEN / 2) >> l;
            for (int k = 0; k < WT_LEN; k++) {
                int h = k <= WT_LEN / 2 ? k : WT_LEN - k;
                bool on = h < keep;
                lr[k] = on ? re[k] : 0.0f;
                li[k] = on ? im[k] : 0.0f;
            }
            wt_fft(lr, li, true);
            float* out = &wt->data[((size_t)f * WT_LEVELS + l) * WT_LEN];
            for (int i = 0; i < WT_LEN; i++) {
                out[i] = lr[i] / WT_LEN;
                if (l == 0) peak = std::max(peak, std::abs(out[i]));
            }
        }
    }
    if (peak > 0.0f)
        for (auto& x : wt->data) x /= peak;
    return wt;
}

// The built-in tables SOUND.WAVETABLE takes by name
static std::vector<std::vector<float>> builtin_wavetable(const std::string& name) {
    std::vector<std::vector<float>> fr;
    const int n = WT_LEN;
    auto frame = [&](auto fn) {
        std::vector<float> w(n);
        for (int i = 0; i < n; i++) w[i] = fn((double)i / n);
        fr.push_back(std::move(w));
    };
    if (name == "BASIC") {
        frame([](double t) { return (float)std::sin(2 * M_PI * t); });
        frame([](double t) { return (float)(t < 0.5 ? 4 * t - 1 : 3 - 4 * t); });
        frame([](double t) { return (float)(2 * t - 1); });
        frame([](double t) { return t < 0.5 ? 1.0f : -1.0f; });
    } else if (name == "PWM") {
        for (int k = 0; k < 8; k++) {
            double w = 0.5 - k * 0.06;
            frame([w](double t) { return t < w ? 1.0f : -1.0f; });
        }
    } else if (name == "HARMONIC") {
        for (int k = 1; k <= 16; k++)
            frame([k](double t) {
                double s = 0;
                for (int h = 1; h <= k; h++) s += std::sin(2 * M_PI * h * t) / h;
                return (float)s;
            });
    } else if (name == "VOCAL") {
        // formant-like spectra moving a -> e -> i -> o -> u on a 110 Hz grid
        static const double fm[5][2] = {{800, 1150}, {400, 1600}, {270, 2300}, {450, 800}, {325, 700}};
        for (auto& v : fm)
            frame([v](double t) {
                double s = 0;
                for (int h = 1; h <= 40; h++) {
                    double hz = 110.0 * h;
                    double a = std::exp(-std::pow((hz - v[0]) / 120, 2)) + 0.6 * std::exp(-std::pow((hz - v[1]) / 160, 2));
                    s += a * std::sin(2 * M_PI * h * t);
                }
                return (float)s;
            });
    }
    return fr;
}

// ── Track Parameters ────────────────────────────────────────────

// One named kit sound: its variants (name:n picks one) and a level.
struct KitSound {
    std::vector<int> ids;
    float gain = 1.0f;
    int choke = 0;  // a hit cuts the sounds of its group still ringing on the track
};

struct TrackParams {
    Waveform waveform = Waveform::SINE;
    float attack = 0.01f, decay = 0.1f, sustain = 0.7f, release = 0.3f;
    float gain = 1.0f, pan = 0.5f;
    float filter_cutoff = 20000.0f;
    float filter_res = 0.0f;
    int filter_mode = 0;  // 0 one-pole low-pass, 1 LP, 2 HP, 3 BP (state-variable)
    float fenv_amount = 0.0f;  // octaves the cutoff opens at the envelope peak
    float fenv_attack = 0.005f, fenv_decay = 0.2f, fenv_sustain = 0.0f, fenv_release = 0.1f;
    ModSlot mods[MP_COUNT];
    float eq_low = 1.0f, eq_mid = 1.0f, eq_high = 1.0f;
    float lfo_freq = 0.0f, lfo_depth = 0.0f;
    float fm_amount = 0.0f, fm_ratio = 1.0f;
    std::shared_ptr<const Wavetable> wavetable;   // SOUND.WAVETABLE
    float wt_pos = 0.0f;                          // scan position 0..1 (WTPOS)
    int unison_voices = 1;
    float unison_detune = 0.0f, unison_spread = 0.5f;
    float crush_bits = 16.0f, crush_rate = 1.0f;
    float ring_freq = 0.0f, ring_mix = 0.0f;
    float reverb_send = 0.0f, delay_send = 0.0f;
    int orbit = 0;  // the effect bus the sends go to
    float nudge = 0.0f;  // seconds every note of the track starts late
    int sidechain_source = -1;
    float sidechain_amount = 0.0f;
    // Scale
    int scale_root_midi = 48; // C3
    std::vector<int> scale_intervals = {0,2,4,5,7,9,11}; // Major
    // Sample
    int sample_id = -1;
    float sample_base_freq = 261.63f; // C4
    bool sample_loop = false;
    // Loop region in frames (loop_end <= 0: the whole sample) and its
    // crossfade, so a held note sustains without a click at the seam
    int64_t loop_start = 0, loop_end = 0, loop_xfade = 0;
    // Granular (grain_size > 0): grains of grain_size seconds, grain_density
    // a second, read around grain_pos (0..1 of the sample), scattered by
    // grain_spray; their pitch follows the key, the time stands still
    float grain_size = 0.0f, grain_density = 30.0f, grain_spray = 0.05f, grain_pos = 0.0f;
    // Drum kit: pattern atoms name sounds instead of notes
    std::unordered_map<std::string, KitSound> kit;
    // Formants: the vowel as a position a=0 e=1 i=2 o=3 u=4, the wet share,
    // noise added before the band-passes, and the coefficients of fmt_at
    float formant_mix = 0.0f, formant_vowel = 0.0f, formant_breath = 0.0f;
    float fmt_at = -1.0f, fmt_g[3] = {}, fmt_k[3] = {}, fmt_amp[3] = {};
    // Glide in seconds, only into notes marked ^ when glide_marked
    float glide_time = 0.0f;
    bool glide_marked = false;
    float last_freq = 0.0f;
    float pitch_semis = 0.0f;
    // MIDI notes a kit track plays by other names than the General MIDI ones
    std::unordered_map<int, std::string> padmap;
    // Pitch bend from MIDI input, as a frequency factor; the mod wheel as
    // vibrato depth in semitones and as a cutoff factor
    float bend_ratio = 1.0f;
    float wheel_vib = 0.0f, wheel_cutoff = 1.0f;
    // A second oscillator per voice: its wave, interval, cents and level
    Waveform osc2_wave = Waveform::SAW;
    float osc2_ratio = 1.0f, osc2_mix = 0.0f;
    // Track insert: stereo chorus and width, on the sum of the track's voices
    float chorus_mix = 0.0f, chorus_rate = 0.8f, chorus_depth = 3.0f, width = 1.0f;
    std::vector<float> chorus_buf;
    int chorus_head = 0;
    float chorus_lfo = 0.0f;
    // Singing: the lyric still to sing, a syllable a note, how many were
    // started and the voice singing the latest
    bool sing = false;
    std::vector<jdsing::Syllable> lyric;
    size_t lyric_at = 0;
    int64_t sung_count = 0;
    int sung_voice = -1;
    // Vocoder (SOUND.VOCODER): the modulator recording, its bands, the noise
    // mixed into the carrier, the wet share, and whether it repeats
    std::shared_ptr<const std::vector<float>> voc_mod;
    std::shared_ptr<const jdvoc::Bank> voc_bank;
    float voc_noise = 0.15f, voc_mix = 1.0f;
    bool voc_loop = false;
    // The modulator is the live input (SOUND.VOCODER track, "INPUT")
    bool voc_live = false;
    bool has_insert() const { return chorus_mix > 0.0f || width != 1.0f; }
};

// Formant frequencies and levels of the vowels a e i o u (a soprano)
static const float FORMANT_HZ[5][3] = {
    {800, 1150, 2900}, {400, 1600, 2700}, {270, 2140, 2950}, {450, 800, 2830}, {325, 700, 2700}};
static const float FORMANT_AMP[5][3] = {
    {1.0f, 0.5f, 0.1f}, {1.0f, 0.2f, 0.18f}, {1.0f, 0.25f, 0.06f}, {1.0f, 0.28f, 0.08f}, {1.0f, 0.16f, 0.03f}};
static const float FORMANT_Q[3] = {9.0f, 12.0f, 18.0f};
static const float FORMANT_MAKEUP = 6.5f;

// The band-pass coefficients of the track's vowel, blended between neighbours
static void formant_coeffs(TrackParams& tp) {
    float pos = std::clamp(tp.formant_vowel, 0.0f, 4.0f);
    if (pos == tp.fmt_at) return;
    tp.fmt_at = pos;
    int a = std::min((int)pos, 3);
    float fr = pos - (float)a;
    for (int i = 0; i < 3; i++) {
        float hz = FORMANT_HZ[a][i] + (FORMANT_HZ[a + 1][i] - FORMANT_HZ[a][i]) * fr;
        tp.fmt_amp[i] = FORMANT_AMP[a][i] + (FORMANT_AMP[a + 1][i] - FORMANT_AMP[a][i]) * fr;
        tp.fmt_g[i] = std::tan((float)M_PI * std::min(hz, 0.45f * SAMPLE_RATE) / SAMPLE_RATE);
        tp.fmt_k[i] = 1.0f / FORMANT_Q[i];
    }
}

// Beats of a note value: 1/4 is one beat, 1/8. dotted, 1/8t a triplet; 0 if none
static float note_value_beats(const std::string& s) {
    size_t slash = s.find('/');
    if (slash == std::string::npos) return 0.0f;
    float num = 0.0f, den = 0.0f;
    try { num = std::stof(s.substr(0, slash)); den = std::stof(s.substr(slash + 1)); } catch (...) { return 0.0f; }
    if (num <= 0.0f || den <= 0.0f) return 0.0f;
    float beats = 4.0f * num / den;
    char last = s.back();
    if (last == '.') beats *= 1.5f;
    else if (last == 't' || last == 'T') beats *= 2.0f / 3.0f;
    return beats;
}

// A vowel name or a position: a ah e eh i ee o oh u oo, or 0 to 4
static float vowel_position(const std::string& s) {
    std::string w = s;
    std::transform(w.begin(), w.end(), w.begin(), ::tolower);
    if (w == "a" || w == "ah" || w == "aa") return 0.0f;
    if (w == "e" || w == "eh") return 1.0f;
    if (w == "i" || w == "ee" || w == "ih") return 2.0f;
    if (w == "o" || w == "oh") return 3.0f;
    if (w == "u" || w == "oo" || w == "ou") return 4.0f;
    try { return std::clamp(std::stof(w), 0.0f, 4.0f); } catch (...) {}
    throw std::runtime_error("vowel is a, e, i, o, u (ah eh ee oh oo) or 0 to 4");
}

static float* mod_target(TrackParams& tp, int param) {
    switch (param) {
        case MP_CUTOFF:    return &tp.filter_cutoff;
        case MP_RESONANCE: return &tp.filter_res;
        case MP_GAIN:      return &tp.gain;
        case MP_PAN:       return &tp.pan;
        case MP_DETUNE:    return &tp.unison_detune;
        case MP_FM:        return &tp.fm_amount;
        case MP_CRUSH:     return &tp.crush_bits;
        case MP_REVERB:    return &tp.reverb_send;
        case MP_DELAY:     return &tp.delay_send;
        case MP_FENV:      return &tp.fenv_amount;
        case MP_VOWEL:     return &tp.formant_vowel;
        case MP_PITCH:     return &tp.pitch_semis;
        case MP_ATTACK:    return &tp.attack;
        case MP_DECAY:     return &tp.decay;
        case MP_SUSTAIN:   return &tp.sustain;
        case MP_RELEASE:   return &tp.release;
        case MP_LFORATE:   return &tp.lfo_freq;
        case MP_LFODEPTH:  return &tp.lfo_depth;
        case MP_WTPOS:     return &tp.wt_pos;
        case MP_GRAINPOS:  return &tp.grain_pos;
        default:           return nullptr;
    }
}

// ── Sequencer Event ─────────────────────────────────────────────

struct SeqEvent {
    double start_phase;  // 0..total_length within cycle
    double duration;     // in phase units
    std::string note;    // note name or frequency
    float probability = 1.0f;
    float pan = -1.0f;  // below 0: the track pan
    float gain = 1.0f;     // per-event level
    float legato = -1.0f;  // gate as a share of the step; below 0: the default
    bool triggered = false;
};

struct SeqLayer {
    std::vector<SeqEvent> events;
    Waveform waveform = Waveform::SINE;
    bool use_voice = false; // true = use track's voice settings
    double remaining = 0.0;  // gate-off timer
    int active_voice_idx = -1;
    // Linear (SOUND.NOTE) mode
    bool is_linear = false;
    bool looping = false;
    double total_length = 1.0;
    double linear_cursor = 0.0;
    // Cyclic (SOUND.SEQ) mode: `events` holds the cycle `built_cycle`.
    // A new pattern waits in `pending` until the next cycle starts.
    jdpat::NodeP pat, pending;
    bool has_pending = false;
    int64_t built_cycle = INT64_MIN;
};

// ── Reverb Module (Schroeder) ───────────────────────────────────

struct CombFilter {
    std::vector<float> buffer;
    int pos = 0;
    float filter_state = 0.0f;
    void init(int len) { buffer.resize(len, 0.0f); pos = 0; filter_state = 0.0f; }
    float process(float input, float feedback, float damping) {
        float delayed = buffer[pos];
        filter_state = delayed * (1.0f - damping) + filter_state * damping;
        buffer[pos] = input + filter_state * feedback;
        pos = (pos + 1) % (int)buffer.size();
        return delayed;
    }
};

struct AllpassFilter {
    std::vector<float> buffer;
    int pos = 0;
    void init(int len) { buffer.resize(len, 0.0f); pos = 0; }
    float process(float input, float feedback = 0.5f) {
        float delayed = buffer[pos];
        float feed = input + delayed * feedback;
        buffer[pos] = feed;
        pos = (pos + 1) % (int)buffer.size();
        return delayed - feed * feedback;
    }
};

struct ReverbModule {
    CombFilter combs_l[4], combs_r[4];
    AllpassFilter allpass_l[2], allpass_r[2];
    float room_size = 0.7f, damping = 0.5f, width = 1.0f, wet = 0.3f;

    void init() {
        const int comb_lens[] = {1687, 1601, 2053, 2251};
        const int ap_lens[] = {225, 341};
        for (int i = 0; i < 4; i++) {
            combs_l[i].init(comb_lens[i]);
            combs_r[i].init(comb_lens[i] + 23); // stereo spread
        }
        for (int i = 0; i < 2; i++) {
            allpass_l[i].init(ap_lens[i]);
            allpass_r[i].init(ap_lens[i] + 23);
        }
    }

    void process(float input, float& out_l, float& out_r) {
        float cl = 0, cr = 0;
        for (int i = 0; i < 4; i++) {
            cl += combs_l[i].process(input, room_size, damping);
            cr += combs_r[i].process(input, room_size, damping);
        }
        cl /= 4; cr /= 4;
        for (int i = 0; i < 2; i++) {
            cl = allpass_l[i].process(cl);
            cr = allpass_r[i].process(cr);
        }
        float w1 = 0.5f * (1.0f + width), w2 = 0.5f * (1.0f - width);
        out_l = cl * w1 + cr * w2;
        out_r = cr * w1 + cl * w2;
    }
};

static constexpr int NUM_ORBITS = 4;

// One effect bus: a delay and a reverb fed by the sends of its tracks.
// Buffers are allocated when the bus is first used.
struct FxBus {
    ReverbModule reverb;
    std::vector<float> delay_buffer;
    int delay_head = 0;
    float delay_time = 0.3f, delay_feedback = 0.3f, delay_mix = 0.3f;
    float delay_beats = -1.0f;  // a note value in beats, kept in step with SOUND.BPM
    bool delay_pingpong = false;
    bool delay_active = false;
    bool ready = false;

    void prepare(float wet) {
        if (ready) return;
        reverb.init();
        reverb.wet = wet;
        delay_buffer.assign(SAMPLE_RATE * 2 * 2, 0.0f);  // 2 s stereo
        ready = true;
    }

    // Adds this bus's delay output to the mix
    void run_delay(float in_l, float in_r, float& mix_l, float& mix_r) {
        if (!delay_active || delay_buffer.empty()) return;
        int size = (int)delay_buffer.size();
        int delay_samples = std::min((int)(delay_time * SAMPLE_RATE) * 2, size - 2);
        int read_pos = (delay_head - delay_samples + size) % size;
        float dl = delay_buffer[read_pos], dr = delay_buffer[read_pos + 1 < size ? read_pos + 1 : 0];
        if (delay_pingpong) {
            // the input enters on the left, each repeat crosses to the other side
            delay_buffer[delay_head] = 0.5f * (in_l + in_r) + dr * delay_feedback;
            delay_buffer[(delay_head + 1) % size] = dl * delay_feedback;
        } else {
            delay_buffer[delay_head] = in_l + dl * delay_feedback;
            delay_buffer[(delay_head + 1) % size] = in_r + dr * delay_feedback;
        }
        delay_head = (delay_head + 2) % size;
        mix_l += dl * delay_mix; mix_r += dr * delay_mix;
    }

    // Adds this bus's reverb output to the mix
    void run_reverb(float in_l, float in_r, float& mix_l, float& mix_r) {
        if (!ready || reverb.wet <= 0) return;
        float rl, rr;
        reverb.process((in_l + in_r) * 0.5f, rl, rr);
        mix_l += rl * reverb.wet * 0.2f;
        mix_r += rr * reverb.wet * 0.2f;
    }
};

// ── Compressor ──────────────────────────────────────────────────

struct Compressor {
    float threshold = 0.6f, ratio = 4.0f;
    float attack_ms = 10.0f, release_ms = 100.0f;
    float makeup = 1.2f;
    float env = 0.0f;

    void process(float& l, float& r) {
        float peak = std::max(std::abs(l), std::abs(r));
        float a_att = std::exp(-1.0f / (0.001f * attack_ms * SAMPLE_RATE));
        float a_rel = std::exp(-1.0f / (0.001f * release_ms * SAMPLE_RATE));
        env = (peak > env) ? a_att * env + (1 - a_att) * peak
                           : a_rel * env + (1 - a_rel) * peak;
        if (env > threshold && env > 0.0001f) {
            float over_db = 20.0f * std::log10(env / threshold);
            float red_db = over_db * (1.0f - 1.0f / ratio);
            float gain = std::pow(10.0f, -red_db / 20.0f) * makeup;
            l *= gain; r *= gain;
        } else {
            l *= makeup; r *= makeup;
        }
    }
};

// ── Limiter ─────────────────────────────────────────────────────

// Lookahead peak limiter: the gain each sample needs is held as the
// minimum over the lookahead window and then averaged over the same
// window, so it has reached its value when the peak leaves the delay
// line and the output never exceeds the ceiling.
struct Limiter {
    static constexpr int LOOK = 88;  // 2 ms at 44.1 kHz
    float ceiling = 0.891f, drive = 1.0f, release_ms = 80.0f;
    float need[LOOK] = {}, env_hist[LOOK] = {};
    float delay_l[LOOK] = {}, delay_r[LOOK] = {};
    int pos = 0;
    double env_sum = 0.0;
    float env = 1.0f;
    float reduction = 1.0f;  // gain applied to the last sample
    float min_gain = 1.0f;   // lowest gain since the meter was cleared

    void clear() {
        for (int i = 0; i < LOOK; i++) {
            need[i] = 1.0f; env_hist[i] = 1.0f; delay_l[i] = 0.0f; delay_r[i] = 0.0f;
        }
        pos = 0; env_sum = LOOK; env = 1.0f; reduction = 1.0f; min_gain = 1.0f;
    }

    void process(float& l, float& r) {
        l *= drive; r *= drive;
        float peak = std::max(std::abs(l), std::abs(r));
        need[pos] = peak > ceiling ? ceiling / peak : 1.0f;
        float m = need[0];
        for (int i = 1; i < LOOK; i++) m = std::min(m, need[i]);
        float rel = 1.0f - std::exp(-1.0f / (0.001f * release_ms * SAMPLE_RATE));
        env = (m < env) ? m : env + (m - env) * rel;
        env_sum += env - env_hist[pos];
        env_hist[pos] = env;
        int out = (pos + 1) % LOOK;  // the oldest sample, LOOK-1 frames back
        float g = (float)(env_sum / LOOK);
        float ol = delay_l[out] * g, orr = delay_r[out] * g;
        delay_l[pos] = l; delay_r[pos] = r;
        pos = out;
        reduction = g;
        min_gain = std::min(min_gain, g);
        l = std::max(-ceiling, std::min(ceiling, ol));
        r = std::max(-ceiling, std::min(ceiling, orr));
    }
};

// ── Loudness meter ──────────────────────────────────────────────

// K-weighted loudness after ITU-R BS.1770 / EBU R128: power is summed in
// 100 ms steps; momentary is the last 400 ms, short term the last 3 s,
// integrated the gated mean of all 400 ms blocks (absolute gate -70 LUFS,
// relative gate 10 LU below the ungated mean).
struct LoudnessMeter {
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1[2] = {}, z2[2] = {};
        double run(double x, int ch) {
            double y = b0 * x + z1[ch];
            z1[ch] = b1 * x - a1 * y + z2[ch];
            z2[ch] = b2 * x - a2 * y;
            return y;
        }
    };
    static constexpr int STEP_FRAMES = SAMPLE_RATE / 10;
    Biquad shelf, highpass;
    double acc = 0.0;
    int acc_frames = 0;
    std::vector<double> steps;  // mean square per 100 ms
    float peak = 0.0f;

    LoudnessMeter() {
        const double pi = 3.14159265358979323846, fs = SAMPLE_RATE;
        double f0 = 1681.974450955533, gain_db = 3.999843853973347, q = 0.7071752369554196;
        double k = std::tan(pi * f0 / fs);
        double vh = std::pow(10.0, gain_db / 20.0), vb = std::pow(vh, 0.4996667741545416);
        double a0 = 1.0 + k / q + k * k;
        shelf.b0 = (vh + vb * k / q + k * k) / a0;
        shelf.b1 = 2.0 * (k * k - vh) / a0;
        shelf.b2 = (vh - vb * k / q + k * k) / a0;
        shelf.a1 = 2.0 * (k * k - 1.0) / a0;
        shelf.a2 = (1.0 - k / q + k * k) / a0;
        f0 = 38.13547087602444; q = 0.5003270373238773;
        k = std::tan(pi * f0 / fs);
        a0 = 1.0 + k / q + k * k;
        highpass.b0 = 1.0; highpass.b1 = -2.0; highpass.b2 = 1.0;
        highpass.a1 = 2.0 * (k * k - 1.0) / a0;
        highpass.a2 = (1.0 - k / q + k * k) / a0;
    }

    void clear() {
        for (Biquad* b : {&shelf, &highpass})
            for (int c = 0; c < 2; c++) { b->z1[c] = 0; b->z2[c] = 0; }
        acc = 0.0; acc_frames = 0; steps.clear(); peak = 0.0f;
    }

    void add(float l, float r) {
        peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
        double kl = highpass.run(shelf.run(l, 0), 0);
        double kr = highpass.run(shelf.run(r, 1), 1);
        acc += kl * kl + kr * kr;
        if (++acc_frames == STEP_FRAMES) {
            steps.push_back(acc / STEP_FRAMES);
            acc = 0.0; acc_frames = 0;
        }
    }

    static double lufs(double power) {
        return power > 1e-12 ? -0.691 + 10.0 * std::log10(power) : -120.0;
    }
    // Mean power of the last n steps (0 when fewer were measured)
    double window_power(size_t n, size_t end) const {
        if (end < n) return 0.0;
        double s = 0.0;
        for (size_t i = end - n; i < end; i++) s += steps[i];
        return s / n;
    }
    double momentary() const { return lufs(window_power(4, steps.size())); }
    double short_term() const { return lufs(window_power(30, steps.size())); }
    double short_max() const {
        double m = 0.0;
        for (size_t e = 30; e <= steps.size(); e++) m = std::max(m, window_power(30, e));
        return lufs(m);
    }
    double integrated() const {
        std::vector<double> blocks;
        for (size_t e = 4; e <= steps.size(); e++) {
            double p = window_power(4, e);
            if (lufs(p) > -70.0) blocks.push_back(p);
        }
        if (blocks.empty()) return -120.0;
        double mean = 0.0;
        for (double p : blocks) mean += p;
        double gate = lufs(mean / blocks.size()) - 10.0;
        double s = 0.0; size_t n = 0;
        for (double p : blocks) if (lufs(p) > gate) { s += p; n++; }
        return n ? lufs(s / n) : -120.0;
    }
};

// ── Sound System ────────────────────────────────────────────────

// Live audio input (MON.SYNTHIN, SOUND.INPUT) for SOUND.VOCODER "INPUT":
// mono at SAMPLE_RATE in a ring, filled by one writer at a time (a device
// callback that finds a script writing drops its piece rather than wait) and read by
// the render. The writer and the render run on different device clocks;
// the render waits for a cushion of the largest chunk written (or the
// burst a device names) and a little more before it starts reading,
// starts again after it ran dry, and skips ahead when the writer runs
// fast, so the delay stays near one chunk.
namespace live_in {
constexpr uint32_t N = 1u << 16;
static float ring[N];
static std::atomic<uint32_t> w{0}, r{0};
static std::atomic_flag writing = ATOMIC_FLAG_INIT;
static std::atomic<uint32_t> max_chunk{0}, fill{0};
static std::atomic<uint64_t> pushed{0}, underruns{0}, skipped{0}, overflowed{0};
static std::atomic<bool> primed{false}, reset_req{false};
static std::atomic<uint32_t> reset_w{0};
}  // namespace live_in

void sound_input_push(const float* x, int n, bool wait) {
    using namespace live_in;
    if (n <= 0) return;
    while (writing.test_and_set(std::memory_order_acquire)) {
        if (!wait) {
            overflowed.fetch_add((uint64_t)n, std::memory_order_relaxed);
            return;
        }
    }
    uint32_t wi = w.load(std::memory_order_relaxed), ri = r.load(std::memory_order_acquire);
    if (reset_req.load(std::memory_order_acquire)) ri = reset_w.load(std::memory_order_relaxed);
    int k = 0;
    for (; k < n && wi - ri < N; k++, wi++) ring[wi & (N - 1)] = x[k];
    w.store(wi, std::memory_order_release);
    if (k < n) overflowed.fetch_add((uint64_t)(n - k), std::memory_order_relaxed);
    pushed.fetch_add((uint64_t)k, std::memory_order_relaxed);
    if ((uint32_t)n > max_chunk.load(std::memory_order_relaxed)) max_chunk.store((uint32_t)n, std::memory_order_relaxed);
    writing.clear(std::memory_order_release);
}

// Empties the ring and the counters; the render drops what is left on its
// next block. burst: the most a source delivers at once, when it is known
void sound_input_reset(int burst) {
    using namespace live_in;
    while (writing.test_and_set(std::memory_order_acquire)) {}
    max_chunk.store(burst > 0 ? (uint32_t)burst : 0u); pushed.store(0); underruns.store(0); skipped.store(0); overflowed.store(0);
    fill.store(0);
    reset_w.store(w.load(std::memory_order_relaxed), std::memory_order_relaxed);
    reset_req.store(true, std::memory_order_release);
    writing.clear(std::memory_order_release);
}

// The next n frames of the input into x (silence while it is not there)
static void live_input_pull(float* x, int n) {
    using namespace live_in;
    uint32_t ri = r.load(std::memory_order_relaxed);
    if (reset_req.exchange(false, std::memory_order_acq_rel)) {
        ri = reset_w.load(std::memory_order_relaxed);
        primed.store(false, std::memory_order_relaxed);
    }
    uint32_t wi = w.load(std::memory_order_acquire);
    uint32_t avail = wi - ri;
    uint32_t cushion = std::min<uint32_t>(max_chunk.load(std::memory_order_relaxed) + 256u, N / 4);
    bool on = primed.load(std::memory_order_relaxed);
    if (!on && avail >= cushion + (uint32_t)n) on = true;
    if (on && avail > 3 * cushion + (uint32_t)n + 256u) {
        uint32_t keep = cushion + (uint32_t)n;
        skipped.fetch_add(avail - keep, std::memory_order_relaxed);
        ri = wi - keep;
        avail = keep;
    }
    int got = 0;
    if (on) {
        got = (int)std::min<uint32_t>(avail, (uint32_t)n);
        for (int f = 0; f < got; f++) x[f] = ring[(ri + (uint32_t)f) & (N - 1)];
        if (got < n) {
            underruns.fetch_add(1, std::memory_order_relaxed);
            on = false;
        }
    }
    for (int f = got; f < n; f++) x[f] = 0.0f;
    r.store(ri + (uint32_t)got, std::memory_order_release);
    fill.store(avail - (uint32_t)got, std::memory_order_relaxed);
    primed.store(on, std::memory_order_relaxed);
}


static struct SoundSystem {
    bool initialized = false;
#ifdef GFX
    SDL_AudioStream* stream = nullptr;
    // Push-mode stream for SOUND.PLAYBUFFER: scripts queue raw float32
    // samples directly, the SDL audio mixer combines this stream's
    // output with the synth's `stream` on the same device.
    SDL_AudioStream* pcm_stream = nullptr;
#endif
    int pcm_sample_rate = SAMPLE_RATE;
    int pcm_channels = 1;

    // Voices
    Voice voices[MAX_VOICES];
    TrackParams tracks[NUM_TRACKS];
    float track_envelopes[NUM_TRACKS] = {};

    // SFX
    std::unordered_map<int, SoundChunk> samples;
    // Samples SOUND.SAMPLE made itself; one no track uses any more is freed
    std::unordered_set<int> owned_samples;
    // Kit samples loaded by path, under ids above any SFX.LOAD id
    std::unordered_map<std::string, int> kit_paths;
    int next_kit_id = 1 << 30;
    SfxChannel sfx_channels[MAX_SFX_CHANNELS];
    int music_channel = -1;

    // Sequencer
    float bpm = 120.0f;
    double seq_time = 0.0;  // sequencer clock in cycles since start
    // The clock as frames counted from seq_base at tempo seq_bpm, so long
    // renders add no rounding drift
    double seq_base = 0.0, seq_bpm = 0.0;
    int64_t seq_frames = 0;

    void reset_clock() { seq_time = 0.0; seq_base = 0.0; seq_frames = 0; seq_bpm = bpm; clock_ns = 0; }

    // The anchor SOUND.CLOCK answers: cycle clock_cycle leaves the speaker
    // at steady-clock time clock_ns. out_latency_ns is how long a sample
    // waits in the stream and the device before it is heard.
    double clock_cycle = 0.0;
    int64_t clock_ns = 0;
    int64_t out_latency_ns = 0;
    int device_frames = 0;

    static int64_t steady_ns() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void set_anchor() {
        clock_cycle = seq_time;
        clock_ns = steady_ns() + out_latency_ns;
        g_anchor_seq.fetch_add(1, std::memory_order_acq_rel);
        g_anchor_cycle.store(clock_cycle, std::memory_order_relaxed);
        g_anchor_ns.store(clock_ns, std::memory_order_relaxed);
        g_anchor_cps.store(bpm / 240.0, std::memory_order_relaxed);
        g_anchor_seq.fetch_add(1, std::memory_order_release);
        g_anchor_valid.store(true, std::memory_order_release);
    }

    // Commands queued by SOUND.AT, applied by the mixer when the clock
    // reaches their cycle; equal cycles keep the order they were sent in
    struct SchedCmd {
        double at;
        uint64_t order;
        std::string name;
        std::function<Value(const std::vector<Value>&)> fn;
        std::vector<Value> args;
    };
    std::vector<SchedCmd> sched;
    uint64_t sched_order = 0;
    double sched_at = -1.0;   // the SOUND.AT target; below 0 commands apply at once
    bool in_sched = false;    // true while the mixer applies a queued command
    // After SOUND.SEEK the mixer leaves the queue alone until SOUND.AT ends
    // scheduling, so a rebuilt score lands in one piece
    bool sched_hold = false;
    bool muted[NUM_TRACKS] = {};
    float track_peak[NUM_TRACKS] = {};  // highest level since SOUND.LEVELS()

    // Applies every queued command due by cycle `until`, earliest first
    void run_sched(double until) {
        std::vector<SchedCmd> due;
        for (size_t i = 0; i < sched.size();) {
            if (sched[i].at <= until) {
                due.push_back(std::move(sched[i]));
                sched[i] = std::move(sched.back());
                sched.pop_back();
            } else {
                i++;
            }
        }
        std::sort(due.begin(), due.end(), [](const SchedCmd& a, const SchedCmd& b) {
            return a.at != b.at ? a.at < b.at : a.order < b.order;
        });
        in_sched = true;
        for (auto& c : due) {
            try { c.fn(c.args); }
            catch (const std::exception& e) {
                fprintf(stderr, "SOUND.AT %g: %s: %s\n", c.at, c.name.c_str(), e.what());
            }
        }
        in_sched = false;
    }

    double next_sched_at() const {
        double m = sched.front().at;
        for (auto& c : sched) m = std::min(m, c.at);
        return m;
    }
    // SOUND.RECORD: the master output, appended as 16-bit stereo PCM
    FILE* rec_file = nullptr;
    uint32_t rec_frames = 0;

    void record(const float* buffer, int num_frames) {
        std::vector<int16_t> pcm((size_t)num_frames * 2);
        for (size_t i = 0; i < pcm.size(); i++) {
            float s = std::max(-1.0f, std::min(1.0f, buffer[i]));
            pcm[i] = (int16_t)lrintf(s * 32767.0f);
        }
        fwrite(pcm.data(), sizeof(int16_t), pcm.size(), rec_file);
        rec_frames += (uint32_t)num_frames;
    }

    // Writes a WAV header for rec_frames frames at the start of the file
    void write_wav_header() {
        auto w32 = [this](uint32_t v) { fwrite(&v, 4, 1, rec_file); };
        auto w16 = [this](uint16_t v) { fwrite(&v, 2, 1, rec_file); };
        uint32_t data_bytes = rec_frames * 4;
        fseek(rec_file, 0, SEEK_SET);
        fwrite("RIFF", 1, 4, rec_file); w32(36 + data_bytes); fwrite("WAVE", 1, 4, rec_file);
        fwrite("fmt ", 1, 4, rec_file); w32(16); w16(1); w16(2);
        w32(SAMPLE_RATE); w32(SAMPLE_RATE * 4); w16(4); w16(16);
        fwrite("data", 1, 4, rec_file); w32(data_bytes);
    }

    void stop_recording() {
        if (!rec_file) return;
        write_wav_header();
        fclose(rec_file);
        rec_file = nullptr;
    }
    SeqLayer seq_layers[NUM_TRACKS];
    int dbg_triggers = 0;
    int dbg_alloc_fail = 0;

    // ── MIDI input played on the synth ──────────────────────────
    // Producers (MIDI port threads, SOUND.MIDIIN) append under midi_mtx; the
    // audio thread only try-locks and swaps, so it never waits.
    struct MidiMsg { uint8_t st, d1, d2; int64_t ns; };
    // A key range on one channel (0 = any) that plays a track, shifted by
    // transpose, for velocities vel_lo..vel_hi. bend = semitones at full
    // bend (0 ignores it); sustain = whether the pedal holds its keys.
    // mono plays one voice, legato glides it instead of restarting.
    // vel_cutoff / mod_cutoff = octaves the cutoff closes for a soft key /
    // opens at full mod wheel; mod_vibrato = semitones at full mod wheel.
    struct MidiZone {
        int track = 0, lo = 0, hi = 127, channel = 0, transpose = 0;
        int vel_lo = 1, vel_hi = 127;
        float bend = 2.0f;
        bool sustain = true, mono = false, legato = false;
        float vel_cutoff = 0.0f, mod_cutoff = 0.0f, mod_vibrato = 0.0f;
        // Mono: the keys held in order, the voice and the last velocity
        std::vector<int> held;
        int voice = -1, last_vel = 100;
        // Chord: semitones above each key, or chord_thirds > 0 stacks that
        // many thirds of the track scale. scale_lock moves every note onto
        // the track scale (SOUND.SCALE).
        std::vector<int> chord;
        int chord_thirds = 0;
        bool scale_lock = false;
        // Arpeggiator: the held keys play one after another, arp_rate steps
        // per cycle on the sequencer clock, over arp_octaves octaves; each
        // step sounds for arp_gate of its length. Latch keeps the keys after
        // they are let go, until the next key after a full release.
        int arp = 0, arp_rate = 16, arp_octaves = 1;
        float arp_gate = 0.5f;
        bool arp_latch = false;
        struct ArpKey { int note, vel, ch; bool down; };
        std::vector<ArpKey> arp_keys;
        int64_t arp_pos = 0, arp_last_step = INT64_MIN;
        bool arp_fresh = false;
        uint32_t arp_seed = 0x2545F491u;
    };
    enum ArpMode { ARP_OFF, ARP_UP, ARP_DOWN, ARP_UPDOWN, ARP_DOWNUP, ARP_RANDOM, ARP_PLAYED };
    // A controller driving a parameter: lo..hi along a straight or an
    // exponential curve, smoothed; with pickup it waits until the knob
    // passes the present value of the parameter.
    struct CcMap {
        int cc = 0, channel = 0, track = 0, param = 0;
        float lo = 0.0f, hi = 1.0f;
        bool expo = false, pickup = true, picked = false, moving = false;
        float target = 0.0f, cur = 0.0f;
        int last_cc = -1;
    };
    std::mutex midi_mtx;
    std::vector<MidiMsg> midi_in, midi_take;
    std::vector<MidiZone> zones;
    MidiZone all_keys;
    // Scratch for chords and arp steps, reserved once for the audio thread
    std::vector<int> chord_scratch, arp_seq, arp_vel;
    std::vector<CcMap> ccmaps;
    bool sustain_on[16] = {};
    bool device_mode = false;
    int64_t last_render_ns = 0;
    // The last key played, for split-point learning
    int last_note = -1, last_vel = 0, last_ch = 0;
    int64_t note_count = 0;
    // Latency counters for SOUND.MIDISTATS: time in the queue, the offset
    // into the buffer, and the output latency, summed and maximal
    int64_t ms_events = 0;
    double ms_wait_sum = 0, ms_wait_max = 0, ms_sched_sum = 0, ms_sched_max = 0;
    double ms_total_sum = 0, ms_total_max = 0;

    void push_midi(const unsigned char* m, size_t n) {
        if (n == 0) return;
        MidiMsg e{m[0], (uint8_t)(n > 1 ? m[1] : 0), (uint8_t)(n > 2 ? m[2] : 0), steady_ns()};
        std::lock_guard<std::mutex> lk(midi_mtx);
        if (midi_in.size() < 1024) midi_in.push_back(e);
    }

    static bool zone_hears(const MidiZone& z, int ch) { return z.channel == 0 || z.channel == ch; }

    // Gate-off `off` frames into the current buffer, after a delayed onset
    static void gate_off_at(Voice& v, int64_t off) {
        v.seq_controlled = true;
        v.gate_frames = std::max<int64_t>(0, off - v.delay_frames);
        if (v.sing.on) jdsing::release(v.sing, v.sing.t + v.gate_frames);
    }

    MidiZone* zone_of(const Voice& v) {
        if (v.midi_zone == -2) return &all_keys;
        if (v.midi_zone >= 0 && v.midi_zone < (int)zones.size()) return &zones[v.midi_zone];
        return nullptr;
    }

    // Glides or jumps a sounding voice to another key
    void retune(Voice& v, int note, const MidiZone& z) {
        auto& tp = tracks[z.track];
        float freq = midi_to_freq(std::clamp(note + z.transpose, 0, 127));
        if (tp.glide_time > 0.0f) {
            float from = v.glide_left > 0 ? v.glide_cur : v.frequency;
            v.glide_left = std::max<int64_t>(1, (int64_t)(tp.glide_time * SAMPLE_RATE));
            v.glide_cur = from;
            v.glide_ratio = std::pow(freq / from, 1.0f / (float)v.glide_left);
        } else {
            v.glide_left = 0;
        }
        v.frequency = freq;
        tp.last_freq = freq;
        v.midi_note = note;
    }

    // The kit sound a MIDI note names: the track's own map, else General MIDI
    static std::string kit_name_of(const TrackParams& tp, int note) {
        auto it = tp.padmap.find(note);
        if (it != tp.padmap.end()) return it->second;
        switch (note) {
            case 35: case 36: return "bd";
            case 37: return "rim";
            case 38: case 40: return "sd";
            case 39: return "cp";
            case 41: case 43: case 45: return "lt";
            case 47: case 48: return "mt";
            case 50: return "ht";
            case 42: case 44: return "hh";
            case 46: return "oh";
            case 49: case 51: case 52: case 55: case 57: case 59: return "cr";
            case 56: return "cb";
            case 75: return "cl";
            case 69: case 70: case 82: return "sh";
            default: return "";
        }
    }

    // A one-shot hit of the kit sound the note names; note off does not stop it
    int start_kit_voice(const MidiZone& z, int ch, int n, int vel, int64_t off) {
        auto& tp = tracks[z.track];
        auto it = tp.kit.find(kit_name_of(tp, n));
        if (it == tp.kit.end() || it->second.ids.empty()) return -1;
        int vi = allocate_voice(z.track);
        if (vi < 0) { dbg_alloc_fail++; return -1; }
        auto& v = voices[vi];
        v.frequency = tp.sample_base_freq;
        start_envelopes(v, tp);
        v.sample_id = it->second.ids[0];
        v.sample_gain = it->second.gain;
        v.sample_loop = false;
        v.gain = vel / 127.0f;
        v.delay_frames = off;
        v.choke = it->second.choke;
        v.choke_pending = v.choke > 0;
        v.midi_ch = ch;
        return vi;
    }

    // A note moved onto the nearest note of the track scale; a tie goes down
    int scale_snap(const TrackParams& tp, int note) const {
        if (tp.scale_intervals.empty()) return note;
        int rel = note - tp.scale_root_midi;
        int pc = ((rel % 12) + 12) % 12;
        int best = 0, best_d = 99;
        for (int iv : tp.scale_intervals) {
            for (int wrap = -12; wrap <= 12; wrap += 12) {
                int d = iv + wrap - pc;
                if (std::abs(d) < std::abs(best_d) || (std::abs(d) == std::abs(best_d) && d < best_d)) {
                    best_d = d;
                    best = d;
                }
            }
        }
        return note + best;
    }

    // The notes one key plays: the key, its chord, all on the scale if locked
    void key_notes(const MidiZone& z, int key, std::vector<int>& out) const {
        const auto& tp = tracks[z.track];
        out.clear();
        if (z.chord_thirds > 0 && !tp.scale_intervals.empty()) {
            int n = (int)tp.scale_intervals.size();
            int root = scale_snap(tp, key);
            int rel = root - tp.scale_root_midi;
            int oct = (rel >= 0) ? rel / 12 : (rel - 11) / 12;
            int pc = rel - oct * 12;
            int idx = 0;
            for (int i = 0; i < n; i++) if (tp.scale_intervals[i] == pc) idx = i;
            for (int k = 0; k < z.chord_thirds; k++) {
                int d = idx + 2 * k;
                out.push_back(tp.scale_root_midi + (oct + d / n) * 12 + tp.scale_intervals[d % n]);
            }
            return;
        }
        if (z.chord.empty()) out.push_back(key);
        else for (int iv : z.chord) out.push_back(key + iv);
        if (z.scale_lock) for (auto& x : out) x = scale_snap(tp, x);
    }

    // The next syllable of the track's lyric, or a hum once it has run out
    static const jdsing::Syllable& next_syllable(TrackParams& tp) {
        static const jdsing::Syllable hum = jdsing::parse_syllable("oo");
        return tp.lyric_at < tp.lyric.size() ? tp.lyric[tp.lyric_at++] : hum;
    }

    int start_midi_voice(MidiZone& z, int zi, int ch, int note, int vel, int64_t off) {
        int n = note + z.transpose;
        if (n < 0 || n > 127) return -1;
        auto& tp = tracks[z.track];
        if (!tp.kit.empty()) return start_kit_voice(z, ch, n, vel, off);
        int vi = allocate_voice(z.track);
        if (vi < 0) { dbg_alloc_fail++; return -1; }
        auto& v = voices[vi];
        float freq = midi_to_freq(n);
        v.frequency = freq;
        if (tp.glide_time > 0.0f && tp.last_freq > 0.0f && !tp.glide_marked) {
            v.glide_left = std::max<int64_t>(1, (int64_t)(tp.glide_time * SAMPLE_RATE));
            v.glide_cur = tp.last_freq;
            v.glide_ratio = std::pow(freq / tp.last_freq, 1.0f / (float)v.glide_left);
        }
        tp.last_freq = freq;
        start_envelopes(v, tp);
        if (tp.waveform == Waveform::SAMPLE) {
            v.sample_id = tp.sample_id;
            v.sample_loop = tp.sample_loop;
            v.sample_pos = 0;
        }
        v.gain = vel / 127.0f;
        v.vel_cutoff = std::exp2(z.vel_cutoff * (vel / 127.0f - 1.0f));
        v.delay_frames = off;
        v.midi_note = note;
        v.midi_ch = ch;
        v.midi_zone = zi;
        if (tp.sing) {
            jdsing::start_open(v.sing, next_syllable(tp));
            tp.sung_count++;
            tp.sung_voice = vi;
        }
        return vi;
    }

    bool mono_voice_live(const MidiZone& z) const {
        if (z.voice < 0) return false;
        const auto& v = voices[z.voice];
        return v.track == z.track && v.midi_note >= 0 && !v.midi_released && v.env.state != EnvState::OFF;
    }

    void zone_note_on(MidiZone& z, int zi, int ch, int note, int vel, int64_t off) {
        if (vel < z.vel_lo || vel > z.vel_hi) return;
        if (z.arp != ARP_OFF) { arp_key_on(z, ch, note, vel); return; }
        if (!z.mono) {
            key_notes(z, note, chord_scratch);
            auto& stp = tracks[z.track];
            size_t lyric_was = stp.lyric_at;
            int64_t sung_was = stp.sung_count;
            for (int n : chord_scratch) {
                stp.lyric_at = lyric_was;
                int vi = start_midi_voice(z, zi, ch, n, vel, off);
                if (vi >= 0 && voices[vi].midi_note >= 0) voices[vi].midi_note = note;
            }
            if (stp.sing && stp.sung_count > sung_was) {
                stp.lyric_at = std::min(lyric_was + 1, std::max(lyric_was, stp.lyric.size()));
                stp.sung_count = sung_was + 1;
            }
            return;
        }
        z.held.erase(std::remove(z.held.begin(), z.held.end(), note), z.held.end());
        z.held.push_back(note);
        z.last_vel = vel;
        if (mono_voice_live(z)) {
            auto& v = voices[z.voice];
            if (z.legato) { retune(v, note, z); v.midi_ch = ch; return; }
            v.midi_released = true;
            gate_off_at(v, off);
        }
        z.voice = start_midi_voice(z, zi, ch, note, vel, off);
    }

    void arp_key_on(MidiZone& z, int ch, int note, int vel) {
        bool any_down = false;
        for (const auto& k : z.arp_keys) any_down = any_down || k.down;
        if (!any_down && z.arp_latch) z.arp_keys.clear();
        if (z.arp_keys.empty()) { z.arp_pos = 0; z.arp_fresh = true; }
        z.arp_keys.erase(std::remove_if(z.arp_keys.begin(), z.arp_keys.end(),
            [&](const MidiZone::ArpKey& k) { return k.note == note; }), z.arp_keys.end());
        z.arp_keys.push_back({note, vel, ch, true});
    }

    // A key let go leaves the arp, unless latch or the pedal holds it
    void arp_key_off(MidiZone& z, int ch, int note) {
        for (size_t i = 0; i < z.arp_keys.size(); i++) {
            if (z.arp_keys[i].note != note) continue;
            if (z.arp_latch || (sustain_on[ch - 1] && z.sustain)) z.arp_keys[i].down = false;
            else z.arp_keys.erase(z.arp_keys.begin() + i);
            return;
        }
    }

    // The notes of one arp step, in playing order, with the velocity of the
    // key each one comes from
    void arp_sequence(MidiZone& z) {
        arp_seq.clear();
        arp_vel.clear();
        for (const auto& k : z.arp_keys) {
            key_notes(z, k.note, chord_scratch);
            for (int n : chord_scratch) {
                bool dup = false;
                for (int x : arp_seq) dup = dup || x == n;
                if (!dup) { arp_seq.push_back(n); arp_vel.push_back(k.vel); }
            }
        }
        if (z.arp != ARP_PLAYED) {
            for (size_t i = 1; i < arp_seq.size(); i++)
                for (size_t j = i; j > 0 && arp_seq[j - 1] > arp_seq[j]; j--) {
                    std::swap(arp_seq[j - 1], arp_seq[j]);
                    std::swap(arp_vel[j - 1], arp_vel[j]);
                }
        }
        size_t one = arp_seq.size();
        for (int o = 1; o < z.arp_octaves; o++)
            for (size_t i = 0; i < one; i++) {
                arp_seq.push_back(arp_seq[i] + 12 * o);
                arp_vel.push_back(arp_vel[i]);
            }
        size_t n = arp_seq.size();
        if (z.arp == ARP_DOWN || z.arp == ARP_DOWNUP) {
            std::reverse(arp_seq.begin(), arp_seq.end());
            std::reverse(arp_vel.begin(), arp_vel.end());
        }
        if ((z.arp == ARP_UPDOWN || z.arp == ARP_DOWNUP) && n > 2)
            for (size_t i = n - 2; i >= 1; i--) {
                arp_seq.push_back(arp_seq[i]);
                arp_vel.push_back(arp_vel[i]);
            }
    }

    void arp_step(MidiZone& z, int zi, int64_t off, double step_cycles, double cps) {
        if (z.arp_keys.empty()) return;
        arp_sequence(z);
        if (arp_seq.empty()) return;
        size_t i;
        if (z.arp == ARP_RANDOM) {
            z.arp_seed = z.arp_seed * 1664525u + 1013904223u;
            i = (z.arp_seed >> 8) % arp_seq.size();
        } else {
            i = (size_t)(z.arp_pos % (int64_t)arp_seq.size());
        }
        z.arp_pos++;
        int ch = z.arp_keys.back().ch;
        int vi = start_midi_voice(z, zi, ch, arp_seq[i], arp_vel[i], off);
        if (vi < 0) return;
        auto& v = voices[vi];
        v.midi_note = -1;
        v.seq_controlled = true;
        v.gate_frames = std::max<int64_t>(1, (int64_t)(z.arp_gate * step_cycles / cps * SAMPLE_RATE));
        if (v.sing.on) jdsing::start(v.sing, v.sing.syl, v.gate_frames);
    }

    // The arp steps that fall into cycles t0..t1 of this block. A first key
    // in the first quarter of a step plays at once, else it waits for the
    // next step.
    void run_arps(double t0, double t1, double phase_inc, double cps) {
        if (!(cps > 0.0) || !(phase_inc > 0.0)) return;
        auto run = [&](MidiZone& z, int zi) {
            if (z.arp == ARP_OFF) return;
            if (z.arp_keys.empty()) { z.arp_fresh = false; return; }
            double r = (double)z.arp_rate;
            if (z.arp_fresh) {
                z.arp_fresh = false;
                double s = std::floor(t0 * r);
                if (t0 * r - s < 0.25 && (int64_t)s != z.arp_last_step) {
                    z.arp_last_step = (int64_t)s;
                    arp_step(z, zi, 0, 1.0 / r, cps);
                }
            }
            for (int64_t k = (int64_t)std::ceil(t0 * r - 1e-9); (double)k / r < t1; k++) {
                if (k == z.arp_last_step) continue;
                z.arp_last_step = k;
                int64_t off = (int64_t)(((double)k / r - t0) / phase_inc);
                arp_step(z, zi, std::max<int64_t>(0, off), 1.0 / r, cps);
            }
        };
        if (zones.empty()) run(all_keys, -2);
        else for (int i = 0; i < (int)zones.size(); i++) run(zones[i], i);
    }

    // A key up in a mono zone falls back to the last key still held
    void zone_note_off(MidiZone& z, int zi, int ch, int note, int64_t off) {
        if (z.arp != ARP_OFF) { arp_key_off(z, ch, note); return; }
        z.held.erase(std::remove(z.held.begin(), z.held.end(), note), z.held.end());
        if (!mono_voice_live(z) || voices[z.voice].midi_note != note || z.held.empty()) return;
        if (sustain_on[ch - 1] && z.sustain) return;
        int back = z.held.back();
        auto& v = voices[z.voice];
        if (z.legato) { retune(v, back, z); return; }
        v.midi_released = true;
        gate_off_at(v, off);
        z.voice = start_midi_voice(z, zi, ch, back, z.last_vel, off);
    }

    // The present value of a mapped parameter on the 0..1 scale of the knob
    float cc_position(const CcMap& m) {
        float* dst = mod_target(tracks[m.track], m.param);
        float v = dst ? *dst : m.lo;
        if (mm_on[m.track][m.param]) v = mm_base[m.track][m.param];
        if (m.expo) return (float)(std::log(std::max(v, 1e-6f) / m.lo) / std::log(m.hi / m.lo));
        return (m.hi != m.lo) ? (v - m.lo) / (m.hi - m.lo) : 0.0f;
    }

    void cc_event(int ch, int cc, int val) {
        float x = val / 127.0f;
        for (auto& m : ccmaps) {
            if (m.cc != cc || (m.channel != 0 && m.channel != ch)) continue;
            if (m.pickup && !m.picked) {
                float p = std::clamp(cc_position(m), 0.0f, 1.0f);
                float lastx = m.last_cc / 127.0f;
                if (std::abs(x - p) <= 1.5f / 127.0f || (m.last_cc >= 0 && (lastx - p) * (x - p) <= 0.0f))
                    m.picked = true;
                m.last_cc = val;
                if (!m.picked) continue;
            }
            m.target = m.expo ? m.lo * std::pow(m.hi / m.lo, x) : m.lo + (m.hi - m.lo) * x;
            if (!m.moving) {
                float* dst = mod_target(tracks[m.track], m.param);
                m.cur = dst ? *dst : m.target;
                m.moving = true;
            }
        }
    }

    // Moves the mapped parameters towards their targets, about 10 ms to settle
    void apply_ccmaps(int frames) {
        float k = 1.0f - std::exp(-(float)frames / (0.01f * SAMPLE_RATE));
        for (auto& m : ccmaps) {
            if (!m.moving) continue;
            float* dst = mod_target(tracks[m.track], m.param);
            if (!dst) { m.moving = false; continue; }
            m.cur += (m.target - m.cur) * k;
            if (std::abs(m.target - m.cur) <= 1e-4f * std::max(1.0f, std::abs(m.target))) {
                m.cur = m.target;
                m.moving = false;
            }
            *dst = m.cur;
        }
    }

    // ── Modulation matrix ───────────────────────────────────────
    // A slot adds amount x source to a track parameter, on top of its base
    // value. Cutoff and the times move in octaves, the rest in their own
    // units. The base follows any outside write (a knob, SOUND.PARAM,
    // SOUND.FILTER), so modulation and hands-on control stack.
    enum MmSource { MM_LFO1, MM_LFO2, MM_WHEEL, MM_AFTER, MM_VEL, MM_NOTE, MM_RAND, MM_CC };
    struct MmSlot { int src = 0, cc = 0, track = 0, param = 0; float amount = 0.0f; };
    std::vector<MmSlot> mm_slots;
    float mm_base[NUM_TRACKS][MP_COUNT] = {};
    float mm_last[NUM_TRACKS][MP_COUNT] = {};
    bool mm_on[NUM_TRACKS][MP_COUNT] = {};
    double mm_lfo_phase[2] = {0.0, 0.0};
    float mm_lfo_rate[2] = {1.0f, 0.25f};
    ModShape mm_lfo_shape[2] = {ModShape::SINE, ModShape::TRI};
    float mm_cc[128] = {};
    float mm_after = 0.0f, mm_vel = 0.0f, mm_note = 0.0f, mm_rand = 0.0f;
    uint32_t mm_seed = 0x9E3779B9u;
    uint32_t grain_seed = 0x6C8E9CF5u;
    uint32_t voc_seed = 0x1B873593u;
    // The live input's bands, analysed once a frame for each track that
    // vocodes it
    jdvoc::Live live_voc[NUM_TRACKS];

    // Sources: LFOs, note and random are -1..1, the rest 0..1
    float mm_value(int src, int cc) const {
        switch (src) {
            case MM_LFO1: case MM_LFO2: {
                int i = src - MM_LFO1;
                return 2.0f * mod_signal(mm_lfo_shape[i], mm_lfo_phase[i]) - 1.0f;
            }
            case MM_WHEEL: return mm_cc[1];
            case MM_AFTER: return mm_after;
            case MM_VEL:   return mm_vel;
            case MM_NOTE:  return mm_note;
            case MM_RAND:  return mm_rand;
            default:       return mm_cc[cc & 127];
        }
    }

    static bool mm_by_ratio(int p) {
        return p == MP_CUTOFF || p == MP_ATTACK || p == MP_DECAY || p == MP_RELEASE || p == MP_LFORATE;
    }

    static float mm_clamp(int p, float v) {
        switch (p) {
            case MP_CUTOFF: return std::clamp(v, 10.0f, 20000.0f);
            case MP_RESONANCE: case MP_SUSTAIN: case MP_PAN: case MP_REVERB: case MP_DELAY:
                return std::clamp(v, 0.0f, 1.0f);
            case MP_CRUSH: return std::clamp(v, 1.0f, 16.0f);
            case MP_VOWEL: return std::clamp(v, 0.0f, 4.0f);
            case MP_PITCH: case MP_FENV: return v;
            default: return std::max(v, 0.0f);
        }
    }

    void apply_matrix(int frames) {
        for (int i = 0; i < 2; i++) {
            mm_lfo_phase[i] += mm_lfo_rate[i] * frames / (double)SAMPLE_RATE;
            if (mm_lfo_phase[i] > 1e6) mm_lfo_phase[i] -= 1e6;
        }
        for (size_t i = 0; i < mm_slots.size(); i++) {
            const auto& s = mm_slots[i];
            bool first = true;
            for (size_t j = 0; j < i && first; j++)
                if (mm_slots[j].track == s.track && mm_slots[j].param == s.param) first = false;
            if (!first) continue;
            float* dst = mod_target(tracks[s.track], s.param);
            if (!dst) continue;
            float& base = mm_base[s.track][s.param];
            float& last = mm_last[s.track][s.param];
            if (*dst != last) base = *dst;
            float total = 0.0f;
            for (size_t j = i; j < mm_slots.size(); j++) {
                const auto& o = mm_slots[j];
                if (o.track == s.track && o.param == s.param) total += o.amount * mm_value(o.src, o.cc);
            }
            float v = mm_by_ratio(s.param) ? base * std::exp2(total) : base + total;
            v = mm_clamp(s.param, v);
            *dst = v;
            last = v;
        }
    }

    // Starts or stops the matrix on one parameter, keeping its base value
    void mm_refresh(int t, int p) {
        bool used = false;
        for (const auto& s : mm_slots) if (s.track == t && s.param == p) used = true;
        float* dst = mod_target(tracks[t], p);
        if (!dst) return;
        if (used && !mm_on[t][p]) { mm_base[t][p] = *dst; mm_last[t][p] = *dst; }
        if (!used && mm_on[t][p]) *dst = mm_base[t][p];
        mm_on[t][p] = used;
    }

    template <typename F> void each_zone(int ch, F f) {
        if (zones.empty()) { if (zone_hears(all_keys, ch)) f(all_keys, -2); return; }
        for (int i = 0; i < (int)zones.size(); i++)
            if (zone_hears(zones[i], ch)) f(zones[i], i);
    }

    void midi_event(const MidiMsg& e, int64_t off) {
        int kind = e.st >> 4, ch = (e.st & 15) + 1;
        int note = e.d1;
        if (kind == 11) mm_cc[e.d1 & 127] = e.d2 / 127.0f;
        else if (kind == 13) mm_after = e.d1 / 127.0f;
        else if (kind == 10) mm_after = e.d2 / 127.0f;
        if (kind == 9 && e.d2 > 0) {
            last_note = note; last_vel = e.d2; last_ch = ch; note_count++;
            mm_vel = e.d2 / 127.0f;
            mm_note = (note - 60) / 60.0f;
            mm_seed = mm_seed * 1664525u + 1013904223u;
            mm_rand = (float)(mm_seed >> 8) / (float)(1u << 23) - 1.0f;
            each_zone(ch, [&](MidiZone& z, int zi) {
                if (note >= z.lo && note <= z.hi) zone_note_on(z, zi, ch, note, e.d2, off);
            });
        } else if (kind == 8 || kind == 9) {
            each_zone(ch, [&](MidiZone& z, int zi) {
                if ((z.mono || z.arp != ARP_OFF) && note >= z.lo && note <= z.hi) zone_note_off(z, zi, ch, note, off);
            });
            for (auto& v : voices) {
                if (v.midi_note != note || v.midi_ch != ch || v.midi_released) continue;
                if (v.env.state == EnvState::OFF) continue;
                MidiZone* z = zone_of(v);
                if (z && z->mono && !z->held.empty()) continue;
                v.midi_released = true;
                if (sustain_on[ch - 1] && (!z || z->sustain)) v.midi_sustained = true;
                else gate_off_at(v, off);
            }
        } else if (kind == 11 && e.d1 == 64) {
            sustain_on[ch - 1] = e.d2 >= 64;
            if (!sustain_on[ch - 1]) {
                for (auto& v : voices)
                    if (v.midi_sustained && v.midi_ch == ch) {
                        v.midi_sustained = false;
                        if (v.env.state != EnvState::OFF) gate_off_at(v, off);
                    }
                each_zone(ch, [&](MidiZone& z, int) {
                    if (!z.arp_latch)
                        z.arp_keys.erase(std::remove_if(z.arp_keys.begin(), z.arp_keys.end(),
                            [](const MidiZone::ArpKey& k) { return !k.down; }), z.arp_keys.end());
                });
                each_zone(ch, [&](MidiZone& z, int) {
                    if (z.mono && z.held.empty() && mono_voice_live(z)) {
                        voices[z.voice].midi_released = true;
                        gate_off_at(voices[z.voice], off);
                    }
                });
            }
        } else if (kind == 11 && (e.d1 == 120 || e.d1 == 123)) {
            // All sound off (120) cuts at once, all notes off (123) releases
            sustain_on[ch - 1] = false;
            each_zone(ch, [&](MidiZone& z, int) { z.held.clear(); z.arp_keys.clear(); });
            for (auto& v : voices) {
                if (v.midi_ch != ch || v.env.state == EnvState::OFF) continue;
                v.midi_released = true;
                v.midi_sustained = false;
                if (e.d1 == 120) v.env.state = EnvState::OFF;
                else gate_off_at(v, off);
            }
        } else if (kind == 11) {
            if (e.d1 == 1) {
                float w = e.d2 / 127.0f;
                each_zone(ch, [&](MidiZone& z, int) {
                    auto& tp = tracks[z.track];
                    tp.wheel_vib = z.mod_vibrato * w;
                    tp.wheel_cutoff = std::exp2(z.mod_cutoff * w);
                });
            }
            cc_event(ch, e.d1, e.d2);
        } else if (kind == 14) {
            float amount = (float)(((e.d2 << 7) | e.d1) - 8192) / 8192.0f;
            each_zone(ch, [&](MidiZone& z, int) {
                if (z.bend != 0.0f) tracks[z.track].bend_ratio = std::exp2(amount * z.bend / 12.0f);
            });
        }
    }

    // Plays the queued MIDI input at the start of a buffer. With a device,
    // an event lands as far into this buffer as it arrived into the last
    // callback period, so every key waits the same time instead of up to
    // a whole buffer.
    void drain_midi(int num_frames) {
        int64_t now = steady_ns();
        {
            std::unique_lock<std::mutex> lk(midi_mtx, std::try_to_lock);
            if (lk.owns_lock()) midi_take.swap(midi_in);
        }
        int64_t period = now - last_render_ns;
        for (const auto& e : midi_take) {
            int64_t off = 0;
            if (device_mode && last_render_ns > 0 && period > 0 && num_frames > 1) {
                double frac = std::clamp((double)(e.ns - last_render_ns) / (double)period, 0.0, 1.0);
                off = (int64_t)(frac * (num_frames - 1));
            }
            double wait_ms = (now - e.ns) / 1e6;
            double sched_ms = off * 1000.0 / SAMPLE_RATE;
            double total_ms = wait_ms + sched_ms + out_latency_ns / 1e6;
            ms_events++;
            ms_wait_sum += wait_ms;  ms_wait_max = std::max(ms_wait_max, wait_ms);
            ms_sched_sum += sched_ms; ms_sched_max = std::max(ms_sched_max, sched_ms);
            ms_total_sum += total_ms; ms_total_max = std::max(ms_total_max, total_ms);
            midi_event(e, off);
        }
        midi_take.clear();
        last_render_ns = now;
    }

    // Effect buses: track sends go to the bus of the track's orbit
    FxBus buses[NUM_ORBITS];
    Compressor compressor;
    bool compressor_active = false;
    Limiter limiter;
    bool limiter_active = false;
    LoudnessMeter meter;
    // Distortion
    float distortion_amount = 0.0f;
    // Master: false divides the mix by sqrt(active voices), true scales
    // every voice by a fixed headroom
    bool master_fixed = false;
    float master_headroom = 0.5f;

    // Visualization
    std::vector<float> wave_buffer;
    std::vector<float> reverb_bus_wave;
    std::vector<float> delay_bus_wave;
    size_t wave_pos = 0;  // next write in the three wave rings

    int allocate_voice(int track) {
        // Find free voice
        for (int i = 0; i < MAX_VOICES; i++) {
            if (voices[i].env.state == EnvState::OFF) {
                voices[i] = Voice{};
                voices[i].track = track;
                return i;
            }
        }
        // Steal quietest releasing voice
        int best = -1; float best_level = 999.0f;
        for (int i = 0; i < MAX_VOICES; i++) {
            if (voices[i].env.state == EnvState::RELEASE && voices[i].env.level < best_level) {
                best = i; best_level = voices[i].env.level;
            }
        }
        // Nothing is releasing: steal the quietest held note instead of
        // returning -1. A program that never calls SOUND.RELEASE would
        // otherwise fill the pool with sustaining voices and go silent
        // for good - including its sound effects.
        if (best < 0) {
            best_level = 999.0f;
            for (int i = 0; i < MAX_VOICES; i++) {
                if (voices[i].env.state == EnvState::SUSTAIN && voices[i].env.level < best_level) {
                    best = i; best_level = voices[i].env.level;
                }
            }
        }
        if (best >= 0) { voices[best] = Voice{}; voices[best].track = track; }
        return best;
    }

    // Releases the sounding voices in the choke group of voice `vi`.
    void choke(int vi) {
        const auto& src = voices[vi];
        for (int i = 0; i < MAX_VOICES; i++) {
            auto& v = voices[i];
            if (i == vi || v.track != src.track || v.choke != src.choke) continue;
            if (v.env.state == EnvState::OFF || v.delay_frames > 0 || v.choke_pending) continue;
            v.env.gate_off();
        }
    }

    // A track's insert on the sum of its voices: a stereo chorus, two taps
    // swinging a quarter period apart, then the stereo width (mid/side)
    void run_insert(TrackParams& tp, float& l, float& r) {
        if (tp.chorus_mix > 0.0f) {
            const int n = 4096;  // frames, stereo interleaved
            if (tp.chorus_buf.size() != (size_t)n * 2) { tp.chorus_buf.assign(n * 2, 0.0f); tp.chorus_head = 0; }
            tp.chorus_buf[tp.chorus_head * 2] = l;
            tp.chorus_buf[tp.chorus_head * 2 + 1] = r;
            auto tap = [&](int ch, float ph) {
                float ms = 14.0f + tp.chorus_depth * std::sin(2.0f * (float)M_PI * ph);
                float d = std::clamp(ms * 0.001f * SAMPLE_RATE, 1.0f, (float)n - 2.0f);
                // whole frames back, wrapped in integers, and the fraction
                // towards the frame before
                int back = (int)d;
                float fr = d - (float)back;
                int i1 = ((tp.chorus_head - back) % n + n) % n;
                int i0 = (i1 + n - 1) % n;
                return tp.chorus_buf[i1 * 2 + ch] * (1.0f - fr) + tp.chorus_buf[i0 * 2 + ch] * fr;
            };
            float wl = tap(0, tp.chorus_lfo), wr = tap(1, tp.chorus_lfo + 0.25f);
            tp.chorus_head = (tp.chorus_head + 1) % n;
            tp.chorus_lfo += tp.chorus_rate / SAMPLE_RATE;
            if (tp.chorus_lfo >= 1.0f) tp.chorus_lfo -= 1.0f;
            float m = std::clamp(tp.chorus_mix, 0.0f, 1.0f);
            l = l * (1.0f - 0.5f * m) + wl * m * 0.7f;
            r = r * (1.0f - 0.5f * m) + wr * m * 0.7f;
        }
        if (tp.width != 1.0f) {
            float mid = 0.5f * (l + r), side = 0.5f * (l - r) * tp.width;
            l = mid + side; r = mid - side;
        }
    }

    float generate_waveform(Waveform wf, float phase, float dt) {
        switch (wf) {
            case Waveform::SINE: return std::sin(phase * 2.0f * (float)M_PI);
            case Waveform::SAW: {
                float t = std::fmod(phase, 1.0f); if (t < 0) t += 1.0f;
                return (2.0f * t - 1.0f) - poly_blep(t, dt);
            }
            case Waveform::SQUARE: {
                float t = std::fmod(phase, 1.0f); if (t < 0) t += 1.0f;
                float v = (t < 0.5f) ? 1.0f : -1.0f;
                v += poly_blep(t, dt);
                v -= poly_blep(std::fmod(t + 0.5f, 1.0f), dt);
                return v;
            }
            case Waveform::TRIANGLE: {
                float t = std::fmod(phase, 1.0f); if (t < 0) t += 1.0f;
                return 2.0f * std::abs(2.0f * t - 1.0f) - 1.0f;
            }
            case Waveform::NOISE: return ((float)rand() / RAND_MAX) * 2.0f - 1.0f;
            default: return 0.0f;
        }
    }

    // One oscillator sample; a wavetable reads the band-limited copy that fits
    // under Nyquist at this pitch and blends the two frames around WTPOS
    float osc(const TrackParams& tp, Waveform wf, float phase, float dt) {
        if (wf != Waveform::WAVETABLE) return generate_waveform(wf, phase, dt);
        const Wavetable* wt = tp.wavetable.get();
        if (!wt || wt->frames == 0) return generate_waveform(Waveform::SINE, phase, dt);
        float t = phase - std::floor(phase);
        float fits = dt > 0.0f ? 0.5f / dt : (float)(WT_LEN / 2);
        int level = 0;
        while (level < WT_LEVELS - 1 && (float)((WT_LEN / 2) >> level) > fits) level++;
        float pos = std::clamp(tp.wt_pos, 0.0f, 1.0f) * (float)(wt->frames - 1);
        // integer clamps: a NaN position must not index outside the table
        int f0 = std::clamp((int)pos, 0, wt->frames - 1);
        int f1 = std::min(f0 + 1, wt->frames - 1);
        float ff = std::clamp(pos - (float)f0, 0.0f, 1.0f);
        float x = t * WT_LEN;
        int i0 = (int)x & (WT_LEN - 1);
        int i1 = (i0 + 1) & (WT_LEN - 1);
        float fx = x - std::floor(x);
        const float* a = wt->wave(f0, level);
        const float* b = wt->wave(f1, level);
        float va = a[i0] + (a[i1] - a[i0]) * fx;
        float vb = b[i0] + (b[i1] - b[i0]) * fx;
        return va + (vb - va) * ff;
    }

    void generate_voice(Voice& v, float& out_l, float& out_r) {
        auto& tp = tracks[v.track];
        float dt = 1.0f / SAMPLE_RATE;
        float dt_freq = v.frequency / SAMPLE_RATE;

        float freq = v.frequency;
        if (v.glide_left > 0) {
            freq = v.glide_cur;
            v.glide_cur *= v.glide_ratio;
            v.glide_left--;
        }
        if (tp.pitch_semis != 0.0f) freq *= std::exp2(tp.pitch_semis / 12.0f);
        freq *= tp.bend_ratio;
        if (tp.wheel_vib > 0.0f) {
            freq *= std::exp2(std::sin(v.wheel_phase * 2.0f * (float)M_PI) * tp.wheel_vib / 12.0f);
            v.wheel_phase += 5.5f * dt;
            if (v.wheel_phase >= 1.0f) v.wheel_phase -= 1.0f;
        }

        // LFO
        if (tp.lfo_freq > 0 && tp.lfo_depth > 0) {
            float lfo = std::sin(v.lfo_phase * 2.0f * (float)M_PI);
            freq += lfo * tp.lfo_depth;
            v.lfo_phase += tp.lfo_freq * dt;
        }

        // FM
        float fm_mod = 0.0f;
        if (tp.fm_amount > 0) {
            fm_mod = std::sin(v.fm_phase * 2.0f * (float)M_PI) * tp.fm_amount / (2.0f * (float)M_PI);
            v.fm_phase += freq * tp.fm_ratio * dt;
        }

        float sample_l = 0, sample_r = 0;

        // Sample playback, read between frames by linear interpolation
        if (v.sample_id >= 0) {
            auto sit = samples.find(v.sample_id);
            if (sit != samples.end()) {
                const auto& d = sit->second.data;
                const int64_t n = (int64_t)(d.size() / 2);
                auto at = [&](double p, float& l, float& r) {
                    int64_t i = (int64_t)p;
                    if (p < 0.0 || i >= n) { l = r = 0.0f; return; }
                    int64_t j = i + 1 < n ? i + 1 : i;
                    float f = (float)(p - (double)i);
                    l = d[i * 2] + (d[j * 2] - d[i * 2]) * f;
                    r = d[i * 2 + 1] + (d[j * 2 + 1] - d[i * 2 + 1]) * f;
                };
                const bool own = v.sample_id == tp.sample_id;
                const double rate = freq / tp.sample_base_freq;
                if (own && tp.grain_size > 0.0f && n > 0) {
                    // Granular: Hann-windowed grains around grain_pos at the
                    // key's pitch, summed and scaled by their overlap
                    int64_t glen = std::max<int64_t>(16, (int64_t)(tp.grain_size * SAMPLE_RATE));
                    v.grain_clock += tp.grain_density / (double)SAMPLE_RATE;
                    if (v.grain_clock >= 1.0) {
                        v.grain_clock -= std::floor(v.grain_clock);
                        for (auto& g : v.grains) {
                            if (g.on) continue;
                            grain_seed = grain_seed * 1664525u + 1013904223u;
                            double jitter = ((double)(grain_seed >> 8) / (double)(1u << 24) * 2.0 - 1.0) * tp.grain_spray;
                            double centre = std::clamp((double)tp.grain_pos + jitter, 0.0, 1.0) * (double)(n - 1);
                            g.pos = std::max(0.0, centre - 0.5 * (double)glen * rate);
                            g.step = rate;
                            g.age = 0;
                            g.len = glen;
                            g.on = true;
                            break;
                        }
                    }
                    for (auto& g : v.grains) {
                        if (!g.on) continue;
                        float gl, gr;
                        at(g.pos, gl, gr);
                        float w = 0.5f - 0.5f * std::cos(2.0f * (float)M_PI * (float)g.age / (float)g.len);
                        sample_l += gl * w;
                        sample_r += gr * w;
                        g.pos += g.step;
                        if (++g.age >= g.len || g.pos >= (double)n) g.on = false;
                    }
                    float overlap = std::max(1.0f, 0.5f * tp.grain_density * (float)glen / (float)SAMPLE_RATE);
                    sample_l *= v.sample_gain / overlap;
                    sample_r *= v.sample_gain / overlap;
                } else if (v.sample_pos < (double)n) {
                    at(v.sample_pos, sample_l, sample_r);
                    // A loop runs over the track's region when it has one, else
                    // the whole sample; before the seam it fades into the
                    // frames before the loop start
                    bool region = own && tp.loop_end > tp.loop_start;
                    int64_t ls = region ? tp.loop_start : 0;
                    int64_t le = region ? std::min(tp.loop_end, n) : n;
                    int64_t xf = (own && v.sample_loop) ? std::min<int64_t>(tp.loop_xfade, ls) : 0;
                    if (v.sample_loop && xf > 0 && le > ls && v.sample_pos >= (double)(le - xf)) {
                        float a = (float)((v.sample_pos - (double)(le - xf)) / (double)xf);
                        float l2, r2;
                        at(v.sample_pos - (double)(le - ls), l2, r2);
                        sample_l += (l2 - sample_l) * a;
                        sample_r += (r2 - sample_r) * a;
                    }
                    sample_l *= v.sample_gain;
                    sample_r *= v.sample_gain;
                    v.sample_pos += rate;
                    if (v.sample_loop && le > ls && v.sample_pos >= (double)le) v.sample_pos -= (double)(le - ls);
                    else if (v.sample_pos >= (double)n) v.env.state = EnvState::OFF;
                }
            }
        }
        // Unison synthesis
        else if (tp.unison_voices > 1) {
            float norm = 1.0f / std::sqrt((float)tp.unison_voices);
            if (tp.osc2_mix > 0.0f) norm /= 1.0f + 0.5f * tp.osc2_mix;
            for (int u = 0; u < tp.unison_voices && u < 16; u++) {
                float ratio = (tp.unison_voices == 1) ? 0 :
                    ((float)u / (tp.unison_voices - 1) - 0.5f);
                float det = 1.0f + ratio * tp.unison_detune * 0.1f;
                float pan_u = 0.5f + ratio * tp.unison_spread;
                float f = freq * det / SAMPLE_RATE;
                v.unison_phases[u] += f;
                float s = osc(tp, tp.waveform, v.unison_phases[u] + fm_mod, f);
                if (tp.osc2_mix > 0.0f) {
                    float f2 = f * tp.osc2_ratio;
                    v.osc2_phases[u] += f2;
                    s += tp.osc2_mix * osc(tp, tp.osc2_wave, v.osc2_phases[u] + fm_mod, f2);
                }
                sample_l += s * (1.0f - pan_u) * norm;
                sample_r += s * pan_u * norm;
            }
        }
        // Normal mono synthesis
        else {
            float f = freq / SAMPLE_RATE;
            v.phase += f;
            float s = osc(tp, tp.waveform, v.phase + fm_mod, f);
            if (tp.osc2_mix > 0.0f) {
                float f2 = f * tp.osc2_ratio;
                v.osc2_phase += f2;
                s += tp.osc2_mix * osc(tp, tp.osc2_wave, v.osc2_phase + fm_mod, f2);
                s /= 1.0f + 0.5f * tp.osc2_mix;
            }
            sample_l = s;
            sample_r = s;
        }

        if (v.sing.on) jdsing::process(v.sing, sample_l, sample_r);
        if (v.voc.on && tp.voc_live && tp.voc_bank)
            jdvoc::carry(v.voc, *tp.voc_bank, live_voc[v.track].e, tp.voc_noise, tp.voc_mix, voc_seed,
                         sample_l, sample_r);
        else if (v.voc.on && tp.voc_mod && tp.voc_bank)
            jdvoc::process(v.voc, *tp.voc_bank, *tp.voc_mod, tp.voc_loop, tp.voc_noise, tp.voc_mix,
                           voc_seed, sample_l, sample_r);

        // Formants: breath noise, then three band-passes on the vowel
        if (tp.formant_mix > 0.0f) {
            formant_coeffs(tp);
            float in[2] = {sample_l, sample_r};
            if (tp.formant_breath > 0.0f) {
                float n = ((float)rand() / RAND_MAX) * 2.0f - 1.0f;
                in[0] += n * tp.formant_breath;
                in[1] += n * tp.formant_breath;
            }
            float wet[2] = {0.0f, 0.0f};
            for (int i = 0; i < 3; i++) {
                float g = tp.fmt_g[i], k = tp.fmt_k[i];
                float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
                for (int c = 0; c < 2; c++) {
                    float& ic1 = v.fmt_s[c][i][0];
                    float& ic2 = v.fmt_s[c][i][1];
                    float v3 = in[c] - ic2;
                    float v1 = a1 * ic1 + a2 * v3;
                    float v2 = ic2 + a2 * ic1 + a3 * v3;
                    ic1 = 2.0f * v1 - ic1;
                    ic2 = 2.0f * v2 - ic2;
                    wet[c] += k * v1 * tp.fmt_amp[i];
                }
            }
            float m = std::clamp(tp.formant_mix, 0.0f, 1.0f);
            sample_l = sample_l * (1.0f - m) + wet[0] * m * FORMANT_MAKEUP;
            sample_r = sample_r * (1.0f - m) + wet[1] * m * FORMANT_MAKEUP;
        }

        // Sidechain ducking
        if (tp.sidechain_source >= 0 && tp.sidechain_source < NUM_TRACKS) {
            float duck = 1.0f - track_envelopes[tp.sidechain_source] * tp.sidechain_amount;
            sample_l *= duck; sample_r *= duck;
        }

        // Filter, its cutoff opened by the filter envelope
        float fe = 0.0f;
        if (tp.fenv_amount != 0.0f) {
            if (v.env.state == EnvState::RELEASE &&
                v.fenv.state != EnvState::RELEASE && v.fenv.state != EnvState::OFF)
                v.fenv.gate_off();
            fe = v.fenv.process(dt);
        }
        if (tp.filter_mode != 0 || tp.filter_cutoff < 19999.0f || tp.fenv_amount != 0.0f) {
            float fc = tp.filter_cutoff * tp.wheel_cutoff * v.vel_cutoff;
            if (fe != 0.0f) fc *= std::exp2(tp.fenv_amount * fe);
            fc = std::clamp(fc, 10.0f, 0.45f * SAMPLE_RATE);
            if (tp.filter_mode == 0) {
                float rc = 1.0f / (2.0f * (float)M_PI * fc);
                float alpha = dt / (rc + dt);
                v.filter_l += alpha * (sample_l - v.filter_l); sample_l = v.filter_l;
                v.filter_r += alpha * (sample_r - v.filter_r); sample_r = v.filter_r;
            } else {
                // Topology-preserving state-variable filter (Simper)
                float g = std::tan((float)M_PI * fc / SAMPLE_RATE);
                float k = 2.0f - 1.97f * std::clamp(tp.filter_res, 0.0f, 1.0f);
                float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
                auto svf = [&](float x, float& ic1, float& ic2) {
                    float v3 = x - ic2;
                    float v1 = a1 * ic1 + a2 * v3;
                    float v2 = ic2 + a2 * ic1 + a3 * v3;
                    ic1 = 2.0f * v1 - ic1;
                    ic2 = 2.0f * v2 - ic2;
                    if (tp.filter_mode == 2) return x - k * v1 - v2;
                    if (tp.filter_mode == 3) return v1;
                    return v2;
                };
                sample_l = svf(sample_l, v.svf_l1, v.svf_l2);
                sample_r = svf(sample_r, v.svf_r1, v.svf_r2);
            }
        }

        // Ring modulator
        if (tp.ring_freq > 0 && tp.ring_mix > 0) {
            float carrier = std::sin(v.ring_phase * 2.0f * (float)M_PI);
            v.ring_phase += tp.ring_freq * dt;
            float wet_l = sample_l * carrier, wet_r = sample_r * carrier;
            sample_l = sample_l * (1.0f - tp.ring_mix) + wet_l * tp.ring_mix;
            sample_r = sample_r * (1.0f - tp.ring_mix) + wet_r * tp.ring_mix;
        }

        // Bitcrusher
        if (tp.crush_bits < 15.9f) {
            float steps = std::pow(2.0f, tp.crush_bits);
            v.crush_counter += tp.crush_rate;
            if (v.crush_counter >= 1.0f) {
                v.crush_counter -= 1.0f;
                v.crush_hold_l = std::floor(sample_l * steps) / steps;
                v.crush_hold_r = std::floor(sample_r * steps) / steps;
            }
            sample_l = v.crush_hold_l; sample_r = v.crush_hold_r;
        }

        // 3-band EQ
        if (tp.eq_low != 1.0f || tp.eq_mid != 1.0f || tp.eq_high != 1.0f) {
            auto eq_band = [&](float in, float& lo_state, float& hi_state) {
                float a_lo = dt / (1.0f / (2.0f * (float)M_PI * 250.0f) + dt);
                float a_hi = dt / (1.0f / (2.0f * (float)M_PI * 3000.0f) + dt);
                lo_state += a_lo * (in - lo_state);
                hi_state += a_hi * (in - hi_state);
                float lo = lo_state, hi = in - hi_state, mid = in - lo - hi;
                return lo * tp.eq_low + mid * tp.eq_mid + hi * tp.eq_high;
            };
            sample_l = eq_band(sample_l, v.eq_lo_l, v.eq_hi_l);
            sample_r = eq_band(sample_r, v.eq_lo_r, v.eq_hi_r);
        }

        // Envelope
        float env = v.env.process(dt);

        float pan = v.pan >= 0.0f ? v.pan : tp.pan;
        out_l = sample_l * env * tp.gain * v.gain * (1.0f - pan) * 2.0f;
        out_r = sample_r * env * tp.gain * v.gain * pan * 2.0f;
    }

    // Scale degree to frequency
    float degree_to_freq(int track, int degree) {
        auto& tp = tracks[track];
        int n = (int)tp.scale_intervals.size();
        if (n == 0) return 440.0f;
        int oct = (degree >= 0) ? degree / n : (degree - n + 1) / n;
        int idx = ((degree % n) + n) % n;
        int midi = tp.scale_root_midi + oct * 12 + tp.scale_intervals[idx];
        return midi_to_freq(midi);
    }

    // ── Sequencer pattern parser ────────────────────────────────

    // Tokenize: split by spaces at bracket depth 0, keep brackets in tokens
    void parse_pattern(const std::string& pattern, std::vector<SeqEvent>& events,
                       double start, double duration) {
        std::vector<std::string> tokens;
        std::string current;
        int depth = 0;
        for (char c : pattern) {
            if (c == '[') depth++;
            if (c == ']') depth--;
            if (c == ' ' && depth == 0) {
                if (!current.empty()) tokens.push_back(current);
                current.clear();
            } else {
                current += c;
            }
        }
        if (!current.empty()) tokens.push_back(current);
        if (tokens.empty()) return;

        double step_dur = duration / tokens.size();
        for (size_t i = 0; i < tokens.size(); i++) {
            double s = start + i * step_dur;
            std::string tok = tokens[i];

            // Trim whitespace
            while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
            while (!tok.empty() && tok.back() == ' ') tok.pop_back();
            if (tok.empty()) continue;

            // Rest
            if (tok == "~" || tok == ".") continue;

            // Check for repeat *N at top-level depth
            int repeats = 1;
            size_t star_pos = std::string::npos;
            { int d = 0;
              for (size_t k = 0; k < tok.size(); k++) {
                  if (tok[k] == '[') d++;
                  else if (tok[k] == ']') d--;
                  else if (tok[k] == '*' && d == 0) star_pos = k;
              }
            }
            if (star_pos != std::string::npos && star_pos < tok.size() - 1) {
                try { repeats = std::stoi(tok.substr(star_pos + 1)); } catch (...) {}
                tok = tok.substr(0, star_pos);
                if (repeats < 1) repeats = 1;
            }

            double sub_dur = step_dur / repeats;
            for (int r = 0; r < repeats; r++) {
                double sub_start = s + r * sub_dur;

                // Subdivision: [...]
                if (tok.front() == '[' && tok.back() == ']') {
                    parse_pattern(tok.substr(1, tok.size() - 2), events, sub_start, sub_dur);
                }
                // Probability: note?0.5
                else if (tok.find('?') != std::string::npos) {
                    size_t q = tok.find('?');
                    float prob = 0.5f;
                    try { prob = std::stof(tok.substr(q + 1)); } catch (...) {}
                    SeqEvent ev; ev.start_phase = sub_start; ev.duration = sub_dur * 0.8f;
                    ev.note = tok.substr(0, q); ev.probability = prob;
                    events.push_back(ev);
                }
                // Chord: c3,e3,g3
                else if (tok.find(',') != std::string::npos) {
                    size_t pos = 0;
                    while (pos < tok.size()) {
                        size_t comma = tok.find(',', pos);
                        std::string n = (comma == std::string::npos) ? tok.substr(pos) : tok.substr(pos, comma - pos);
                        SeqEvent ev; ev.start_phase = sub_start; ev.duration = sub_dur * 0.8f; ev.note = n;
                        events.push_back(ev);
                        pos = (comma == std::string::npos) ? tok.size() : comma + 1;
                    }
                }
                // Single note
                else {
                    SeqEvent ev; ev.start_phase = sub_start; ev.duration = sub_dur * 0.8f; ev.note = tok;
                    events.push_back(ev);
                }
            }
        }
    }

    int count_steps(const std::string& pat) {
        int count = 0, depth = 0;
        bool in_token = false;
        for (char c : pat) {
            if (c == '[') depth++;
            if (c == ']') depth--;
            if (depth == 0 && c != ' ') { if (!in_token) { count++; in_token = true; } }
            else if (depth == 0 && c == ' ') in_token = false;
        }
        return count > 0 ? count : 1;
    }

    // Parse "< pattern1 , pattern2 >" into multiple tracks
    void parse_note_pattern(const std::string& full_pattern, int track_offset, bool loop) {
        // Clean up
        std::string clean;
        for (char c : full_pattern) {
            if (c == '\n' || c == '\r') clean += ' '; else clean += c;
        }
        // Trim
        size_t s0 = clean.find_first_not_of(" ");
        size_t s1 = clean.find_last_not_of(" ");
        if (s0 != std::string::npos) clean = clean.substr(s0, s1 - s0 + 1);

        // Remove < > if present
        if (!clean.empty() && clean.front() == '<' && clean.back() == '>') {
            clean = clean.substr(1, clean.size() - 2);
        }

        // Split by comma at depth 0
        std::vector<std::string> parts;
        std::string cur;
        int depth = 0;
        for (char c : clean) {
            if (c == '[') depth++;
            if (c == ']') depth--;
            if (c == ',' && depth == 0) { parts.push_back(cur); cur.clear(); }
            else cur += c;
        }
        parts.push_back(cur);

        // Parse each part into its track
        for (int i = 0; i < (int)parts.size(); i++) {
            int t = i + track_offset;
            if (t >= NUM_TRACKS) break;
            auto& layer = seq_layers[t];
            // Release any currently playing voice on this track
            if (layer.active_voice_idx >= 0 && layer.active_voice_idx < MAX_VOICES)
                voices[layer.active_voice_idx].env.gate_off();
            layer.events.clear();
            layer.pat.reset(); layer.pending.reset(); layer.has_pending = false;
            layer.active_voice_idx = -1;
            layer.remaining = 0;
            layer.use_voice = true;
            layer.is_linear = true;
            layer.looping = loop;

            int steps = count_steps(parts[i]);
            layer.total_length = (double)steps;
            parse_pattern(parts[i], layer.events, 0.0, layer.total_length);
            layer.linear_cursor = 0.0; // start from the beginning
        }
    }

    // Envelopes for a voice that starts a note on track `tp`
    static void start_envelopes(Voice& v, const TrackParams& tp) {
        v.voc.on = tp.voc_mod != nullptr || tp.voc_live;
        v.env = Envelope{tp.attack, tp.decay, tp.sustain, tp.release};
        v.env.gate_on();
        v.fenv = Envelope{tp.fenv_attack, tp.fenv_decay, tp.fenv_sustain, tp.fenv_release};
        v.fenv.gate_on();
    }

    // Starts the voice for one sequencer event, `offset` cycles into the buffer.
    static void trigger_event(SoundSystem* sys, int t, const SeqEvent& ev,
                              double offset, double phase_inc) {
        if (ev.probability < 1.0f && ((float)rand() / RAND_MAX) > ev.probability)
            return;
        auto& tp = sys->tracks[t];
        if (!tp.kit.empty()) {
            std::string name = ev.note;
            int variant = 0;
            size_t colon = name.find(':');
            if (colon != std::string::npos) {
                variant = std::atoi(name.c_str() + colon + 1);
                name.resize(colon);
            }
            std::transform(name.begin(), name.end(), name.begin(), ::tolower);
            auto it = tp.kit.find(name);
            if (it == tp.kit.end() || it->second.ids.empty()) return;
            const auto& ids = it->second.ids;
            int n = (int)ids.size();
            int vi = sys->allocate_voice(t);
            if (vi < 0) { sys->dbg_alloc_fail++; return; }
            sys->dbg_triggers++;
            auto& v = sys->voices[vi];
            v.frequency = tp.sample_base_freq;
            start_envelopes(v, tp);
            v.sample_id = ids[((variant % n) + n) % n];
            v.sample_gain = it->second.gain;
            v.sample_loop = false;
            v.seq_controlled = true;
            v.pan = ev.pan;
            v.gain = ev.gain;
            v.delay_frames = (int64_t)(offset / phase_inc) + (int64_t)(tp.nudge * SAMPLE_RATE);
            v.gate_frames = ev.legato >= 0.0f ? (int64_t)(ev.duration / phase_inc) : -1;
            v.choke = it->second.choke;
            v.choke_pending = v.choke > 0;
            return;
        }
        float freq = 0;
        std::string note = ev.note;
        bool slide = !note.empty() && note.back() == '^';
        if (slide) note.pop_back();
        int midi = note_name_to_midi(note);
        if (midi >= 0) {
            freq = midi_to_freq(midi);
        } else {
            try { int deg = std::stoi(note); freq = sys->degree_to_freq(t, deg); }
            catch (...) { try { freq = std::stof(note); } catch (...) { return; } }
        }
        int vi = sys->allocate_voice(t);
        if (vi < 0) { sys->dbg_alloc_fail++; return; }
        sys->dbg_triggers++;
        auto& v = sys->voices[vi];
        v.frequency = freq;
        v.phase = 0.0f;
        if (tp.glide_time > 0.0f && tp.last_freq > 0.0f && (slide || !tp.glide_marked)) {
            v.glide_left = std::max<int64_t>(1, (int64_t)(tp.glide_time * SAMPLE_RATE));
            v.glide_cur = tp.last_freq;
            v.glide_ratio = std::pow(freq / tp.last_freq, 1.0f / (float)v.glide_left);
        }
        tp.last_freq = freq;
        start_envelopes(v, tp);
        v.seq_controlled = true;
        v.pan = ev.pan;
        v.gain = ev.gain;
        v.delay_frames = (int64_t)(offset / phase_inc) + (int64_t)(tp.nudge * SAMPLE_RATE);
        v.gate_frames = (int64_t)(ev.duration / phase_inc);
        if (tp.waveform == Waveform::SAMPLE) {
            v.sample_id = tp.sample_id;
            v.sample_loop = tp.sample_loop;
            v.sample_pos = 0;
        }
        if (tp.sing) {
            static const jdsing::Syllable hum = jdsing::parse_syllable("oo");
            const jdsing::Syllable& syl = tp.lyric_at < tp.lyric.size() ? tp.lyric[tp.lyric_at++] : hum;
            jdsing::start(v.sing, syl, v.gate_frames);
            tp.sung_count++;
            tp.sung_voice = vi;
        }
        sys->seq_layers[t].active_voice_idx = vi;
    }

    // Moves every modulated track parameter to its value at cycle time `now`.
    void apply_mods(double now) {
        for (int t = 0; t < NUM_TRACKS; t++) {
            auto& tp = tracks[t];
            for (int m = 0; m < MP_COUNT; m++) {
                auto& ms = tp.mods[m];
                if (ms.shape == ModShape::NONE) continue;
                double x = now / std::max(ms.cycles, 0.0001f) + ms.offset;
                float val = ms.lo + (ms.hi - ms.lo) * mod_signal(ms.shape, x);
                float* dst = mod_target(tp, m);
                if (!dst) continue;
                if (m == MP_CRUSH) val = std::clamp(val, 1.0f, 16.0f);
                *dst = val;
            }
        }
    }

    // Linear up to the knee, then bends smoothly towards full scale
    static float soft_clip(float x) {
        const float knee = 0.8f;
        float a = std::abs(x);
        if (a <= knee) return x;
        float y = knee + (1.0f - knee) * std::tanh((a - knee) / (1.0f - knee));
        return x < 0 ? -y : y;
    }

    // ── Audio callback ──────────────────────────────────────────

    // SDL-free render: fill `buffer` with num_frames interleaved stereo samples.
    // Works in short blocks, so a long render schedules no more notes at once
    // than the audio device would.
    static void render_frames(SoundSystem* sys, float* buffer, int num_frames) {
        const int block = 256;
        int done = 0;
        sys->set_anchor();
        sys->drain_midi(num_frames);
        while (done < num_frames) {
            int n = std::min(block, num_frames - done);
            // A block ends on the last frame before a queued command is due,
            // so a pattern it starts still sees the downbeat of its cycle
            if (!sys->sched.empty() && !sys->sched_hold) {
                double cps = sys->bpm / 60.0 / 4.0;
                double at = sys->next_sched_at();
                double k = std::floor((at - sys->seq_time) * SAMPLE_RATE / cps + 1e-9);
                if (k <= 0) {
                    sys->run_sched(std::max(at, sys->seq_time));
                    continue;
                }
                if (k < n) n = (int)k;
            }
            render_block(sys, buffer + done * 2, n);
            done += n;
        }
        if (sys->rec_file) sys->record(buffer, num_frames);
    }

    static void render_block(SoundSystem* sys, float* buffer, int num_frames) {
        double dt = 1.0 / SAMPLE_RATE;

        // Sequencer clock, in cycles
        double cps = sys->bpm / 60.0 / 4.0; // cycles per second
        double phase_inc = dt * cps;
        double buffer_dur = num_frames * phase_inc;
        if (sys->bpm != sys->seq_bpm) {
            sys->seq_base = sys->seq_time;
            sys->seq_frames = 0;
            sys->seq_bpm = sys->bpm;
        }
        double t0 = sys->seq_base + (double)sys->seq_frames * cps / SAMPLE_RATE;
        double t1 = sys->seq_base + (double)(sys->seq_frames + num_frames) * cps / SAMPLE_RATE;
        sys->run_arps(t0, t1, phase_inc, cps);

        for (int t = 0; t < NUM_TRACKS; t++) {
            auto& layer = sys->seq_layers[t];

            if (!layer.is_linear) {
                if (!layer.pat && !layer.has_pending) continue;
                for (int64_t c = (int64_t)std::floor(t0); (double)c < t1; c++) {
                    if (layer.built_cycle != c) {
                        if (layer.has_pending) {
                            layer.pat = layer.pending;
                            layer.pending.reset();
                            layer.has_pending = false;
                        }
                        layer.events.clear();
                        for (auto& e : jdpat::query_cycle(layer.pat, c)) {
                            SeqEvent ev;
                            ev.start_phase = e.start;
                            ev.duration = e.dur * (e.legato >= 0.0f ? e.legato : 0.8);
                            ev.note = e.note;
                            ev.probability = e.prob;
                            ev.pan = e.pan;
                            ev.gain = e.gain;
                            ev.legato = e.legato;
                            layer.events.push_back(ev);
                        }
                        layer.built_cycle = c;
                    }
                    double ws = std::max(t0, (double)c) - (double)c;
                    double we = std::min(t1, (double)c + 1.0) - (double)c;
                    for (auto& ev : layer.events)
                        if (ev.start_phase >= ws && ev.start_phase < we)
                            trigger_event(sys, t, ev, (double)c + ev.start_phase - t0, phase_inc);
                }
                continue;
            }

            if (layer.events.empty()) continue;
            double start_window = layer.linear_cursor;
            double end_window = start_window + buffer_dur;
            bool layer_wrapped = false;
            layer.linear_cursor += buffer_dur;

            if (end_window >= layer.total_length) {
                if (layer.looping) {
                    layer.linear_cursor -= layer.total_length;
                    layer_wrapped = true;
                } else if (start_window >= layer.total_length) {
                    layer.events.clear();
                    continue;
                }
            }

            for (auto& ev : layer.events) {
                double offset = -1.0;
                if (ev.start_phase >= start_window && ev.start_phase < end_window)
                    offset = ev.start_phase - start_window;
                else if (layer_wrapped && ev.start_phase >= 0.0 &&
                         ev.start_phase <= end_window - layer.total_length)
                    offset = ev.start_phase + layer.total_length - start_window;
                if (offset < 0.0 || ev.triggered) continue;
                ev.triggered = true;
                trigger_event(sys, t, ev, offset, phase_inc);
            }
            if (layer_wrapped)
                for (auto& ev : layer.events) ev.triggered = false;
        }

        sys->seq_time = t1;
        sys->seq_frames += num_frames;

        float live_x[256];
        live_input_pull(live_x, std::min(num_frames, 256));
        bool live_any = false;
        for (int t = 0; t < NUM_TRACKS; t++)
            live_any = live_any || (sys->tracks[t].voc_live && sys->tracks[t].voc_bank);

        // Per-sample generation
        for (int f = 0; f < num_frames; f++) {
            float mix_l = 0, mix_r = 0;
            if (live_any)
                for (int t = 0; t < NUM_TRACKS; t++) {
                    auto& ltp = sys->tracks[t];
                    if (ltp.voc_live && ltp.voc_bank)
                        jdvoc::analyze(live_x[f], *ltp.voc_bank, sys->live_voc[t].m, sys->live_voc[t].e);
                }
            float rev_l[NUM_ORBITS] = {}, rev_r[NUM_ORBITS] = {};
            float del_l[NUM_ORBITS] = {}, del_r[NUM_ORBITS] = {};
            int active = 0;

            // Reset track envelopes
            float t_env[NUM_TRACKS] = {};
            // Voices of tracks with an insert, summed before it
            float ins_l[NUM_TRACKS] = {}, ins_r[NUM_TRACKS] = {};

            // Synth voices
            if ((f & 31) == 0) {
                sys->apply_mods(t0 + f * phase_inc);
                if (!sys->ccmaps.empty()) sys->apply_ccmaps(32);
                sys->apply_matrix(32);
            }
            for (int i = 0; i < MAX_VOICES; i++) {
                auto& v = sys->voices[i];
                if (v.env.state == EnvState::OFF || v.track < 0) continue;
                if (v.delay_frames > 0) { v.delay_frames--; continue; }
                if (v.choke_pending) { v.choke_pending = false; sys->choke(i); }
                if (v.seq_controlled && v.gate_frames >= 0 && v.gate_frames-- == 0) {
                    v.env.gate_off();
                    v.seq_controlled = false;
                }
                float vl, vr;
                sys->generate_voice(v, vl, vr);
                auto& tp = sys->tracks[v.track];
                float e = std::max(std::abs(vl), std::abs(vr));
                if (e > t_env[v.track]) t_env[v.track] = e;
                active++;
                if (sys->muted[v.track]) { vl = 0.0f; vr = 0.0f; }
                if (tp.has_insert()) {
                    ins_l[v.track] += vl; ins_r[v.track] += vr;
                    continue;
                }
                mix_l += vl; mix_r += vr;
                int o = tp.orbit;
                rev_l[o] += vl * tp.reverb_send; rev_r[o] += vr * tp.reverb_send;
                del_l[o] += vl * tp.delay_send; del_r[o] += vr * tp.delay_send;
            }

            // every frame, so a chorus keeps its own clock and its tail
            // runs out while the track is silent
            {
                for (int t = 0; t < NUM_TRACKS; t++) {
                    auto& tp = sys->tracks[t];
                    if (!tp.has_insert()) continue;
                    float l = ins_l[t], r = ins_r[t];
                    sys->run_insert(tp, l, r);
                    mix_l += l; mix_r += r;
                    int o = tp.orbit;
                    rev_l[o] += l * tp.reverb_send; rev_r[o] += r * tp.reverb_send;
                    del_l[o] += l * tp.delay_send; del_r[o] += r * tp.delay_send;
                }
            }

            // SFX channels
            for (auto& ch : sys->sfx_channels) {
                if (!ch.active || ch.sample_id < 0) continue;
                auto sit = sys->samples.find(ch.sample_id);
                if (sit == sys->samples.end()) { ch.active = false; continue; }
                auto& chunk = sit->second;
                if (ch.position + 1 < chunk.data.size()) {
                    mix_l += chunk.data[ch.position];
                    mix_r += chunk.data[ch.position + 1];
                    ch.position += 2;
                    active++;
                } else {
                    if (ch.looping) ch.position = 0;
                    else ch.active = false;
                }
            }

            if (sys->master_fixed) {
                float h = sys->master_headroom;
                mix_l *= h; mix_r *= h;
                for (int o = 0; o < NUM_ORBITS; o++) {
                    rev_l[o] *= h; rev_r[o] *= h;
                    del_l[o] *= h; del_r[o] *= h;
                }
            } else if (active > 1) {
                float norm = 1.0f / std::sqrt((float)active);
                mix_l *= norm; mix_r *= norm;
            }

            // Store track envelopes for sidechain
            for (int t = 0; t < NUM_TRACKS; t++) {
                sys->track_envelopes[t] = t_env[t];
                if (t_env[t] > sys->track_peak[t]) sys->track_peak[t] = t_env[t];
            }

            for (int o = 0; o < NUM_ORBITS; o++)
                sys->buses[o].run_delay(del_l[o], del_r[o], mix_l, mix_r);

            // Distortion
            if (sys->distortion_amount > 0) {
                float d = 1.0f + sys->distortion_amount;
                mix_l = std::tanh(mix_l * d); mix_r = std::tanh(mix_r * d);
            }

            for (int o = 0; o < NUM_ORBITS; o++)
                sys->buses[o].run_reverb(rev_l[o], rev_r[o], mix_l, mix_r);

            // Compressor
            if (sys->compressor_active) {
                sys->compressor.process(mix_l, mix_r);
            }

            if (sys->limiter_active) {
                sys->limiter.process(mix_l, mix_r);
                buffer[f * 2] = mix_l;
                buffer[f * 2 + 1] = mix_r;
            } else {
                buffer[f * 2] = soft_clip(mix_l);
                buffer[f * 2 + 1] = soft_clip(mix_r);
            }
            sys->meter.add(buffer[f * 2], buffer[f * 2 + 1]);
            if (!sys->wave_buffer.empty()) {
                float rs = 0, ds = 0;
                for (int o = 0; o < NUM_ORBITS; o++) {
                    rs += rev_l[o] + rev_r[o];
                    ds += del_l[o] + del_r[o];
                }
                size_t w = sys->wave_pos;
                sys->wave_buffer[w] = 0.5f * (buffer[f * 2] + buffer[f * 2 + 1]);
                sys->reverb_bus_wave[w] = 0.5f * rs;
                sys->delay_bus_wave[w] = 0.5f * ds;
                sys->wave_pos = (w + 1) % sys->wave_buffer.size();
            }
        }
    }

#ifdef GFX
    // SDL callback: render into a temp buffer, hand it to the device stream.
    static void audio_callback(void* userdata, SDL_AudioStream* stream, int additional_len, int total_len) {
        (void)total_len;
        auto* sys = (SoundSystem*)userdata;
        int num_floats = additional_len / sizeof(float);
        std::vector<float> buffer(num_floats, 0.0f);
        int queued = SDL_GetAudioStreamQueued(stream);
        int64_t frames_ahead = (int64_t)(queued > 0 ? queued / (int)(2 * sizeof(float)) : 0) + sys->device_frames;
        sys->out_latency_ns = frames_ahead * 1000000000LL / SAMPLE_RATE;
        render_frames(sys, buffer.data(), num_floats / 2);
        SDL_PutAudioStreamData(stream, buffer.data(), additional_len);
    }
#endif
} g_sound;

#ifdef GFX
static std::recursive_mutex g_pull_mtx;
static void snd_lock() {
    if (g_sound.stream) SDL_LockAudioStream(g_sound.stream);
    else g_pull_mtx.lock();
}
static void snd_unlock() {
    if (g_sound.stream) SDL_UnlockAudioStream(g_sound.stream);
    else g_pull_mtx.unlock();
}
#endif

// ── Helpers ─────────────────────────────────────────────────────

static void ensure_sound(const char* fn) {
    if (!g_sound.initialized)
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": call SOUND.INIT first");
}

// ── Public API ──────────────────────────────────────────────────

void sound_shutdown() {
    g_sound.stop_recording();
#ifdef GFX
    if (g_sound.stream) {
        SDL_DestroyAudioStream(g_sound.stream);
        g_sound.stream = nullptr;
    }
    if (g_sound.pcm_stream) {
        SDL_DestroyAudioStream(g_sound.pcm_stream);
        g_sound.pcm_stream = nullptr;
    }
#endif
    g_anchor_valid.store(false, std::memory_order_release);
    g_sound.initialized = false;
    g_sound.device_mode = false;
}

// Pull-mode render entry point: fill `out` with num_frames interleaved
// stereo samples from the live sequencer. Used by embed hosts (Godot) that
// drive their own audio device. Returns frames produced.
int sound_render(float* out, int num_frames) {
    if (!g_sound.initialized || num_frames <= 0) return 0;
    SND_LOCK();
    SoundSystem::render_frames(&g_sound, out, num_frames);
    SND_UNLOCK();
    return num_frames;
}

bool sound_attach_output(bool on, int64_t out_latency_ns) {
#ifdef GFX
    if (g_sound.stream) return false;
#endif
    SND_LOCK();
    g_sound.device_mode = on;
    g_sound.out_latency_ns = on ? out_latency_ns : 0;
    g_sound.last_render_ns = 0;
    SND_UNLOCK();
    return true;
}

// One raw MIDI message for the synth; called from MIDI port threads.
void sound_midi_push(const unsigned char* msg, size_t len) {
    g_sound.push_midi(msg, len);
}

bool sound_clock_anchor(double* cycle, int64_t* t_ns, double* cps) {
    for (int tries = 0; tries < 100; tries++) {
        if (!g_anchor_valid.load(std::memory_order_acquire)) return false;
        uint32_t s1 = g_anchor_seq.load(std::memory_order_acquire);
        if (s1 & 1u) continue;
        double c = g_anchor_cycle.load(std::memory_order_relaxed);
        int64_t t = g_anchor_ns.load(std::memory_order_relaxed);
        double r = g_anchor_cps.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_anchor_seq.load(std::memory_order_relaxed) != s1) continue;
        *cycle = c;
        *t_ns = t;
        *cps = r;
        return true;
    }
    return false;
}

// ── Built-in drum kit, synthesized (SOUND.KIT track, "SYNTH") ──

namespace synthkit {

struct Rng {
    uint32_t s;
    float next() { s = s * 1664525u + 1013904223u; return (float)(s >> 8) / 8388608.0f - 1.0f; }
};

static std::vector<float> buf(float sec) { return std::vector<float>((size_t)(sec * SAMPLE_RATE), 0.0f); }
static float t_of(size_t i) { return (float)i / SAMPLE_RATE; }
static float decay(float t, float tau) { return std::exp(-t / tau); }

// State-variable filter over a buffer: mode 0 LP, 1 HP, 2 BP
static void svf(std::vector<float>& x, float fc, float q, int mode) {
    float g = std::tan((float)M_PI * fc / SAMPLE_RATE), k = 1.0f / q;
    float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    float ic1 = 0, ic2 = 0;
    for (auto& s : x) {
        float v3 = s - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
        s = mode == 0 ? v2 : mode == 1 ? s - k * v1 - v2 : v1;
    }
}

static std::vector<float> noise(float len, uint32_t seed) {
    auto x = buf(len);
    Rng r{seed};
    for (auto& s : x) s = r.next();
    return x;
}

// Sine falling from f0 to f1 with time constant `sweep`, plus a noise click
static std::vector<float> tone_drum(float f0, float f1, float sweep, float tau, float len, float click) {
    auto x = buf(len);
    Rng r{7};
    float ph = 0;
    for (size_t i = 0; i < x.size(); i++) {
        float t = t_of(i);
        ph += (f1 + (f0 - f1) * decay(t, sweep)) / SAMPLE_RATE;
        x[i] = std::sin(2.0f * (float)M_PI * ph) * decay(t, tau);
        if (i < 100) x[i] += click * r.next() * (1.0f - i / 100.0f);
    }
    return x;
}

// Six detuned square waves through a high-pass: the analog cymbal and hat source
static std::vector<float> metal(float len, float tau, float hp, uint32_t seed) {
    static const float fr[6] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};
    auto x = buf(len);
    auto n = noise(len, seed);
    for (size_t i = 0; i < x.size(); i++) {
        float t = t_of(i), s = 0;
        for (float f : fr) s += std::fmod(t * f, 1.0f) < 0.5f ? 1.0f : -1.0f;
        x[i] = s / 6.0f + 0.3f * n[i];
    }
    svf(x, hp, 0.7f, 1);
    svf(x, hp * 1.4f, 0.9f, 2);
    for (size_t i = 0; i < x.size(); i++) x[i] *= decay(t_of(i), tau);
    return x;
}

static void scale_peak(std::vector<float>& x, float peak) {
    float m = 0;
    for (float s : x) m = std::max(m, std::abs(s));
    if (m > 0) for (auto& s : x) s *= peak / m;
}

// The mono samples of one sound; empty for an unknown name
static std::vector<std::vector<float>> make(const std::string& name) {
    std::vector<std::vector<float>> out;
    if (name == "bd") {
        out.push_back(tone_drum(170, 52, 0.025f, 0.16f, 0.8f, 0.25f));
        out.push_back(tone_drum(120, 46, 0.05f, 0.55f, 1.6f, 0.12f));
    } else if (name == "sd") {
        auto x = buf(0.4f);
        auto n = noise(0.4f, 11);
        svf(n, 1800, 0.6f, 1);
        for (size_t i = 0; i < x.size(); i++) {
            float t = t_of(i);
            float body = std::sin(2.0f * (float)M_PI * 185 * t) + 0.6f * std::sin(2.0f * (float)M_PI * 330 * t);
            x[i] = 0.5f * body * decay(t, 0.05f) + 0.9f * n[i] * decay(t, 0.12f);
        }
        out.push_back(x);
    } else if (name == "hh") {
        out.push_back(metal(0.25f, 0.035f, 7500, 21));
    } else if (name == "oh") {
        out.push_back(metal(1.0f, 0.3f, 7500, 22));
    } else if (name == "cr") {
        auto x = metal(2.5f, 0.8f, 5000, 23);
        auto n = noise(2.5f, 24);
        svf(n, 6000, 0.7f, 1);
        for (size_t i = 0; i < x.size(); i++) x[i] += 0.5f * n[i] * decay(t_of(i), 0.9f);
        out.push_back(x);
    } else if (name == "cp") {
        auto x = noise(0.4f, 31);
        svf(x, 1200, 1.5f, 2);
        for (size_t i = 0; i < x.size(); i++) {
            float t = t_of(i), e = 0;
            for (int b = 0; b < 3; b++) {
                float tb = t - 0.011f * b;
                if (tb >= 0) e = std::max(e, decay(tb, 0.004f));
            }
            if (t >= 0.033f) e = std::max(e, decay(t - 0.033f, 0.11f));
            x[i] *= e;
        }
        out.push_back(x);
    } else if (name == "lt" || name == "mt" || name == "ht") {
        float f = name == "lt" ? 85.0f : name == "mt" ? 125.0f : 180.0f;
        out.push_back(tone_drum(f * 1.5f, f, 0.06f, 0.22f, 0.8f, 0.04f));
    } else if (name == "rim") {
        auto x = buf(0.08f);
        for (size_t i = 0; i < x.size(); i++) {
            float t = t_of(i);
            x[i] = std::sin(2.0f * (float)M_PI * 1700 * t) * decay(t, 0.008f)
                 + 0.6f * std::sin(2.0f * (float)M_PI * 480 * t) * decay(t, 0.012f);
        }
        out.push_back(x);
    } else if (name == "cb") {
        auto x = buf(0.6f);
        for (size_t i = 0; i < x.size(); i++) {
            float t = t_of(i);
            float s = (std::fmod(t * 540, 1.0f) < 0.5f ? 1.0f : -1.0f) + (std::fmod(t * 800, 1.0f) < 0.5f ? 1.0f : -1.0f);
            x[i] = s * (0.6f * decay(t, 0.015f) + 0.4f * decay(t, 0.25f));
        }
        svf(x, 800, 2.0f, 2);
        out.push_back(x);
    } else if (name == "cl") {
        auto x = buf(0.12f);
        for (size_t i = 0; i < x.size(); i++)
            x[i] = std::sin(2.0f * (float)M_PI * 2500 * t_of(i)) * decay(t_of(i), 0.02f);
        out.push_back(x);
    } else if (name == "sh") {
        auto x = noise(0.15f, 41);
        svf(x, 5000, 0.7f, 1);
        for (size_t i = 0; i < x.size(); i++) {
            float t = t_of(i);
            x[i] *= std::min(1.0f, t / 0.01f) * decay(t, 0.035f);
        }
        out.push_back(x);
    }
    for (auto& x : out) {
        size_t fade = std::min(x.size(), (size_t)(0.01f * SAMPLE_RATE));
        for (size_t i = 0; i < fade; i++) x[x.size() - 1 - i] *= (float)i / fade;
        scale_peak(x, 0.9f);
    }
    return out;
}

struct Entry { const char* name; float gain; int choke; };
static const Entry entries[] = {
    {"bd", 1.0f, 0}, {"sd", 0.9f, 0}, {"hh", 0.55f, 1}, {"oh", 0.5f, 1},
    {"cr", 0.45f, 0}, {"cp", 0.85f, 0}, {"lt", 0.9f, 0}, {"mt", 0.9f, 0},
    {"ht", 0.9f, 0}, {"rim", 0.7f, 0}, {"cb", 0.55f, 0}, {"cl", 0.6f, 0},
    {"sh", 0.4f, 0},
};

}  // namespace synthkit

// Reads a WAV file into an interleaved-stereo chunk at the engine rate.
static SoundChunk load_wav_file(const std::string& path, const std::string& who) {
#ifndef GFX
    // SDL-free WAV loader for headless/SOUND_DSP builds: parses canonical
    // RIFF/PCM (8/16/24/32-bit int, 32-bit float; mono or stereo) and
    // resamples to the engine rate, producing interleaved-stereo float.
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: cannot open " + path);
    fseek(f, 0, SEEK_END); long fsz = ftell(f); fseek(f, 0, SEEK_SET);
    if (fsz < 44) { fclose(f); throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: file too small: " + path); }
    std::vector<uint8_t> b((size_t)fsz);
    size_t got = fread(b.data(), 1, (size_t)fsz, f);
    fclose(f);
    if (got != (size_t)fsz) throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: short read: " + path);

    auto rd16 = [&](size_t o) -> uint16_t { return (uint16_t)(b[o] | (b[o + 1] << 8)); };
    auto rd32 = [&](size_t o) -> uint32_t {
        return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) | ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24);
    };
    if (memcmp(b.data(), "RIFF", 4) != 0 || memcmp(b.data() + 8, "WAVE", 4) != 0)
        throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: not a WAV: " + path);

    uint16_t fmt = 0, channels = 0, bits = 0;
    uint32_t srate = 0, dataOff = 0, dataLen = 0;
    size_t p = 12;
    while (p + 8 <= (size_t)fsz) {
        uint32_t csz = rd32(p + 4);
        if (memcmp(&b[p], "fmt ", 4) == 0 && p + 24 <= (size_t)fsz) {
            fmt = rd16(p + 8); channels = rd16(p + 10); srate = rd32(p + 12); bits = rd16(p + 22);
        } else if (memcmp(&b[p], "data", 4) == 0) {
            dataOff = (uint32_t)(p + 8); dataLen = csz;
        }
        if ((size_t)csz > (size_t)fsz - p - 8) break;
        p += 8 + (size_t)csz + (csz & 1); // chunks are word-aligned
    }
    if (dataOff == 0 || channels == 0 || bits == 0)
        throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: malformed WAV: " + path);
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32)
        throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: " + std::to_string(bits) + "-bit samples are not read: " + path);
    if (srate != 0 && (srate < 1000 || srate > 768000))
        throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: sample rate " + std::to_string(srate) + " outside 1000 to 768000: " + path);
    if ((size_t)dataOff + dataLen > (size_t)fsz) dataLen = (uint32_t)fsz - dataOff;

    size_t bytesPerSample = bits / 8;
    size_t frameStride = bytesPerSample * channels;
    size_t frameCount = frameStride ? (dataLen / frameStride) : 0;

    std::vector<float> srcL(frameCount), srcR(frameCount);
    for (size_t i = 0; i < frameCount; ++i) {
        for (int c = 0; c < channels; ++c) {
            size_t so = (size_t)dataOff + i * frameStride + (size_t)c * bytesPerSample;
            float s = 0.0f;
            if (fmt == 3 && bits == 32) { float v; memcpy(&v, &b[so], 4); s = v; }
            else if (bits == 16) { s = (int16_t)rd16(so) / 32768.0f; }
            else if (bits == 8)  { s = ((int)b[so] - 128) / 128.0f; }
            else if (bits == 24) { int32_t v = (int32_t)(b[so] | (b[so + 1] << 8) | (b[so + 2] << 16)); if (v & 0x800000) v |= ~0xFFFFFF; s = v / 8388608.0f; }
            else if (bits == 32) { s = (int32_t)rd32(so) / 2147483648.0f; }
            if (c == 0) srcL[i] = s;
            if (c == 1) srcR[i] = s;
        }
        if (channels == 1) srcR[i] = srcL[i];
    }

    SoundChunk chunk;
    if (srate == 0) srate = SAMPLE_RATE;
    if (srate == (uint32_t)SAMPLE_RATE) {
        chunk.data.resize(frameCount * 2);
        for (size_t i = 0; i < frameCount; ++i) { chunk.data[i * 2] = srcL[i]; chunk.data[i * 2 + 1] = srcR[i]; }
    } else {
        double ratio = (double)SAMPLE_RATE / (double)srate;
        size_t outFrames = (size_t)(frameCount * ratio);
        chunk.data.resize(outFrames * 2);
        for (size_t i = 0; i < outFrames; ++i) {
            double sp = i / ratio;
            size_t i0 = (size_t)sp; double fr = sp - i0;
            size_t i1 = (i0 + 1 < frameCount) ? i0 + 1 : i0;
            chunk.data[i * 2]     = (float)(srcL[i0] * (1.0 - fr) + srcL[i1] * fr);
            chunk.data[i * 2 + 1] = (float)(srcR[i0] * (1.0 - fr) + srcR[i1] * fr);
        }
    }

    return chunk;
#else

    SDL_AudioSpec spec;
    Uint8* buf; Uint32 len;
    if (!SDL_LoadWAV(path.c_str(), &spec, &buf, &len))
        throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: " + std::string(SDL_GetError()));
    if (spec.freq < 1000 || spec.freq > 768000) {
        SDL_free(buf);
        throw jdError(ErrCode::RUNTIME_ERROR, who + " failed: sample rate " + std::to_string(spec.freq) + " outside 1000 to 768000: " + path);
    }

    // Convert to target format
    SDL_AudioSpec target; target.freq = SAMPLE_RATE; target.format = SDL_AUDIO_F32; target.channels = 2;
    SDL_AudioStream* conv = SDL_CreateAudioStream(&spec, &target);
    SDL_PutAudioStreamData(conv, buf, len);
    SDL_FlushAudioStream(conv);
    SDL_free(buf);

    int avail = SDL_GetAudioStreamAvailable(conv);
    SoundChunk chunk;
    chunk.data.resize(avail / sizeof(float));
    SDL_GetAudioStreamData(conv, chunk.data.data(), avail);
    SDL_DestroyAudioStream(conv);

    return chunk;
#endif
}

// The fundamental of a mono recording by YIN (de Cheveigne and Kawahara):
// up to twelve windows from the loud part after the attack each give a
// period from the first dip of the cumulative mean normalized difference;
// the answer is their median, 0 when no window has a clear one. 40-2000 Hz.
static double yin_pitch(const std::vector<float>& x, double rate) {
    const int maxTau = (int)(rate / 40.0);
    const int minTau = std::max(2, (int)(rate / 2000.0));
    const int W = std::max(1024, 2 * maxTau);
    const int n = (int)x.size();
    if (n < W + maxTau + 1) return 0.0;
    // loudness per window, to skip silence and pick the sustained part
    int span = n - W - maxTau;
    int count = std::min(12, std::max(1, span / (W / 2) + 1));
    std::vector<int> starts;
    std::vector<double> rms;
    double loudest = 0.0;
    for (int k = 0; k < count; k++) {
        int s = count == 1 ? 0 : (int)((double)span * k / (count - 1));
        double e = 0.0;
        for (int i = 0; i < W; i++) e += (double)x[s + i] * x[s + i];
        e = std::sqrt(e / W);
        starts.push_back(s);
        rms.push_back(e);
        loudest = std::max(loudest, e);
    }
    if (loudest < 1e-4) return 0.0;
    std::vector<double> d(maxTau + 1), periods;
    for (int k = 0; k < count; k++) {
        if (rms[k] < 0.25 * loudest) continue;
        const float* p = x.data() + starts[k];
        d[0] = 1.0;
        double run = 0.0;
        for (int tau = 1; tau <= maxTau; tau++) {
            double s = 0.0;
            for (int i = 0; i < W; i++) {
                double diff = (double)p[i] - p[i + tau];
                s += diff * diff;
            }
            run += s;
            d[tau] = run > 0.0 ? s * tau / run : 1.0;
        }
        int pick = -1;
        for (int tau = minTau; tau < maxTau; tau++) {
            if (d[tau] < 0.15) {
                while (tau + 1 < maxTau && d[tau + 1] < d[tau]) tau++;
                pick = tau;
                break;
            }
        }
        if (pick < 0) continue;
        double t = pick;
        if (pick > 1 && pick < maxTau) {
            double a = d[pick - 1], b = d[pick], c = d[pick + 1];
            double den = a - 2.0 * b + c;
            if (den != 0.0) t += 0.5 * (a - c) / den;
        }
        periods.push_back(t);
    }
    if (periods.empty()) return 0.0;
    std::sort(periods.begin(), periods.end());
    return rate / periods[periods.size() / 2];
}


static int arp_mode(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    if (s == "off" || s.empty()) return SoundSystem::ARP_OFF;
    if (s == "up") return SoundSystem::ARP_UP;
    if (s == "down") return SoundSystem::ARP_DOWN;
    if (s == "updown") return SoundSystem::ARP_UPDOWN;
    if (s == "downup") return SoundSystem::ARP_DOWNUP;
    if (s == "random") return SoundSystem::ARP_RANDOM;
    if (s == "played") return SoundSystem::ARP_PLAYED;
    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: arp is off, up, down, updown, downup, random or played");
}

// Steps per cycle: a number, or a note value "1/16", "1/8T" (triplet)
static int arp_rate(const Value& v) {
    int r = 0;
    if (v.type == ValueType::STRING) {
        std::string s = v.to_string();
        bool triplet = !s.empty() && (s.back() == 'T' || s.back() == 't');
        if (triplet) s.pop_back();
        if (s.rfind("1/", 0) == 0) r = (s.size() > 2 && s.size() <= 4) ? std::atoi(s.c_str() + 2) : 0;
        if (triplet) r = r * 3 / 2;
    } else {
        r = (int)v.to_int();
    }
    if (r < 1 || r > 64)
        throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: arp_rate is 1-64 steps per cycle, or a note value like \"1/16\" or \"1/8T\"");
    return r;
}

// A chord: semitones above the key, a name, or thirds stacked on the scale
static void zone_chord(SoundSystem::MidiZone& z, const Value& v) {
    z.chord.clear();
    z.chord_thirds = 0;
    if (v.type == ValueType::ARRAY || v.type == ValueType::TENSOR) {
        if (v.type == ValueType::TENSOR) for (double d : v.as_tensor()->data) z.chord.push_back((int)d);
        else for (auto& e : v.as_array()->elements) z.chord.push_back((int)e.to_int());
        for (int iv : z.chord)
            if (iv < -48 || iv > 48) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: a chord interval is -48..48 semitones");
        if (z.chord.size() > 8) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: a chord has at most 8 notes");
        return;
    }
    std::string s = v.to_string();
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    static const std::unordered_map<std::string, std::vector<int>> named = {
        {"", {}}, {"off", {}}, {"maj", {0, 4, 7}}, {"min", {0, 3, 7}}, {"dim", {0, 3, 6}}, {"aug", {0, 4, 8}},
        {"sus2", {0, 2, 7}}, {"sus4", {0, 5, 7}}, {"7", {0, 4, 7, 10}}, {"maj7", {0, 4, 7, 11}},
        {"min7", {0, 3, 7, 10}}, {"power", {0, 7}}, {"oct", {0, 12}},
    };
    if (s == "triad") { z.chord_thirds = 3; return; }
    if (s == "seventh") { z.chord_thirds = 4; return; }
    if (s == "ninth") { z.chord_thirds = 5; return; }
    auto it = named.find(s);
    if (it == named.end())
        throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: chord is an array of semitones or maj, min, dim, aug, sus2, sus4, 7, maj7, min7, power, oct, triad, seventh, ninth");
    z.chord = it->second;
}

// The options map of SOUND.ZONE and SOUND.ZONESET, onto z
static void zone_options(SoundSystem::MidiZone& z, const Value& opts) {
    if (opts.type != ValueType::OBJECT) return;
    for (auto& kv : opts.as_object()->fields) {
        std::string k = kv.first;
        std::transform(k.begin(), k.end(), k.begin(), ::tolower);
        const Value& v = kv.second;
        if (k == "vel_lo") z.vel_lo = (int)v.to_int();
        else if (k == "vel_hi") z.vel_hi = (int)v.to_int();
        else if (k == "bend") z.bend = (float)v.to_double();
        else if (k == "sustain") z.sustain = v.to_bool();
        else if (k == "mono") z.mono = v.to_bool();
        else if (k == "legato") { z.legato = v.to_bool(); if (z.legato) z.mono = true; }
        else if (k == "vel_cutoff") z.vel_cutoff = (float)v.to_double();
        else if (k == "mod_cutoff") z.mod_cutoff = (float)v.to_double();
        else if (k == "mod_vibrato") z.mod_vibrato = (float)v.to_double();
        else if (k == "chord") zone_chord(z, v);
        else if (k == "scale") z.scale_lock = v.to_bool();
        else if (k == "arp") z.arp = arp_mode(v.to_string());
        else if (k == "arp_rate") z.arp_rate = arp_rate(v);
        else if (k == "arp_octaves") {
            z.arp_octaves = (int)v.to_int();
            if (z.arp_octaves < 1 || z.arp_octaves > 4)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: arp_octaves is 1-4");
        }
        else if (k == "arp_gate") {
            z.arp_gate = (float)v.to_double();
            if (!(z.arp_gate >= 0.05f && z.arp_gate <= 2.0f))
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: arp_gate is 0.05-2");
        }
        else if (k == "arp_latch") z.arp_latch = v.to_bool();
        else throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: unknown option " + kv.first +
            " (vel_lo, vel_hi, bend, sustain, mono, legato, vel_cutoff, mod_cutoff, mod_vibrato,"
            " chord, scale, arp, arp_rate, arp_octaves, arp_gate, arp_latch)");
    }
    if (z.mono && (z.arp != SoundSystem::ARP_OFF || !z.chord.empty() || z.chord_thirds > 0))
        throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: a mono zone plays no chord and no arp");
}

// Copies the settings of a zone, not its held keys and voices
static void copy_zone_settings(SoundSystem::MidiZone& dst, const SoundSystem::MidiZone& s) {
    dst.vel_lo = s.vel_lo; dst.vel_hi = s.vel_hi; dst.bend = s.bend;
    dst.sustain = s.sustain; dst.mono = s.mono; dst.legato = s.legato;
    dst.vel_cutoff = s.vel_cutoff; dst.mod_cutoff = s.mod_cutoff; dst.mod_vibrato = s.mod_vibrato;
    dst.chord = s.chord; dst.chord_thirds = s.chord_thirds; dst.scale_lock = s.scale_lock;
    if (s.arp == SoundSystem::ARP_OFF) dst.arp_keys.clear();
    dst.arp = s.arp; dst.arp_rate = s.arp_rate; dst.arp_octaves = s.arp_octaves;
    dst.arp_gate = s.arp_gate; dst.arp_latch = s.arp_latch;
}

void register_sound_builtins(VM& vm) {
    init_note_map();

    // ── SOUND.INIT ──────────────────────────────────────────────

    // SOUND.INIT [mode$], [frames]: "PULL" opens no audio device; SOUND.RENDER
    // is then the only clock, which makes a render reproducible. frames asks
    // the device for that many sample frames per buffer (less latency).
    vm.register_native("SOUND.INIT", 0, 2, [](const std::vector<Value>& args) -> Value {
        if (g_sound.initialized) return Value::make_none();
        bool pull = false;
        if (!args.empty()) {
            std::string m = args[0].to_string();
            std::transform(m.begin(), m.end(), m.begin(), ::toupper);
            if (m == "PULL") pull = true;
            else if (m != "DEVICE")
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.INIT: mode is DEVICE or PULL, not " + m);
        }
        (void)pull;

        // Effect buffers - needed in both device and pull mode.
        g_sound.buses[0].prepare(0.3f);
        g_sound.all_keys.held.reserve(128);
        g_sound.midi_in.reserve(1024);
        g_sound.midi_take.reserve(1024);
        g_sound.chord_scratch.reserve(128);
        g_sound.arp_seq.reserve(4096);
        g_sound.arp_vel.reserve(4096);
        g_sound.wave_buffer.resize(1024, 0.0f);
        g_sound.reverb_bus_wave.resize(1024, 0.0f);
        g_sound.delay_bus_wave.resize(1024, 0.0f);

#ifdef GFX
        if (pull) {
            g_sound.initialized = true;
            return Value::make_none();
        }
        if (!SDL_WasInit(0)) {
            // SDL not initialized at all
            if (!SDL_Init(SDL_INIT_AUDIO))
                throw jdError(ErrCode::RUNTIME_ERROR, std::string("SDL_Init failed: ") + SDL_GetError());
        } else if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO)) {
            // SDL initialized but not audio subsystem
            if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
                throw jdError(ErrCode::RUNTIME_ERROR, std::string("SDL_InitSubSystem(AUDIO) failed: ") + SDL_GetError());
        }

        if (args.size() >= 2) {
            int frames = (int)args[1].to_int();
            if (frames < 16 || frames > 8192)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.INIT: frames is 16-8192");
            SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(frames).c_str());
        }

        SDL_AudioSpec spec;
        spec.freq = SAMPLE_RATE;
        spec.format = SDL_AUDIO_F32;
        spec.channels = 2;

        g_sound.stream = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
            SoundSystem::audio_callback, &g_sound);

        if (!g_sound.stream)
            throw jdError(ErrCode::RUNTIME_ERROR, std::string("SOUND.INIT failed: ") + SDL_GetError());

        SDL_ResumeAudioStreamDevice(g_sound.stream);
        g_sound.device_mode = true;
        {
            SDL_AudioSpec dev_spec;
            int dev_frames = 0;
            if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_sound.stream), &dev_spec, &dev_frames) && dev_frames > 0)
                g_sound.device_frames = (int)((int64_t)dev_frames * SAMPLE_RATE / std::max(1, dev_spec.freq));
        }

        // PCM push-stream - opened on the same default device. SDL3 mixes
        // multiple device-streams together, so the synth and the raw
        // sample buffer coexist without us writing a second mixer.
        SDL_AudioSpec pcm_spec;
        pcm_spec.freq = g_sound.pcm_sample_rate;
        pcm_spec.format = SDL_AUDIO_F32;
        pcm_spec.channels = g_sound.pcm_channels;
        g_sound.pcm_stream = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &pcm_spec, nullptr, nullptr);
        if (g_sound.pcm_stream)
            SDL_ResumeAudioStreamDevice(g_sound.pcm_stream);
#endif

        g_sound.initialized = true;
        return Value::make_none();
    });

    // ── SOUND.VOICE track, waveform$, attack, decay, sustain, release ─

    vm.register_native("SOUND.VOICE", 6, 6, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string wf = args[1].as_string()->data;
        std::transform(wf.begin(), wf.end(), wf.begin(), ::toupper);
        g_sound.tracks[t].waveform = parse_waveform(wf);
        g_sound.tracks[t].attack = (float)args[2].to_double();
        g_sound.tracks[t].decay = (float)args[3].to_double();
        g_sound.tracks[t].sustain = (float)args[4].to_double();
        g_sound.tracks[t].release = (float)args[5].to_double();
        return Value::make_none();
    });

    // ── SOUND.WAVETABLE track, [frames], [frame_len] -> frames ──
    // frames: a built-in name, an array of single-cycle arrays, or one flat
    // array cut every frame_len samples. Omitted: the table is removed.

    vm.register_native("SOUND.WAVETABLE", 1, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.WAVETABLE: track is 0-" + std::to_string(NUM_TRACKS - 1));
        std::shared_ptr<const Wavetable> wt;
        if (args.size() >= 2) {
            std::vector<std::vector<float>> frames;
            auto numbers = [](const Value& v, std::vector<float>& out) {
                if (v.type == ValueType::TENSOR) {
                    for (double d : v.as_tensor()->data) out.push_back((float)d);
                } else if (v.type == ValueType::ARRAY) {
                    for (auto& e : v.as_array()->elements) {
                        if (e.type == ValueType::ARRAY || e.type == ValueType::TENSOR)
                            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.WAVETABLE: a frame holds numbers");
                        out.push_back((float)e.to_double());
                    }
                }
            };
            int frame_len = args.size() >= 3 ? (int)args[2].to_int() : 0;
            const Value& src = args[1];
            if (src.type == ValueType::STRING) {
                std::string name = src.to_string();
                std::transform(name.begin(), name.end(), name.begin(), ::toupper);
                frames = builtin_wavetable(name);
                if (frames.empty())
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.WAVETABLE: unknown table " + name + " (BASIC, PWM, HARMONIC, VOCAL)");
            } else if (src.type == ValueType::TENSOR && src.as_tensor()->shape.size() == 2 && frame_len == 0) {
                auto* tz = src.as_tensor();
                size_t rows = tz->shape[0], cols = tz->shape[1];
                for (size_t r = 0; r < rows; r++)
                    frames.emplace_back(tz->data.begin() + r * cols, tz->data.begin() + (r + 1) * cols);
            } else if (src.type == ValueType::ARRAY && !src.as_array()->elements.empty() &&
                       (src.as_array()->elements[0].type == ValueType::ARRAY ||
                        src.as_array()->elements[0].type == ValueType::TENSOR)) {
                for (auto& e : src.as_array()->elements) {
                    frames.emplace_back();
                    numbers(e, frames.back());
                }
            } else {
                std::vector<float> flat;
                numbers(src, flat);
                if (frame_len <= 0) frame_len = (int)flat.size();
                for (size_t i = 0; frame_len > 0 && i + frame_len <= flat.size(); i += frame_len)
                    frames.emplace_back(flat.begin() + i, flat.begin() + i + frame_len);
            }
            if (frames.empty())
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.WAVETABLE: no frames");
            if (frames.size() > 256)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.WAVETABLE: at most 256 frames");
            for (auto& f : frames)
                if (f.size() < 2)
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.WAVETABLE: a frame needs at least 2 samples");
            wt = make_wavetable(frames);
        }
        std::shared_ptr<const Wavetable> old;
        int n = wt ? wt->frames : 0;
        if (g_sound.initialized) SND_LOCK();
        old = std::move(g_sound.tracks[t].wavetable);
        g_sound.tracks[t].wavetable = std::move(wt);
        if (n > 0) g_sound.tracks[t].waveform = Waveform::WAVETABLE;
        else if (g_sound.tracks[t].waveform == Waveform::WAVETABLE) g_sound.tracks[t].waveform = Waveform::SINE;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_i64(n);
    });

    // ── SOUND.SAMPLE track, sample_id, [base_note$], [loop] ─────

    // SOUND.SAMPLE track, source, [base], [loop], [rate] -> seconds
    // source: an SFX id, a WAV path, or an array of mono samples at rate
    // (default 44100). base: the note the sample sounds at, a name ("C3") or
    // a MIDI number, fractional for a measured root (SOUND.PITCHOF).
    vm.register_native("SOUND.SAMPLE", 2, 5, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLE: track is 0-" + std::to_string(NUM_TRACKS - 1));
        const Value& src = args[1];
        int id = -1;
        bool fresh = false;
        SoundChunk chunk;
        if (src.type == ValueType::STRING) {
            chunk = load_wav_file(src.to_string(), "SOUND.SAMPLE");
            fresh = true;
        } else if (src.type == ValueType::ARRAY || src.type == ValueType::TENSOR) {
            std::vector<float> mono;
            if (src.type == ValueType::TENSOR) for (double x : src.as_tensor()->data) mono.push_back((float)x);
            else for (auto& e : src.as_array()->elements) {
                if (e.type == ValueType::ARRAY || e.type == ValueType::TENSOR)
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLE: the array holds numbers (mono samples)");
                mono.push_back((float)e.to_double());
            }
            if (mono.size() < 2) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLE: a sample needs at least 2 frames");
            double rate = args.size() >= 5 ? args[4].to_double() : (double)SAMPLE_RATE;
            if (!(rate >= 1000.0 && rate <= 384000.0))
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLE: rate is 1000-384000 Hz");
            size_t frames = (size_t)std::max(2.0, std::floor((double)(mono.size() - 1) * SAMPLE_RATE / rate) + 1.0);
            chunk.data.resize(frames * 2);
            for (size_t i = 0; i < frames; i++) {
                double p = (double)i * rate / SAMPLE_RATE;
                size_t k = std::min((size_t)p, mono.size() - 1);
                size_t k2 = std::min(k + 1, mono.size() - 1);
                float x = mono[k] + (mono[k2] - mono[k]) * (float)(p - (double)k);
                chunk.data[i * 2] = chunk.data[i * 2 + 1] = x;
            }
            fresh = true;
        } else {
            id = (int)src.to_int();
        }
        float base_freq = -1.0f;
        if (args.size() >= 3) {
            if (args[2].type == ValueType::STRING) {
                int midi = note_name_to_midi(args[2].to_string());
                if (midi < 0) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLE: base note " + args[2].to_string() + " is not a note name");
                base_freq = midi_to_freq(midi);
            } else {
                double m = args[2].to_double();
                if (!(m > 0.0 && m < 140.0)) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLE: base note is a MIDI number 1-139 or a name like C3");
                base_freq = (float)(440.0 * std::pow(2.0, (m - 69.0) / 12.0));
            }
        }
        double secs = 0.0;
        if (g_sound.initialized) SND_LOCK();
        if (fresh) {
            id = g_sound.next_kit_id++;
            g_sound.samples[id] = std::move(chunk);
            g_sound.owned_samples.insert(id);
        }
        auto& tp = g_sound.tracks[t];
        int old_id = tp.sample_id;
        tp.sample_id = id;
        tp.waveform = Waveform::SAMPLE;
        tp.loop_start = tp.loop_end = tp.loop_xfade = 0;
        if (base_freq > 0.0f) tp.sample_base_freq = base_freq;
        if (args.size() >= 4) tp.sample_loop = args[3].to_bool();
        if (old_id != id && g_sound.owned_samples.count(old_id)) {
            bool used = false;
            for (auto& other : g_sound.tracks) used = used || other.sample_id == old_id;
            if (!used) { g_sound.samples.erase(old_id); g_sound.owned_samples.erase(old_id); }
        }
        auto sit = g_sound.samples.find(id);
        if (sit != g_sound.samples.end()) secs = (double)(sit->second.data.size() / 2) / SAMPLE_RATE;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_f64(secs);
    });

    // SOUND.SAMPLELOOP track, start_s, end_s, [xfade_s]: a held note loops
    // between start and end of the track's sample, fading over xfade before
    // the end into the frames before the start. end 0 removes the region and
    // the loop.
    vm.register_native("SOUND.SAMPLELOOP", 3, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLELOOP: track is 0-" + std::to_string(NUM_TRACKS - 1));
        double s = args[1].to_double(), e = args[2].to_double();
        double xf = args.size() >= 4 ? args[3].to_double() : 0.01;
        if (!(s >= 0.0) || !(e >= 0.0) || !(xf >= 0.0) || (e > 0.0 && e <= s))
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SAMPLELOOP: 0 <= start < end, crossfade 0 or more seconds");
        if (g_sound.initialized) SND_LOCK();
        auto& tp = g_sound.tracks[t];
        tp.loop_start = (int64_t)(s * SAMPLE_RATE);
        tp.loop_end = (int64_t)(e * SAMPLE_RATE);
        tp.loop_xfade = (int64_t)(xf * SAMPLE_RATE);
        tp.sample_loop = e > 0.0;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_none();
    });

    // SOUND.GRAIN track, size_ms, [density], [spray]: granular playback of
    // the track's sample. size 0 returns to plain playback.
    vm.register_native("SOUND.GRAIN", 2, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.GRAIN: track is 0-" + std::to_string(NUM_TRACKS - 1));
        double size = args[1].to_double();
        double dens = args.size() >= 3 ? args[2].to_double() : 30.0;
        double spray = args.size() >= 4 ? args[3].to_double() : 0.05;
        if (!(size == 0.0 || (size >= 5.0 && size <= 2000.0)))
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.GRAIN: size is 5-2000 ms, or 0 for off");
        if (!(dens >= 1.0 && dens <= 500.0)) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.GRAIN: density is 1-500 grains a second");
        if (!(spray >= 0.0 && spray <= 1.0)) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.GRAIN: spray is 0-1");
        if (g_sound.initialized) SND_LOCK();
        auto& tp = g_sound.tracks[t];
        tp.grain_size = (float)(size / 1000.0);
        tp.grain_density = (float)dens;
        tp.grain_spray = (float)spray;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_none();
    });

    // SOUND.VOCODER track, [source], [options] -> seconds: the track's notes
    // say what a recording says (a channel vocoder, the recording as the
    // modulator, each voice's oscillator as the carrier). source: an array
    // of mono samples, a WAV path, or "" or nothing to switch it off.
    // options: rate (of the array, 44100), bands (4-32, 16), noise (0-1,
    // 0.15), mix (0-1, 1), loop (FALSE: each note says it once).
    vm.register_native("SOUND.VOCODER", 1, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: track is 0-" + std::to_string(NUM_TRACKS - 1));
        double rate = (double)SAMPLE_RATE;
        int bands = 16;
        float noise = 0.15f, mix = 1.0f;
        bool loop = false;
        if (args.size() >= 3 && args[2].type == ValueType::OBJECT) {
            for (auto& kv : args[2].as_object()->fields) {
                std::string k = kv.first;
                std::transform(k.begin(), k.end(), k.begin(), ::tolower);
                const Value& v = kv.second;
                if (k == "rate") rate = v.to_double();
                else if (k == "bands") bands = (int)v.to_int();
                else if (k == "noise") noise = (float)v.to_double();
                else if (k == "mix") mix = (float)v.to_double();
                else if (k == "loop") loop = v.to_bool();
                else throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: unknown option " + kv.first + " (rate, bands, noise, mix, loop)");
            }
        }
        if (!(rate >= 1000.0 && rate <= 384000.0)) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: rate is 1000-384000 Hz");
        if (bands < 4 || bands > jdvoc::MAXB) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: bands is 4-32");
        if (!(noise >= 0.0f && noise <= 1.0f) || !(mix >= 0.0f && mix <= 1.0f))
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: noise and mix are 0-1");
        std::shared_ptr<std::vector<float>> mod;
        bool live = false;
        if (args.size() >= 2 && args[1].type == ValueType::STRING) {
            std::string up = args[1].to_string();
            std::transform(up.begin(), up.end(), up.begin(), ::toupper);
            live = up == "INPUT";
        }
        if (args.size() >= 2 && !live) {
            const Value& src = args[1];
            if (src.type == ValueType::STRING && !src.to_string().empty()) {
                SoundChunk c = load_wav_file(src.to_string(), "SOUND.VOCODER");
                mod = std::make_shared<std::vector<float>>(c.data.size() / 2);
                for (size_t i = 0; i < mod->size(); i++) (*mod)[i] = 0.5f * (c.data[i * 2] + c.data[i * 2 + 1]);
            } else if (src.type == ValueType::ARRAY || src.type == ValueType::TENSOR) {
                std::vector<float> in;
                if (src.type == ValueType::TENSOR) for (double x : src.as_tensor()->data) in.push_back((float)x);
                else for (auto& e : src.as_array()->elements) in.push_back((float)e.to_double());
                if (in.size() < 2) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: the recording needs at least 2 samples");
                size_t frames = (size_t)std::max(2.0, std::floor((double)(in.size() - 1) * SAMPLE_RATE / rate) + 1.0);
                mod = std::make_shared<std::vector<float>>(frames);
                for (size_t i = 0; i < frames; i++) {
                    double p = (double)i * rate / SAMPLE_RATE;
                    size_t k = std::min((size_t)p, in.size() - 1);
                    size_t k2 = std::min(k + 1, in.size() - 1);
                    (*mod)[i] = in[k] + (in[k2] - in[k]) * (float)(p - (double)k);
                }
            } else if (src.type != ValueType::STRING && src.type != ValueType::NONE) {
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.VOCODER: source is an array of samples, a WAV path or \"\"");
            }
        }
        auto bank = (mod || live) ? jdvoc::make_bank(bands, (float)SAMPLE_RATE) : nullptr;
        double secs = mod ? (double)mod->size() / SAMPLE_RATE : 0.0;
        if (g_sound.initialized) SND_LOCK();
        auto& tp = g_sound.tracks[t];
        tp.voc_mod = mod;
        tp.voc_bank = bank;
        tp.voc_noise = noise;
        tp.voc_mix = mix;
        tp.voc_loop = loop;
        tp.voc_live = live;
        if (live) g_sound.live_voc[t] = jdvoc::Live{};
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_f64(secs);
    });

    // SOUND.INPUT([samples], [rate]) -> map: feeds mono samples into the
    // live input that SOUND.VOCODER track, "INPUT" listens to (MON.SYNTHIN
    // feeds it from an audio device), and answers its state: ms (what waits
    // in the buffer), frames (all fed), underruns (times it ran dry),
    // skipped (frames left out to catch up with a fast source), overflowed
    // (frames that found the buffer full). SOUND.INPUT("") empties it.
    vm.register_native("SOUND.INPUT", 0, 2, [](const std::vector<Value>& args) -> Value {
        if (!args.empty()) {
            const Value& src = args[0];
            if (src.type == ValueType::STRING) {
                if (!src.to_string().empty())
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.INPUT: samples are an array, or \"\" to empty the input");
                sound_input_reset(0);
            } else if (src.type == ValueType::ARRAY || src.type == ValueType::TENSOR) {
                double rate = args.size() >= 2 ? args[1].to_double() : (double)SAMPLE_RATE;
                if (!(rate >= 1000.0 && rate <= 384000.0)) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.INPUT: rate is 1000-384000 Hz");
                std::vector<float> in;
                if (src.type == ValueType::TENSOR) for (double x : src.as_tensor()->data) in.push_back((float)x);
                else for (auto& e : src.as_array()->elements) in.push_back((float)e.to_double());
                std::vector<float> out;
                if (rate == (double)SAMPLE_RATE || in.size() < 2) {
                    out = std::move(in);
                } else {
                    size_t frames = (size_t)std::floor((double)(in.size() - 1) * SAMPLE_RATE / rate) + 1;
                    out.resize(frames);
                    for (size_t i = 0; i < frames; i++) {
                        double p = (double)i * rate / SAMPLE_RATE;
                        size_t k = std::min((size_t)p, in.size() - 1);
                        size_t k2 = std::min(k + 1, in.size() - 1);
                        out[i] = in[k] + (in[k2] - in[k]) * (float)(p - (double)k);
                    }
                }
                for (size_t at = 0; at < out.size(); at += 4096)
                    sound_input_push(out.data() + at, (int)std::min<size_t>(4096, out.size() - at), true);
            } else {
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.INPUT: samples are an array, or \"\" to empty the input");
            }
        }
        Value m = Value::make_object();
        auto* o = m.as_object();
        o->set("ms", Value::make_f64(1000.0 * live_in::fill.load() / SAMPLE_RATE));
        o->set("frames", Value::make_i64((int64_t)live_in::pushed.load()));
        o->set("underruns", Value::make_i64((int64_t)live_in::underruns.load()));
        o->set("skipped", Value::make_i64((int64_t)live_in::skipped.load()));
        o->set("overflowed", Value::make_i64((int64_t)live_in::overflowed.load()));
        return m;
    });

    // SOUND.PITCHOF(samples, [rate]) -> Hz: the fundamental of a mono
    // recording, 0 when it has no clear pitch
    vm.register_native("SOUND.PITCHOF", 1, 2, [](const std::vector<Value>& args) -> Value {
        std::vector<float> x;
        const Value& src = args[0];
        if (src.type == ValueType::TENSOR) for (double d : src.as_tensor()->data) x.push_back((float)d);
        else if (src.type == ValueType::ARRAY) for (auto& e : src.as_array()->elements) x.push_back((float)e.to_double());
        else throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PITCHOF: samples is an array of numbers");
        double rate = args.size() >= 2 ? args[1].to_double() : (double)SAMPLE_RATE;
        if (!(rate >= 1000.0 && rate <= 384000.0))
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PITCHOF: rate is 1000-384000 Hz");
        return Value::make_f64(yin_pitch(x, rate));
    });

    // ── SOUND.KIT track, [kit] ──────────────────────────────────
    // kit is a kit file, or a MAP from sound name to a sample id, a WAV path
    // or an array of them. Pattern atoms on the track then name sounds.

    vm.register_native("SOUND.KIT", 1, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::unordered_map<std::string, KitSound> kit;
        std::vector<std::pair<int, SoundChunk>> loaded;
        std::unordered_map<std::string, int> new_ids;
        int next_id = g_sound.next_kit_id;
        auto sample_for = [&](const std::string& path) -> int {
            auto it = g_sound.kit_paths.find(path);
            if (it != g_sound.kit_paths.end()) return it->second;
            auto jt = new_ids.find(path);
            if (jt != new_ids.end()) return jt->second;
            loaded.push_back({next_id, load_wav_file(path, "SOUND.KIT")});
            new_ids[path] = next_id;
            return next_id++;
        };
        auto lower = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), ::tolower);
            return s;
        };
        Value kv = args.size() >= 2 ? args[1] : Value::make_none();
        if (kv.type == ValueType::STRING && lower(kv.as_string()->data) == "synth") {
            for (const auto& e : synthkit::entries) {
                KitSound ks;
                ks.gain = e.gain;
                ks.choke = e.choke;
                std::string key = std::string("<synth>/") + e.name;
                if (g_sound.kit_paths.count(key + ":0")) {
                    for (int v = 0; g_sound.kit_paths.count(key + ":" + std::to_string(v)); v++)
                        ks.ids.push_back(g_sound.kit_paths[key + ":" + std::to_string(v)]);
                } else {
                    auto mono = synthkit::make(e.name);
                    for (size_t v = 0; v < mono.size(); v++) {
                        SoundChunk chunk;
                        chunk.data.resize(mono[v].size() * 2);
                        for (size_t i = 0; i < mono[v].size(); i++)
                            chunk.data[i * 2] = chunk.data[i * 2 + 1] = mono[v][i];
                        loaded.push_back({next_id, std::move(chunk)});
                        new_ids[key + ":" + std::to_string(v)] = next_id;
                        ks.ids.push_back(next_id++);
                    }
                }
                kit[e.name] = std::move(ks);
            }
        } else if (kv.type == ValueType::STRING) {
            std::string file = kv.as_string()->data;
            FILE* fp = file.empty() ? nullptr : fopen(file.c_str(), "rb");
            if (!file.empty() && !fp)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.KIT: cannot open " + file);
            std::string text;
            if (fp) {
                char buf[4096];
                size_t n;
                while ((n = fread(buf, 1, sizeof buf, fp)) > 0) text.append(buf, n);
                fclose(fp);
            }
            std::string dir;
            size_t sl = file.find_last_of("/\\");
            if (sl != std::string::npos) dir = file.substr(0, sl + 1);
            std::istringstream in(text);
            std::string line;
            int lineno = 0;
            while (std::getline(in, line)) {
                lineno++;
                size_t hash = line.find('#');
                if (hash != std::string::npos) line.resize(hash);
                std::istringstream ls(line);
                std::string name, tok;
                if (!(ls >> name)) continue;
                KitSound ks;
                while (ls >> tok) {
                    if (tok.rfind("gain=", 0) == 0) { ks.gain = (float)std::atof(tok.c_str() + 5); continue; }
                    if (tok.rfind("choke=", 0) == 0) { ks.choke = std::atoi(tok.c_str() + 6); continue; }
                    bool absolute = tok[0] == '/' || tok[0] == '\\' || (tok.size() > 1 && tok[1] == ':');
                    ks.ids.push_back(sample_for(absolute ? tok : dir + tok));
                }
                if (ks.ids.empty())
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.KIT: " + file + " line " +
                                  std::to_string(lineno) + ": " + name + " has no sample");
                kit[lower(name)] = std::move(ks);
            }
        } else if (kv.type == ValueType::OBJECT) {
            auto* obj = dynamic_cast<ObjectObj*>(kv.obj);
            if (!obj) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.KIT: the kit is a file name or a MAP");
            for (auto& field : obj->fields) {
                KitSound ks;
                auto add = [&](const Value& v) {
                    if (v.type == ValueType::STRING)
                        ks.ids.push_back(sample_for(v.as_string()->data));
                    else if (v.type >= ValueType::BYTE && v.type <= ValueType::FLOAT64)
                        ks.ids.push_back((int)v.to_int());
                    else
                        throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.KIT: " + field.first +
                                      " needs a sample id or a WAV path");
                };
                if (field.second.type == ValueType::ARRAY)
                    for (auto& e : field.second.as_array()->elements) add(e);
                else
                    add(field.second);
                if (ks.ids.empty())
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.KIT: " + field.first + " has no sample");
                kit[lower(field.first)] = std::move(ks);
            }
        } else if (kv.type != ValueType::NONE) {
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.KIT: the kit is a file name or a MAP");
        }

        ensure_sound("SOUND"); SND_LOCK();
        for (auto& lc : loaded) g_sound.samples[lc.first] = std::move(lc.second);
        for (auto& p : new_ids) g_sound.kit_paths[p.first] = p.second;
        g_sound.next_kit_id = next_id;
        auto& tp = g_sound.tracks[t];
        tp.kit = std::move(kit);
        if (!tp.kit.empty()) {
            tp.waveform = Waveform::SAMPLE;
            tp.attack = 0.0005f; tp.decay = 0.001f; tp.sustain = 1.0f; tp.release = 0.05f;
        }
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.MASTER mode$, [headroom] ──────────────────────────
    // "AUTO" divides the mix by the square root of the sounding voices;
    // "FIXED" scales every voice by headroom, so tracks keep their level.

    vm.register_native("SOUND.MASTER", 1, 2, [](const std::vector<Value>& args) -> Value {
        std::string m = args[0].to_string();
        std::transform(m.begin(), m.end(), m.begin(), ::toupper);
        if (m != "AUTO" && m != "FIXED")
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MASTER: mode is AUTO or FIXED, not " + m);
        float h = args.size() >= 2 ? (float)args[1].to_double() : 0.5f;
        if (h <= 0.0f || h > 4.0f)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MASTER: headroom is above 0 and at most 4");
        ensure_sound("SOUND"); SND_LOCK();
        g_sound.master_fixed = (m == "FIXED");
        g_sound.master_headroom = h;
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.PLAY track, frequency_or_note ─────────────────────

    vm.register_native("SOUND.PLAY", 2, 2, [](const std::vector<Value>& args) -> Value {
        if (!g_sound.initialized) return Value::make_none();
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        float freq;
        if (args[1].type == ValueType::STRING)
            freq = resolve_note(args[1].as_string()->data);
        else
            freq = (float)args[1].to_double();
        if (freq <= 0) return Value::make_none();

        ensure_sound("SOUND"); SND_LOCK();
        int vi = g_sound.allocate_voice(t);
        if (vi >= 0) {
            auto& v = g_sound.voices[vi];
            auto& tp = g_sound.tracks[t];
            v.frequency = freq;
            SoundSystem::start_envelopes(v, tp);
            if (tp.waveform == Waveform::SAMPLE) {
                v.sample_id = tp.sample_id;
                v.sample_loop = tp.sample_loop;
                v.sample_pos = 0;
            }
        }
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.RELEASE track ─────────────────────────────────────

    vm.register_native("SOUND.RELEASE", 1, 1, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        ensure_sound("SOUND"); SND_LOCK();
        for (auto& v : g_sound.voices)
            if (v.track == t && v.env.state != EnvState::OFF) v.env.gate_off();
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.STOP track ────────────────────────────────────────

    vm.register_native("SOUND.STOP", 1, 1, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        ensure_sound("SOUND"); SND_LOCK();
        for (auto& v : g_sound.voices)
            if (v.track == t) v.env.state = EnvState::OFF;
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.PLAYBUFFER samples, [sample_rate], [channels] ─────
    //
    // Push raw float samples (-1..1) onto the PCM stream. `samples` is
    // a 1D array of numbers; numbers are converted to f32 in order. If
    // the requested sample-rate or channel count differs from the
    // currently-open pcm_stream, we re-open it so SDL's resampler does
    // the conversion.

    vm.register_native("SOUND.PLAYBUFFER", 1, 3, [](const std::vector<Value>& args) -> Value {
#ifndef GFX
        (void)args;
        throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PLAYBUFFER requires a GFX build");
#else
        ensure_sound("SOUND.PLAYBUFFER");
        if (!g_sound.pcm_stream)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PLAYBUFFER: PCM stream not open");
        if (args[0].type != ValueType::ARRAY)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PLAYBUFFER: first arg must be an array");

        int rate = (args.size() >= 2) ? (int)args[1].to_int() : g_sound.pcm_sample_rate;
        int channels = (args.size() >= 3) ? (int)args[2].to_int() : g_sound.pcm_channels;
        if (rate < 4000 || rate > 192000) rate = SAMPLE_RATE;
        if (channels < 1 || channels > 2) channels = 1;

        if (rate != g_sound.pcm_sample_rate || channels != g_sound.pcm_channels) {
            if (g_sound.pcm_stream) {
                SDL_DestroyAudioStream(g_sound.pcm_stream);
                g_sound.pcm_stream = nullptr;
            }
            SDL_AudioSpec spec;
            spec.freq = rate;
            spec.format = SDL_AUDIO_F32;
            spec.channels = channels;
            g_sound.pcm_stream = SDL_OpenAudioDeviceStream(
                SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
            if (!g_sound.pcm_stream)
                throw jdError(ErrCode::RUNTIME_ERROR,
                    std::string("SOUND.PLAYBUFFER: re-open failed: ") + SDL_GetError());
            SDL_ResumeAudioStreamDevice(g_sound.pcm_stream);
            g_sound.pcm_sample_rate = rate;
            g_sound.pcm_channels = channels;
        }

        auto* arr = args[0].as_array();
        std::vector<float> buf;
        buf.reserve(arr->elements.size());
        for (auto& e : arr->elements) {
            buf.push_back((float)e.to_double());
        }
        if (!buf.empty()) {
            SDL_PutAudioStreamData(g_sound.pcm_stream,
                buf.data(), (int)(buf.size() * sizeof(float)));
        }
        return Value::make_none();
#endif
    });

    // ── SOUND.QUEUED() - bytes still pending in PCM stream ──────
    //
    // Useful for keeping the buffer between min/max water-marks without
    // overflowing or underrunning. Returns 0 if PCM stream is closed.
    vm.register_native("SOUND.QUEUED", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
#ifdef GFX
        if (!g_sound.pcm_stream) return Value::make_i64(0);
        return Value::make_i64((int64_t)SDL_GetAudioStreamQueued(g_sound.pcm_stream));
#else
        return Value::make_i64(0);
#endif
    });

    // ── MIDI input: zones, raw messages, latency ────────────────

    // SOUND.ZONE track [, lo, hi [, channel [, transpose [, options]]]] -> zone count.
    // SOUND.ZONE -1 clears every zone; without zones all keys play track 0.
    vm.register_native("SOUND.ZONE", 1, 6, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t >= NUM_TRACKS || t < -1)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: track is 0-" + std::to_string(NUM_TRACKS - 1) + " or -1");
        SoundSystem::MidiZone z;
        z.track = std::max(0, t);
        if (args.size() > 1) z.lo = std::max(0, (int)args[1].to_int());
        if (args.size() > 2) z.hi = std::min(127, (int)args[2].to_int());
        if (args.size() > 3) z.channel = (int)args[3].to_int();
        if (args.size() > 4) z.transpose = (int)args[4].to_int();
        if (z.channel < 0 || z.channel > 16)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONE: channel is 1-16, or 0 for any");
        if (args.size() > 5) zone_options(z, args[5]);
        z.held.reserve(128);
        z.arp_keys.reserve(128);
        if (g_sound.initialized) SND_LOCK();
        if (t < 0) {
            g_sound.zones.clear();
            for (auto& tp : g_sound.tracks) { tp.bend_ratio = 1.0f; tp.wheel_vib = 0.0f; tp.wheel_cutoff = 1.0f; }
        } else {
            g_sound.zones.push_back(std::move(z));
        }
        int n = (int)g_sound.zones.size();
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_i64(n);
    });

    // SOUND.ZONESET index, options: new options for zone index (0-based,
    // in the order SOUND.ZONE made them); held keys and sounding notes stay
    vm.register_native("SOUND.ZONESET", 2, 2, [](const std::vector<Value>& args) -> Value {
        int i = (int)args[0].to_int();
        if (args[1].type != ValueType::OBJECT)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONESET: options is a map");
        SoundSystem::MidiZone z;
        if (g_sound.initialized) SND_LOCK();
        bool ok = i >= 0 && i < (int)g_sound.zones.size();
        if (ok) copy_zone_settings(z, g_sound.zones[i]);
        int n = (int)g_sound.zones.size();
        if (g_sound.initialized) SND_UNLOCK();
        if (!ok)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ZONESET: no zone " + std::to_string(i) + " (" + std::to_string(n) + " zones)");
        zone_options(z, args[1]);
        if (g_sound.initialized) SND_LOCK();
        if (i < (int)g_sound.zones.size()) copy_zone_settings(g_sound.zones[i], z);
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_none();
    });

    // SOUND.PADMAP track, note, name$: the kit sound a MIDI note plays on a
    // kit track; "" returns the note to its General MIDI sound
    vm.register_native("SOUND.PADMAP", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        int note = (int)args[1].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PADMAP: track is 0-" + std::to_string(NUM_TRACKS - 1));
        if (note < 0 || note > 127)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PADMAP: note is 0-127");
        std::string name = args[2].to_string();
        std::transform(name.begin(), name.end(), name.begin(), ::tolower);
        if (g_sound.initialized) SND_LOCK();
        if (name.empty()) g_sound.tracks[t].padmap.erase(note);
        else g_sound.tracks[t].padmap[note] = name;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_none();
    });

    // SOUND.LASTNOTE() -> {note, velocity, channel, count}: the last key
    // played through MIDI input (note -1 before the first), and how many so far
    vm.register_native("SOUND.LASTNOTE", 0, 0, [](const std::vector<Value>&) -> Value {
        if (g_sound.initialized) SND_LOCK();
        Value m = Value::make_object();
        auto* o = m.as_object();
        o->set("note", Value::make_i64(g_sound.last_note));
        o->set("velocity", Value::make_i64(g_sound.last_vel));
        o->set("channel", Value::make_i64(g_sound.last_ch));
        o->set("count", Value::make_i64(g_sound.note_count));
        if (g_sound.initialized) SND_UNLOCK();
        return m;
    });

    // SOUND.PARAM(track, param$ [, value]) -> the value: reads a track
    // parameter by the names of SOUND.MOD, or sets it first
    vm.register_native("SOUND.PARAM", 2, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PARAM: track is 0-" + std::to_string(NUM_TRACKS - 1));
        int p = mod_param_from_name(args[1].to_string());
        if (p < 0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.PARAM: unknown parameter " + args[1].to_string() +
                " (" + std::string(MOD_PARAM_NAMES) + ")");
        if (g_sound.initialized) SND_LOCK();
        float* dst = mod_target(g_sound.tracks[t], p);
        // under the matrix the parameter is its base; the live value moves
        float* val = g_sound.mm_on[t][p] ? &g_sound.mm_base[t][p] : dst;
        if (args.size() >= 3) {
            float v = (float)args[2].to_double();
            if (p == MP_CRUSH) v = std::clamp(v, 1.0f, 16.0f);
            *val = v;
            // a mapped knob sliding towards an old target would undo this
            for (auto& m : g_sound.ccmaps)
                if (m.track == t && m.param == p) m.moving = false;
        }
        double v = *val;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_f64(v);
    });

    // Source names of the modulation matrix, or -1; CC<n> sets cc
    auto mm_source = [](std::string s, int& cc) -> int {
        std::transform(s.begin(), s.end(), s.begin(), ::toupper);
        cc = 0;
        if (s == "LFO1") return SoundSystem::MM_LFO1;
        if (s == "LFO2") return SoundSystem::MM_LFO2;
        if (s == "MODWHEEL" || s == "WHEEL") return SoundSystem::MM_WHEEL;
        if (s == "AFTERTOUCH") return SoundSystem::MM_AFTER;
        if (s == "VELOCITY") return SoundSystem::MM_VEL;
        if (s == "NOTE") return SoundSystem::MM_NOTE;
        if (s == "RANDOM") return SoundSystem::MM_RAND;
        if (s.size() > 2 && s.compare(0, 2, "CC") == 0) {
            try {
                size_t used = 0;
                int n = std::stoi(s.substr(2), &used);
                if (used == s.size() - 2 && n >= 0 && n <= 127) { cc = n; return SoundSystem::MM_CC; }
            } catch (...) {}
        }
        return -1;
    };
    static const char* MM_SOURCES = "LFO1, LFO2, MODWHEEL, AFTERTOUCH, VELOCITY, NOTE, RANDOM, CC0-CC127";

    // SOUND.MATRIX source$, track, param$, amount -> slot count. amount 0
    // removes the slot; SOUND.MATRIX "OFF" removes every slot.
    vm.register_native("SOUND.MATRIX", 1, 4, [mm_source](const std::vector<Value>& args) -> Value {
        std::string src = args[0].to_string();
        std::string up = src;
        std::transform(up.begin(), up.end(), up.begin(), ::toupper);
        if (up == "OFF") {
            if (g_sound.initialized) SND_LOCK();
            std::vector<SoundSystem::MmSlot> old;
            old.swap(g_sound.mm_slots);
            for (const auto& s : old) g_sound.mm_refresh(s.track, s.param);
            if (g_sound.initialized) SND_UNLOCK();
            return Value::make_i64(0);
        }
        if (args.size() < 4)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MATRIX: source$, track, param$, amount (or \"OFF\")");
        SoundSystem::MmSlot slot;
        slot.src = mm_source(src, slot.cc);
        if (slot.src < 0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MATRIX: unknown source " + src + " (" + std::string(MM_SOURCES) + ")");
        slot.track = (int)args[1].to_int();
        if (slot.track < 0 || slot.track >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MATRIX: track is 0-" + std::to_string(NUM_TRACKS - 1));
        slot.param = mod_param_from_name(args[2].to_string());
        if (slot.param < 0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MATRIX: unknown parameter " + args[2].to_string() +
                " (" + std::string(MOD_PARAM_NAMES) + ")");
        slot.amount = (float)args[3].to_double();
        if (g_sound.initialized) SND_LOCK();
        auto& v = g_sound.mm_slots;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const SoundSystem::MmSlot& s) {
            return s.src == slot.src && s.cc == slot.cc && s.track == slot.track && s.param == slot.param;
        }), v.end());
        if (slot.amount != 0.0f) v.push_back(slot);
        g_sound.mm_refresh(slot.track, slot.param);
        int n = (int)v.size();
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_i64(n);
    });

    // SOUND.MODLFO n, rate_hz [, shape$]: the two free LFOs of the matrix
    vm.register_native("SOUND.MODLFO", 2, 3, [](const std::vector<Value>& args) -> Value {
        int n = (int)args[0].to_int();
        if (n < 1 || n > 2) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MODLFO: n is 1 or 2");
        float rate = (float)args[1].to_double();
        ModShape shape = g_sound.mm_lfo_shape[n - 1];
        if (args.size() >= 3) {
            std::string sn = args[2].to_string();
            std::transform(sn.begin(), sn.end(), sn.begin(), ::toupper);
            static const std::pair<const char*, ModShape> shapes[] = {
                {"SINE", ModShape::SINE}, {"COSINE", ModShape::COSINE}, {"SAW", ModShape::SAW},
                {"ISAW", ModShape::ISAW}, {"TRI", ModShape::TRI}, {"SQUARE", ModShape::SQUARE},
                {"RAND", ModShape::RAND}, {"PERLIN", ModShape::PERLIN}};
            bool found = false;
            for (auto& s : shapes) if (sn == s.first) { shape = s.second; found = true; }
            if (!found)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MODLFO: unknown shape " + sn +
                    " (SINE, COSINE, SAW, ISAW, TRI, SQUARE, RAND, PERLIN)");
        }
        if (g_sound.initialized) SND_LOCK();
        g_sound.mm_lfo_rate[n - 1] = std::max(0.0f, rate);
        g_sound.mm_lfo_shape[n - 1] = shape;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_none();
    });

    // SOUND.MODSRC(source$) -> the present value of a matrix source
    vm.register_native("SOUND.MODSRC", 1, 1, [mm_source](const std::vector<Value>& args) -> Value {
        int cc = 0;
        int src = mm_source(args[0].to_string(), cc);
        if (src < 0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MODSRC: unknown source " + args[0].to_string() + " (" + std::string(MM_SOURCES) + ")");
        if (g_sound.initialized) SND_LOCK();
        double v = g_sound.mm_value(src, cc);
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_f64(v);
    });

    // SOUND.CCMAP cc, track, param$, lo, hi [, curve$ [, channel [, pickup]]] -> map count.
    // SOUND.CCMAP -1 clears every mapping.
    vm.register_native("SOUND.CCMAP", 1, 8, [](const std::vector<Value>& args) -> Value {
        int cc = (int)args[0].to_int();
        SoundSystem::CcMap m;
        if (cc >= 0) {
            if (cc > 127) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: cc is 0-127, or -1 to clear");
            if (args.size() < 5) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: cc, track, param$, lo, hi");
            m.cc = cc;
            m.track = (int)args[1].to_int();
            if (m.track < 0 || m.track >= NUM_TRACKS)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: track is 0-" + std::to_string(NUM_TRACKS - 1));
            m.param = mod_param_from_name(args[2].to_string());
            if (m.param < 0)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: unknown parameter " + args[2].to_string() +
                    " (" + std::string(MOD_PARAM_NAMES) + ")");
            m.lo = (float)args[3].to_double();
            m.hi = (float)args[4].to_double();
            if (args.size() > 5) {
                std::string c = args[5].to_string();
                std::transform(c.begin(), c.end(), c.begin(), ::toupper);
                if (c == "EXP") m.expo = true;
                else if (c != "LIN") throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: curve is LIN or EXP, not " + c);
            }
            if (m.expo && (m.lo <= 0.0f || m.hi <= 0.0f))
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: an EXP curve needs lo and hi above 0");
            if (args.size() > 6) m.channel = (int)args[6].to_int();
            if (m.channel < 0 || m.channel > 16)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.CCMAP: channel is 1-16, or 0 for any");
            if (args.size() > 7) m.pickup = args[7].to_bool();
        }
        if (g_sound.initialized) SND_LOCK();
        if (cc < 0) g_sound.ccmaps.clear();
        else g_sound.ccmaps.push_back(m);
        int n = (int)g_sound.ccmaps.size();
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_i64(n);
    });

    // SOUND.MIDIIN status [, data1 [, data2]]: play one MIDI message
    vm.register_native("SOUND.MIDIIN", 1, 3, [](const std::vector<Value>& args) -> Value {
        unsigned char m[3];
        size_t n = args.size();
        for (size_t i = 0; i < n; i++) m[i] = (unsigned char)(args[i].to_int() & 0xFF);
        g_sound.push_midi(m, n);
        return Value::make_none();
    });

    // SOUND.MIDISTATS() -> map of latency figures in ms since the last call
    vm.register_native("SOUND.MIDISTATS", 0, 0, [](const std::vector<Value>&) -> Value {
        if (g_sound.initialized) SND_LOCK();
        int64_t n = g_sound.ms_events;
        double d = n > 0 ? (double)n : 1.0;
        Value m = Value::make_object();
        auto* o = m.as_object();
        o->set("events", Value::make_i64(n));
        o->set("wait_ms", Value::make_f64(g_sound.ms_wait_sum / d));
        o->set("wait_max_ms", Value::make_f64(g_sound.ms_wait_max));
        o->set("offset_ms", Value::make_f64(g_sound.ms_sched_sum / d));
        o->set("offset_max_ms", Value::make_f64(g_sound.ms_sched_max));
        o->set("output_ms", Value::make_f64(g_sound.out_latency_ns / 1e6));
        o->set("total_ms", Value::make_f64(g_sound.ms_total_sum / d));
        o->set("total_max_ms", Value::make_f64(g_sound.ms_total_max));
        g_sound.ms_events = 0;
        g_sound.ms_wait_sum = g_sound.ms_wait_max = 0;
        g_sound.ms_sched_sum = g_sound.ms_sched_max = 0;
        g_sound.ms_total_sum = g_sound.ms_total_max = 0;
        if (g_sound.initialized) SND_UNLOCK();
        return m;
    });

    // ── SFX.LOAD id, filepath ───────────────────────────────────

    vm.register_native("SFX.LOAD", 2, 2, [](const std::vector<Value>& args) -> Value {
        g_sound.samples[(int)args[0].to_int()] = load_wav_file(args[1].as_string()->data, "SFX.LOAD");
        return Value::make_none();
    });

    // ── SFX.PLAY id ─────────────────────────────────────────────

    vm.register_native("SFX.PLAY", 1, 1, [](const std::vector<Value>& args) -> Value {
        int id = (int)args[0].to_int();
        if (g_sound.samples.find(id) == g_sound.samples.end()) return Value::make_none();
        ensure_sound("SOUND"); SND_LOCK();
        for (auto& ch : g_sound.sfx_channels) {
            if (!ch.active) {
                ch.sample_id = id; ch.position = 0; ch.active = true; ch.looping = false;
                break;
            }
        }
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── MUSIC.PLAY id, [loop] ───────────────────────────────────

    vm.register_native("MUSIC.PLAY", 1, 2, [](const std::vector<Value>& args) -> Value {
        int id = (int)args[0].to_int();
        bool loop = (args.size() >= 2) ? args[1].to_bool() : true;
        if (g_sound.samples.find(id) == g_sound.samples.end()) return Value::make_none();
        ensure_sound("SOUND"); SND_LOCK();
        // Stop current music
        if (g_sound.music_channel >= 0)
            g_sound.sfx_channels[g_sound.music_channel].active = false;
        for (int i = 0; i < MAX_SFX_CHANNELS; i++) {
            if (!g_sound.sfx_channels[i].active) {
                g_sound.sfx_channels[i] = {id, 0, true, loop};
                g_sound.music_channel = i;
                break;
            }
        }
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── MUSIC.STOP ──────────────────────────────────────────────

    vm.register_native("MUSIC.STOP", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        ensure_sound("SOUND"); SND_LOCK();
        if (g_sound.music_channel >= 0)
            g_sound.sfx_channels[g_sound.music_channel].active = false;
        g_sound.music_channel = -1;
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.SEQ layer, pattern$, waveform$ ────────────────────

    vm.register_native("SOUND.SEQ", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string pattern = args[1].as_string()->data;
        std::string wf = args[2].as_string()->data;
        std::transform(wf.begin(), wf.end(), wf.begin(), ::toupper);

        jdpat::NodeP pat;
        try { pat = jdpat::parse(pattern); }
        catch (const std::exception& e) {
            throw jdError(ErrCode::RUNTIME_ERROR, std::string("SOUND.SEQ: ") + e.what());
        }

        ensure_sound("SOUND"); SND_LOCK();
        bool idle = true;
        for (auto& l : g_sound.seq_layers)
            if (l.pat || l.has_pending || (l.is_linear && !l.events.empty())) idle = false;
        auto& layer = g_sound.seq_layers[t];
        if (layer.is_linear) {
            layer.events.clear();
            layer.is_linear = false;
            layer.looping = false;
        }
        layer.use_voice = (wf == "VOICE");
        if (!layer.use_voice) {
            g_sound.tracks[t].waveform = parse_waveform(wf);
        }
        // A playing layer switches at the next cycle; an empty one starts now,
        // and the first pattern of an idle sequencer starts a fresh cycle.
        // A switch SOUND.AT queued applies on its own frame, inside the cycle.
        if ((layer.pat || layer.has_pending) && g_sound.in_sched) {
            layer.pat = pat;
            layer.pending.reset();
            layer.has_pending = false;
            layer.events.clear();
            layer.built_cycle = INT64_MIN;
        } else if (layer.pat || layer.has_pending) {
            layer.pending = pat;
            layer.has_pending = true;
        } else {
            if (idle && !g_sound.in_sched) g_sound.reset_clock();
            layer.pat = pat;
            layer.events.clear();
            layer.built_cycle = INT64_MIN;
        }
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.EVENTS$(pattern$, [cycles], [first]) ──────────────
    // The events a pattern plays, one line each: "start duration note".

    vm.register_native("SOUND.EVENTS$", 1, 3, [](const std::vector<Value>& args) -> Value {
        std::string pattern = args[0].to_string();
        int64_t cycles = (args.size() >= 2) ? args[1].to_int() : 1;
        int64_t first = (args.size() >= 3) ? args[2].to_int() : 0;
        jdpat::NodeP pat;
        try { pat = jdpat::parse(pattern); }
        catch (const std::exception& e) {
            throw jdError(ErrCode::RUNTIME_ERROR, std::string("SOUND.EVENTS$: ") + e.what());
        }
        std::string out;
        char buf[64];
        for (int64_t c = first; c < first + cycles; c++) {
            for (auto& e : jdpat::query_cycle(pat, c)) {
                if (!out.empty()) out += '\n';
                std::snprintf(buf, sizeof buf, "%.6g %.6g ", (double)c + e.start, e.dur);
                out += buf;
                out += e.note;
                if (e.prob < 1.0f) {
                    std::snprintf(buf, sizeof buf, "?%.6g", e.prob);
                    out += buf;
                }
                if (e.pan >= 0.0f) {
                    std::snprintf(buf, sizeof buf, " pan=%.6g", e.pan);
                    out += buf;
                }
                if (e.gain != 1.0f) {
                    std::snprintf(buf, sizeof buf, " gain=%.6g", e.gain);
                    out += buf;
                }
                if (e.legato >= 0.0f) {
                    std::snprintf(buf, sizeof buf, " legato=%.6g", e.legato);
                    out += buf;
                }
            }
        }
        return Value::make_string(out);
    });

    // ── SOUND.NOTE pattern$, [loop] ──────────────────────────────
    // Plays a note pattern (Strudel-style). Supports parallel: < melody , bass >
    vm.register_native("SOUND.NOTE", 1, 3, [](const std::vector<Value>& args) -> Value {
        ensure_sound("SOUND");
        std::string pattern = args[0].as_string()->data;
        bool loop = (args.size() >= 2) ? args[1].to_bool() : false;
        bool debug = (args.size() >= 3) ? args[2].to_bool() : false;
        SND_LOCK();
        g_sound.parse_note_pattern(pattern, 0, loop);
        SND_UNLOCK();
        if (debug) {
            for (int t = 0; t < NUM_TRACKS; t++) {
                auto& layer = g_sound.seq_layers[t];
                if (layer.events.empty()) continue;
                fprintf(stderr, "Track %d: %d events, length=%.2f, linear=%d, loop=%d\n",
                    t, (int)layer.events.size(), layer.total_length, layer.is_linear, layer.looping);
                for (auto& ev : layer.events) {
                    fprintf(stderr, "  phase=%.6f dur=%.6f note=%s\n",
                        ev.start_phase, ev.duration, ev.note.c_str());
                }
            }
        }
        return Value::make_none();
    });

    vm.register_native("SOUND.STATS", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        Value r = Value::make_string(
            "triggers=" + std::to_string(g_sound.dbg_triggers) +
            " alloc_fail=" + std::to_string(g_sound.dbg_alloc_fail));
        g_sound.dbg_triggers = 0;
        g_sound.dbg_alloc_fail = 0;
        return r;
    });

    // ── SOUND.BPM bpm ───────────────────────────────────────────

    vm.register_native("SOUND.BPM", 1, 1, [](const std::vector<Value>& args) -> Value {
        g_sound.bpm = (float)args[0].to_double();
        for (auto& b : g_sound.buses)
            if (b.delay_beats > 0.0f && g_sound.bpm > 0.0f) b.delay_time = b.delay_beats * 60.0f / g_sound.bpm;
        return Value::make_none();
    });

    // ── Track effects ───────────────────────────────────────────

    vm.register_native("SOUND.GAIN", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].gain = (float)args[1].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.PAN", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].pan = (float)args[1].to_double(); return Value::make_none();
    });
    // SOUND.FILTER track, cutoff, [resonance], [mode$]
    // Two arguments keep the one-pole low-pass; a resonance or a mode
    // ("LP", "HP", "BP") selects the state-variable filter.
    vm.register_native("SOUND.FILTER", 2, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        auto& tp = g_sound.tracks[t];
        tp.filter_cutoff = (float)args[1].to_double();
        if (args.size() >= 3) {
            tp.filter_res = std::clamp((float)args[2].to_double(), 0.0f, 1.0f);
            tp.filter_mode = 1;
        }
        if (args.size() >= 4) {
            std::string m = args[3].to_string();
            std::transform(m.begin(), m.end(), m.begin(), ::toupper);
            if (m == "LP") tp.filter_mode = 1;
            else if (m == "HP") tp.filter_mode = 2;
            else if (m == "BP") tp.filter_mode = 3;
            else if (m == "LP1") tp.filter_mode = 0;
            else throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.FILTER: mode is LP, HP, BP or LP1, not " + m);
        }
        return Value::make_none();
    });

    // SOUND.FENV track, octaves, attack, decay, [sustain], [release]
    vm.register_native("SOUND.FENV", 4, 6, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        auto& tp = g_sound.tracks[t];
        tp.fenv_amount = (float)args[1].to_double();
        tp.fenv_attack = (float)args[2].to_double();
        tp.fenv_decay = (float)args[3].to_double();
        tp.fenv_sustain = (args.size() >= 5) ? (float)args[4].to_double() : 0.0f;
        tp.fenv_release = (args.size() >= 6) ? (float)args[5].to_double() : 0.1f;
        return Value::make_none();
    });

    // SOUND.MOD track, param$, shape$, [lo], [hi], [cycles], [offset]
    // shape$ "OFF" stops the modulation and restores the value it started from.
    vm.register_native("SOUND.MOD", 3, 7, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string pn = args[1].to_string(), sn = args[2].to_string();
        std::transform(pn.begin(), pn.end(), pn.begin(), ::toupper);
        std::transform(sn.begin(), sn.end(), sn.begin(), ::toupper);
        static const std::pair<const char*, ModShape> shapes[] = {
            {"OFF", ModShape::NONE}, {"SINE", ModShape::SINE}, {"COSINE", ModShape::COSINE},
            {"SAW", ModShape::SAW}, {"ISAW", ModShape::ISAW}, {"TRI", ModShape::TRI},
            {"SQUARE", ModShape::SQUARE}, {"RAND", ModShape::RAND}, {"PERLIN", ModShape::PERLIN}};
        int param = mod_param_from_name(pn);
        if (param < 0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MOD: unknown parameter " + pn +
                " (" + std::string(MOD_PARAM_NAMES) + ")");
        int shape = -1;
        for (auto& s : shapes) if (sn == s.first) shape = (int)s.second;
        if (shape < 0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MOD: unknown shape " + sn +
                " (SINE, COSINE, SAW, ISAW, TRI, SQUARE, RAND, PERLIN, OFF)");
        float cycles = (args.size() >= 6) ? (float)args[5].to_double() : 1.0f;
        if (cycles <= 0.0f)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MOD: cycles must be positive");

        SND_LOCK();
        auto& tp = g_sound.tracks[t];
        auto& ms = tp.mods[param];
        float* dst = mod_target(tp, param);
        if ((ModShape)shape == ModShape::NONE) {
            if (ms.shape != ModShape::NONE && dst) *dst = ms.base;
            ms.shape = ModShape::NONE;
        } else {
            if (ms.shape == ModShape::NONE && dst) ms.base = *dst;
            ms.shape = (ModShape)shape;
            ms.lo = (args.size() >= 4) ? (float)args[3].to_double() : 0.0f;
            ms.hi = (args.size() >= 5) ? (float)args[4].to_double() : 1.0f;
            ms.cycles = cycles;
            ms.offset = (args.size() >= 7) ? (float)args[6].to_double() : 0.0f;
            if (param == MP_RESONANCE && tp.filter_mode == 0) tp.filter_mode = 1;
        }
        SND_UNLOCK();
        return Value::make_none();
    });
    vm.register_native("SOUND.EQ", 4, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].eq_low = (float)args[1].to_double();
        g_sound.tracks[t].eq_mid = (float)args[2].to_double();
        g_sound.tracks[t].eq_high = (float)args[3].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.LFO", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].lfo_freq = (float)args[1].to_double();
        g_sound.tracks[t].lfo_depth = (float)args[2].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.FM", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].fm_amount = (float)args[1].to_double();
        g_sound.tracks[t].fm_ratio = (float)args[2].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.UNISON", 4, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].unison_voices = std::clamp((int)args[1].to_int(), 1, 16);
        g_sound.tracks[t].unison_detune = (float)args[2].to_double();
        g_sound.tracks[t].unison_spread = (float)args[3].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.BITCRUSH", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].crush_bits = (float)args[1].to_double();
        g_sound.tracks[t].crush_rate = (float)args[2].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.RINGMOD", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].ring_freq = (float)args[1].to_double();
        g_sound.tracks[t].ring_mix = (float)args[2].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.REVERBSEND", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].reverb_send = (float)args[1].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.DELAYSEND", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[t].delay_send = (float)args[1].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.SIDECHAIN", 3, 3, [](const std::vector<Value>& args) -> Value {
        int target = (int)args[0].to_int(); if (target < 0 || target >= NUM_TRACKS) return Value::make_none();
        g_sound.tracks[target].sidechain_source = (int)args[1].to_int();
        g_sound.tracks[target].sidechain_amount = (float)args[2].to_double(); return Value::make_none();
    });
    vm.register_native("SOUND.SCALE", 3, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string root = args[1].to_string();
        std::transform(root.begin(), root.end(), root.begin(), ::toupper);
        int midi = note_name_to_midi(root);
        std::string mode = args[2].to_string();
        std::transform(mode.begin(), mode.end(), mode.begin(), ::toupper);
        auto sit = g_scales.find(mode);
        if (g_sound.initialized) SND_LOCK();
        if (midi >= 0) g_sound.tracks[t].scale_root_midi = midi;
        if (sit != g_scales.end()) g_sound.tracks[t].scale_intervals = sit->second;
        if (g_sound.initialized) SND_UNLOCK();
        return Value::make_none();
    });

    vm.register_native("SOUND.FORMANT", 3, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        float pos = 0.0f;
        try { pos = vowel_position(args[1].to_string()); }
        catch (const std::exception& e) { throw jdError(ErrCode::RUNTIME_ERROR, std::string("SOUND.FORMANT: ") + e.what()); }
        SND_LOCK();
        auto& tp = g_sound.tracks[t];
        tp.formant_vowel = pos;
        tp.formant_mix = std::clamp((float)args[2].to_double(), 0.0f, 1.0f);
        tp.formant_breath = args.size() > 3 ? std::clamp((float)args[3].to_double(), 0.0f, 1.0f) : 0.0f;
        tp.mods[MP_VOWEL].base = pos;
        SND_UNLOCK();
        return Value::make_none();
    });
    // ── SOUND.SING track, lyric$ ─────────────────────────────
    // Queues syllables for the track to sing, one on each note it plays,
    // through a vocoder on its own oscillator; "" stops the singing.
    vm.register_native("SOUND.SING", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string text = args[1].to_string();
        std::vector<jdsing::Syllable> syls;
        try { syls = jdsing::parse_lyric(text); jdsing::tables(); }
        catch (const std::exception& e) { throw jdError(ErrCode::RUNTIME_ERROR, std::string("SOUND.SING: ") + e.what()); }
        SND_LOCK();
        auto& tp = g_sound.tracks[t];
        if (syls.empty()) {
            tp.sing = false;
            tp.lyric.clear();
            tp.lyric_at = 0;
        } else {
            if (tp.lyric_at > 0) {
                tp.lyric.erase(tp.lyric.begin(), tp.lyric.begin() + (std::ptrdiff_t)tp.lyric_at);
                tp.lyric_at = 0;
            }
            tp.lyric.insert(tp.lyric.end(), syls.begin(), syls.end());
            tp.sing = true;
        }
        SND_UNLOCK();
        return Value::make_none();
    });
    // How many syllables the track has started singing
    vm.register_native("SOUND.SUNG", 1, 1, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_i64(0);
        SND_LOCK();
        int64_t n = g_sound.tracks[t].sung_count;
        SND_UNLOCK();
        return Value::make_i64(n);
    });
    // The sound the track sings this moment ("a", "m", "s", ...), "" in silence
    vm.register_native("SOUND.SUNG$", 1, 1, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_string("");
        std::string name;
        SND_LOCK();
        int vi = g_sound.tracks[t].sung_voice;
        if (vi >= 0 && vi < MAX_VOICES) {
            const Voice& v = g_sound.voices[vi];
            if (v.track == t && v.sing.on && v.env.state != EnvState::OFF && v.delay_frames <= 0 && v.sing.cur >= 0)
                name = jdsing::PHONES[v.sing.cur].name;
        }
        SND_UNLOCK();
        return Value::make_string(name);
    });
    vm.register_native("SOUND.GLIDE", 2, 3, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string mode = args.size() > 2 ? args[2].to_string() : "ALL";
        std::transform(mode.begin(), mode.end(), mode.begin(), ::toupper);
        if (mode != "ALL" && mode != "SLIDE")
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.GLIDE: mode is ALL or SLIDE");
        SND_LOCK();
        g_sound.tracks[t].glide_time = std::max(0.0f, (float)args[1].to_double() / 1000.0f);
        g_sound.tracks[t].glide_marked = mode == "SLIDE";
        SND_UNLOCK();
        return Value::make_none();
    });
    vm.register_native("SOUND.OSC2", 2, 5, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        std::string w = args[1].to_string();
        std::transform(w.begin(), w.end(), w.begin(), ::toupper);
        bool off = w == "OFF";
        if (!off && w != "SINE" && w != "SAW" && w != "SQUARE" && w != "TRIANGLE" && w != "NOISE")
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.OSC2: wave is SINE, SAW, SQUARE, TRIANGLE, NOISE or OFF");
        float semis = args.size() > 2 ? (float)args[2].to_double() : 0.0f;
        float mix = args.size() > 3 ? std::clamp((float)args[3].to_double(), 0.0f, 1.0f) : 0.5f;
        float cents = args.size() > 4 ? (float)args[4].to_double() : 0.0f;
        SND_LOCK();
        auto& tp = g_sound.tracks[t];
        tp.osc2_mix = off ? 0.0f : mix;
        if (!off) {
            tp.osc2_wave = parse_waveform(w);
            tp.osc2_ratio = std::exp2((semis + cents / 100.0f) / 12.0f);
        }
        SND_UNLOCK();
        return Value::make_none();
    });
    vm.register_native("SOUND.CHORUS", 2, 4, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        SND_LOCK();
        auto& tp = g_sound.tracks[t];
        tp.chorus_mix = std::clamp((float)args[1].to_double(), 0.0f, 1.0f);
        if (args.size() > 2) tp.chorus_rate = std::clamp((float)args[2].to_double(), 0.01f, 10.0f);
        if (args.size() > 3) tp.chorus_depth = std::clamp((float)args[3].to_double(), 0.0f, 12.0f);
        SND_UNLOCK();
        return Value::make_none();
    });
    vm.register_native("SOUND.WIDTH", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int(); if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        SND_LOCK();
        g_sound.tracks[t].width = std::clamp((float)args[1].to_double(), 0.0f, 2.0f);
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── Global effects ──────────────────────────────────────────

    // Orbit of the optional last argument of SOUND.DELAY / SOUND.REVERB,
    // with its bus ready to use
    static auto bus_arg = [](const std::vector<Value>& args, size_t i, const char* fn) -> FxBus& {
        int o = args.size() > i ? (int)args[i].to_int() : 0;
        if (o < 0 || o >= NUM_ORBITS)
            throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": orbit is 0 to " + std::to_string(NUM_ORBITS - 1));
        g_sound.buses[o].prepare(0.0f);
        return g_sound.buses[o];
    };
    vm.register_native("SOUND.DELAY", 4, 6, [](const std::vector<Value>& args) -> Value {
        float beats = -1.0f;
        if (args[1].type == ValueType::STRING) {
            beats = note_value_beats(args[1].to_string());
            if (beats <= 0.0f)
                throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.DELAY: time is ms or a note value like 1/8, 1/8. or 1/8t");
        }
        SND_LOCK();
        FxBus* b = nullptr;
        try { b = &bus_arg(args, 4, "SOUND.DELAY"); } catch (...) { SND_UNLOCK(); throw; }
        b->delay_active = args[0].to_bool();
        b->delay_beats = beats;
        b->delay_pingpong = args.size() > 5 && args[5].to_bool();
        if (beats > 0.0f) b->delay_time = beats * 60.0f / std::max(1.0f, g_sound.bpm);
        else b->delay_time = (float)args[1].to_double() / 1000.0f;  // ms to sec
        b->delay_feedback = (float)args[2].to_double();
        b->delay_mix = (float)args[3].to_double();
        SND_UNLOCK();
        return Value::make_none();
    });
    vm.register_native("SOUND.REVERB", 4, 5, [](const std::vector<Value>& args) -> Value {
        SND_LOCK();
        FxBus* b = nullptr;
        try { b = &bus_arg(args, 4, "SOUND.REVERB"); } catch (...) { SND_UNLOCK(); throw; }
        b->reverb.room_size = std::min((float)args[0].to_double(), 0.98f);
        b->reverb.damping = (float)args[1].to_double();
        b->reverb.width = (float)args[2].to_double();
        b->reverb.wet = (float)args[3].to_double();
        SND_UNLOCK();
        return Value::make_none();
    });
    // ── SOUND.CYCLE() -> the sequencer clock, in cycles ─────────

    vm.register_native("SOUND.CYCLE", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        if (!g_sound.initialized) return Value::make_f64(0.0);
        SND_LOCK();
        double c = g_sound.seq_time;
        SND_UNLOCK();
        return Value::make_f64(c);
    });

    // ── SOUND.CLOCK() -> {CYCLE, T, CPS} ─────────────────────────
    // Cycle CYCLE leaves the speaker at T (nanoseconds on the clock of
    // NODE.TIME), device latency included; later cycles follow at CPS
    // cycles per second.

    vm.register_native("SOUND.CLOCK", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        double c = 0.0, cps = 120.0 / 240.0;
        int64_t t = SoundSystem::steady_ns();
        if (g_sound.initialized) {
            SND_LOCK();
            cps = g_sound.bpm / 240.0;
            if (g_sound.clock_ns != 0) {
                c = g_sound.clock_cycle;
                t = g_sound.clock_ns;
            } else {
                c = g_sound.seq_time;
            }
            SND_UNLOCK();
        }
        Value r = Value::make_object();
        r.as_object()->lower_keys = true;
        r.as_object()->set("cycle", Value::make_f64(c));
        r.as_object()->set("t", Value::make_i64(t));
        r.as_object()->set("cps", Value::make_f64(cps));
        return r;
    });

    // ── SOUND.NUDGE track, ms ───────────────────────────────────
    // Starts every note of the track ms milliseconds late (0 to 1000).

    vm.register_native("SOUND.NUDGE", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        double ms = args[1].to_double();
        if (ms < 0 || ms > 1000)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.NUDGE: ms is 0 to 1000");
        SND_LOCK();
        g_sound.tracks[t].nudge = (float)(ms / 1000.0);
        SND_UNLOCK();
        return Value::make_none();
    });

    vm.register_native("SOUND.ORBIT", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS) return Value::make_none();
        int o = (int)args[1].to_int();
        if (o < 0 || o >= NUM_ORBITS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.ORBIT: orbit is 0 to " + std::to_string(NUM_ORBITS - 1));
        SND_LOCK();
        g_sound.buses[o].prepare(0.0f);
        g_sound.tracks[t].orbit = o;
        SND_UNLOCK();
        return Value::make_none();
    });
    vm.register_native("SOUND.COMPRESSOR", 5, 5, [](const std::vector<Value>& args) -> Value {
        g_sound.compressor.threshold = (float)args[0].to_double();
        g_sound.compressor.ratio = (float)args[1].to_double();
        g_sound.compressor.attack_ms = (float)args[2].to_double();
        g_sound.compressor.release_ms = (float)args[3].to_double();
        g_sound.compressor.makeup = (float)args[4].to_double();
        g_sound.compressor_active = true;
        return Value::make_none();
    });
    // ── SOUND.LIMITER [ceiling_db [, drive_db [, release_ms]]] ──
    vm.register_native("SOUND.LIMITER", 0, 3, [](const std::vector<Value>& args) -> Value {
        if (args.empty()) { g_sound.limiter_active = false; return Value::make_none(); }
        double ceil_db = args[0].to_double();
        double drive_db = args.size() > 1 ? args[1].to_double() : 0.0;
        double rel = args.size() > 2 ? args[2].to_double() : 80.0;
        if (ceil_db > 0.0 || ceil_db < -24.0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.LIMITER: ceiling is -24 to 0 dB");
        if (drive_db < -24.0 || drive_db > 24.0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.LIMITER: drive is -24 to 24 dB");
        if (rel < 1.0 || rel > 2000.0)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.LIMITER: release is 1 to 2000 ms");
        SND_LOCK();
        if (!g_sound.limiter_active) g_sound.limiter.clear();
        g_sound.limiter.ceiling = (float)std::pow(10.0, ceil_db / 20.0);
        g_sound.limiter.drive = (float)std::pow(10.0, drive_db / 20.0);
        g_sound.limiter.release_ms = (float)rel;
        g_sound.limiter_active = true;
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.LOUDNESS([reset]) - map of the output's loudness ──
    vm.register_native("SOUND.LOUDNESS", 0, 1, [](const std::vector<Value>& args) -> Value {
        Value r = Value::make_object();
        r.as_object()->lower_keys = true;
        auto* o = r.as_object();
        SND_LOCK();
        auto& m = g_sound.meter;
        o->set("integrated", Value::make_f64(m.integrated()));
        o->set("momentary", Value::make_f64(m.momentary()));
        o->set("short", Value::make_f64(m.short_term()));
        o->set("short_max", Value::make_f64(m.short_max()));
        o->set("peak", Value::make_f64(m.peak > 1e-6f ? 20.0 * std::log10(m.peak) : -120.0));
        o->set("reduction", Value::make_f64(g_sound.limiter_active
            ? 20.0 * std::log10(std::max(1e-6f, g_sound.limiter.reduction)) : 0.0));
        o->set("reduction_max", Value::make_f64(g_sound.limiter_active
            ? 20.0 * std::log10(std::max(1e-6f, g_sound.limiter.min_gain)) : 0.0));
        o->set("seconds", Value::make_f64(m.steps.size() / 10.0));
        if (!args.empty() && args[0].to_bool()) { m.clear(); g_sound.limiter.min_gain = 1.0f; }
        SND_UNLOCK();
        return r;
    });

    vm.register_native("SOUND.DISTORTION", 1, 1, [](const std::vector<Value>& args) -> Value {
        g_sound.distortion_amount = (float)args[0].to_double(); return Value::make_none();
    });

    // ── SOUND.RENDER(frames) - pull interleaved stereo samples ──
    //
    // Renders the next `frames` stereo frames of the live sequencer and
    // returns them as a flat array [L0, R0, L1, R1, ...]. For embed hosts
    // that own the audio device (e.g. feeding a Godot AudioStreamGenerator).

    vm.register_native("SOUND.RENDER", 1, 1, [](const std::vector<Value>& args) -> Value {
        int frames = (int)args[0].to_int();
        Value r = Value::make_array();
        if (frames <= 0 || !g_sound.initialized) return r;
        std::vector<float> buf((size_t)frames * 2, 0.0f);
        SND_LOCK();
        SoundSystem::render_frames(&g_sound, buf.data(), frames);
        SND_UNLOCK();
        r.as_array()->elements.reserve(buf.size());
        for (float f : buf)
            r.as_array()->elements.push_back(Value::make_f64(f));
        return r;
    });

    // ── SOUND.GET_WAVE / SOUND.GET_BUS_WAVE ─────────────────────

    // The last 1024 output samples of a ring, oldest first.
    static auto ring_array = [](const std::vector<float>& ring) -> Value {
        Value r = Value::make_array();
        if (!g_sound.initialized || ring.empty()) return r;
        SND_LOCK();
        size_t n = ring.size(), w = g_sound.wave_pos % n;
        auto& el = r.as_array()->elements;
        el.reserve(n);
        for (size_t i = 0; i < n; i++) el.push_back(Value::make_f64(ring[(w + i) % n]));
        SND_UNLOCK();
        return r;
    };
    vm.register_native("SOUND.GET_WAVE", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        return ring_array(g_sound.wave_buffer);
    });
    vm.register_native("SOUND.GET_BUS_WAVE", 1, 1, [](const std::vector<Value>& args) -> Value {
        int bus = (int)args[0].to_int();
        return ring_array(bus == 0 ? g_sound.reverb_bus_wave : g_sound.delay_bus_wave);
    });

    // ── SOUND.DEBUG ──────────────────────────────────────────────

    vm.register_native("SOUND.DEBUG", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        Value r = Value::make_object();
        r.as_object()->set("initialized", Value::make_bool(g_sound.initialized));
#ifdef GFX
        r.as_object()->set("stream", Value::make_bool(g_sound.stream != nullptr));
#endif
        // Count active voices
        int active = 0;
        for (auto& v : g_sound.voices)
            if (v.env.state != EnvState::OFF) active++;
        r.as_object()->set("active_voices", Value::make_i64(active));
        // Check if callback was ever called (by checking if wave_buffer has data)
        float max_sample = 0;
        // Generate a quick test: manually run generate_voice for voice 0
        for (int i = 0; i < MAX_VOICES; i++) {
            auto& v = g_sound.voices[i];
            if (v.env.state != EnvState::OFF) {
                float l, r2;
                g_sound.generate_voice(v, l, r2);
                max_sample = std::max(max_sample, std::max(std::abs(l), std::abs(r2)));
            }
        }
        r.as_object()->set("max_sample", Value::make_f64(max_sample));
        return r;
    });

    // ── SOUND.RESET / SOUND.SHUTDOWN ────────────────────────────

    vm.register_native("SOUND.RESET", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        if (!g_sound.initialized) return Value::make_none();
        ensure_sound("SOUND"); SND_LOCK();
        for (auto& v : g_sound.voices) v.env.state = EnvState::OFF;
        for (auto& ch : g_sound.sfx_channels) ch.active = false;
        g_sound.zones.clear();
        g_sound.ccmaps.clear();
        g_sound.mm_slots.clear();
        std::memset(g_sound.mm_on, 0, sizeof(g_sound.mm_on));
        std::memset(g_sound.mm_cc, 0, sizeof(g_sound.mm_cc));
        g_sound.mm_after = g_sound.mm_vel = g_sound.mm_note = g_sound.mm_rand = 0.0f;
        g_sound.mm_lfo_phase[0] = g_sound.mm_lfo_phase[1] = 0.0;
        g_sound.mm_lfo_rate[0] = 1.0f; g_sound.mm_lfo_rate[1] = 0.25f;
        g_sound.mm_lfo_shape[0] = ModShape::SINE; g_sound.mm_lfo_shape[1] = ModShape::TRI;
        g_sound.all_keys.held.clear();
        g_sound.all_keys.voice = -1;
        g_sound.last_note = -1; g_sound.last_vel = 0; g_sound.last_ch = 0; g_sound.note_count = 0;
        for (bool& s : g_sound.sustain_on) s = false;
        {
            std::lock_guard<std::mutex> lk(g_sound.midi_mtx);
            g_sound.midi_in.clear();
        }
        for (auto& l : g_sound.seq_layers) {
            l.events.clear(); l.active_voice_idx = -1;
            l.is_linear = false; l.looping = false;
            l.linear_cursor = 0; l.total_length = 1.0f;
            l.pat.reset(); l.pending.reset(); l.has_pending = false;
            l.built_cycle = INT64_MIN;
        }
        g_sound.stop_recording();
        g_sound.reset_clock();
        g_sound.sched.clear();
        g_sound.sched_at = -1.0;
        g_sound.sched_hold = false;
        for (int t = 0; t < NUM_TRACKS; t++) { g_sound.muted[t] = false; g_sound.track_peak[t] = 0.0f; }
        g_sound.distortion_amount = 0;
        g_sound.compressor_active = false;
        g_sound.limiter_active = false;
        g_sound.meter.clear();
        g_sound.limiter.clear();
        g_sound.master_fixed = false;
        g_sound.master_headroom = 0.5f;
        for (auto& b : g_sound.buses) {
            b.delay_active = false;
            b.delay_beats = -1.0f;
            b.delay_pingpong = false;
            b.reverb.wet = 0;
            std::fill(b.delay_buffer.begin(), b.delay_buffer.end(), 0.0f);
        }
        for (int t = 0; t < NUM_TRACKS; t++) g_sound.tracks[t] = TrackParams{};
        SND_UNLOCK();
        return Value::make_none();
    });

    vm.register_native("SOUND.SHUTDOWN", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        sound_shutdown();
        return Value::make_none();
    });

    // ── SOUND.AT [cycle] / SOUND.PENDING() ──────────────────────
    // After SOUND.AT c, the track and mix commands below are queued and
    // the mixer applies them on the frame the clock reaches cycle c.
    // SOUND.AT with no argument or a negative one applies them at once.

    vm.register_native("SOUND.AT", 0, 1, [](const std::vector<Value>& args) -> Value {
        g_sound.sched_at = args.empty() ? -1.0 : args[0].to_double();
        if (g_sound.sched_at < 0 && g_sound.sched_hold) {
            SND_LOCK();
            g_sound.sched_hold = false;
            SND_UNLOCK();
        }
        return Value::make_none();
    });

    // ── SOUND.RECORD [path$] ────────────────────────────────────
    // Writes everything the mixer puts out from now on into a 16-bit
    // stereo WAV; no argument or "" finishes the file.

    vm.register_native("SOUND.RECORD", 0, 1, [](const std::vector<Value>& args) -> Value {
        ensure_sound("SOUND.RECORD");
        std::string path = args.empty() ? "" : args[0].to_string();
        SND_LOCK();
        g_sound.stop_recording();
        bool failed = false;
        if (!path.empty()) {
            g_sound.rec_file = fopen(path.c_str(), "wb");
            if (g_sound.rec_file) {
                g_sound.rec_frames = 0;
                g_sound.write_wav_header();
            } else {
                failed = true;
            }
        }
        SND_UNLOCK();
        if (failed) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.RECORD: cannot write " + path);
        return Value::make_none();
    });

    // ── SOUND.SEEK [cycle] ──────────────────────────────────────
    // Moves the clock to `cycle` (no argument: leaves it where it is) and
    // drops the queue. Commands sent after it are held, also those for
    // cycles already passed, until SOUND.AT with no argument; the mixer
    // then applies the passed ones at once.
    vm.register_native("SOUND.SEEK", 0, 1, [](const std::vector<Value>& args) -> Value {
        ensure_sound("SOUND.SEEK");
        double c = args.empty() ? -1.0 : args[0].to_double();
        if (!args.empty() && c < 0) throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.SEEK: cycle is 0 or above");
        SND_LOCK();
        g_sound.sched.clear();
        g_sound.sched_hold = true;
        if (c >= 0) {
            g_sound.seq_time = c;
            g_sound.seq_base = c;
            g_sound.seq_frames = 0;
            g_sound.seq_bpm = g_sound.bpm;
            for (auto& l : g_sound.seq_layers) l.built_cycle = INT64_MIN;
            for (auto& v : g_sound.voices)
                if (v.env.state != EnvState::OFF) { v.env.gate_off(); v.seq_controlled = false; }
            g_sound.set_anchor();
        }
        SND_UNLOCK();
        return Value::make_none();
    });

    // ── SOUND.MUTE track, flag / SOUND.LEVELS() ─────────────────
    vm.register_native("SOUND.MUTE", 2, 2, [](const std::vector<Value>& args) -> Value {
        int t = (int)args[0].to_int();
        if (t < 0 || t >= NUM_TRACKS)
            throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.MUTE: track is 0 to " + std::to_string(NUM_TRACKS - 1));
        g_sound.muted[t] = args[1].to_bool();
        return Value::make_none();
    });
    // The highest level each track reached since the last call
    vm.register_native("SOUND.LEVELS", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        Value r = Value::make_array();
        auto& el = r.as_array()->elements;
        SND_LOCK();
        for (int t = 0; t < NUM_TRACKS; t++) {
            el.push_back(Value::make_f64(g_sound.track_peak[t]));
            g_sound.track_peak[t] = 0.0f;
        }
        SND_UNLOCK();
        return r;
    });

    vm.register_native("SOUND.PENDING", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        if (!g_sound.initialized) return Value::make_i64(0);
        SND_LOCK();
        int64_t n = (int64_t)g_sound.sched.size();
        SND_UNLOCK();
        return Value::make_i64(n);
    });

    static const char* const schedulable[] = {
        "SOUND.SEQ", "SOUND.NOTE", "SOUND.VOICE", "SOUND.BPM", "SOUND.GAIN",
        "SOUND.PAN", "SOUND.FILTER", "SOUND.FENV", "SOUND.MOD", "SOUND.EQ",
        "SOUND.LFO", "SOUND.FM", "SOUND.UNISON", "SOUND.BITCRUSH",
        "SOUND.RINGMOD", "SOUND.REVERBSEND", "SOUND.DELAYSEND",
        "SOUND.SIDECHAIN", "SOUND.SCALE", "SOUND.DELAY", "SOUND.REVERB",
        "SOUND.NUDGE", "SOUND.ORBIT", "SOUND.COMPRESSOR", "SOUND.DISTORTION",
        "SOUND.MASTER", "SOUND.FORMANT", "SOUND.GLIDE", "SOUND.CHORUS", "SOUND.WIDTH", "SOUND.OSC2",
        "SOUND.SING"};
    for (const char* name : schedulable) {
        const VM::NativeEntry* e = vm.native_find(name);
        if (!e) continue;
        VM::NativeFunc raw = e->fn;
        int lo = e->min_args, hi = e->max_args;
        std::string nm = name;
        vm.register_native(name, lo, hi, [raw, nm](const std::vector<Value>& args) -> Value {
            if (g_sound.sched_at < 0 || !g_sound.initialized) return raw(args);
            if (nm == "SOUND.SEQ" && args.size() > 1) {
                try { jdpat::parse(args[1].to_string()); }
                catch (const std::exception& ex) {
                    throw jdError(ErrCode::RUNTIME_ERROR, std::string("SOUND.SEQ: ") + ex.what());
                }
            }
            std::vector<Value> copy;
            for (auto& a : args) {
                if (a.type == ValueType::ARRAY || a.type == ValueType::OBJECT || a.type == ValueType::TENSOR)
                    throw jdError(ErrCode::RUNTIME_ERROR, "SOUND.AT: " + nm + " takes no array or map while scheduling");
                copy.push_back(a.type == ValueType::STRING ? Value::make_string(a.to_string()) : a);
            }
            SND_LOCK();
            bool later = g_sound.sched_hold || g_sound.sched_at > g_sound.seq_time + 1e-9;
            if (later)
                g_sound.sched.push_back({g_sound.sched_at, g_sound.sched_order++, nm, raw, std::move(copy)});
            SND_UNLOCK();
            return later ? Value::make_none() : raw(args);
        });
    }
}

#endif // GFX
