#pragma once
#ifdef OPENGL
// Pictures as rows of four floats a pixel (red, green, blue, alpha, 0 to 1),
// and what SCENE.PICTURE makes of them. No GL and no files.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace scene {

struct Pixels {
    int width = 0, height = 0;
    std::vector<float> data;  // the top row first

    Pixels(int w, int h) : width(w), height(h), data((size_t)w * (size_t)h * 4u) {}
    float* at(int x, int y) { return data.data() + ((size_t)y * (size_t)width + (size_t)x) * 4u; }
    const float* at(int x, int y) const { return data.data() + ((size_t)y * (size_t)width + (size_t)x) * 4u; }
};

inline int place_in(int at, int size, bool wrap) {
    if (!wrap) return std::max(0, std::min(size - 1, at));
    at %= size;
    return at < 0 ? at + size : at;
}

// The colours times their alpha, so a clear pixel brings no colour into a mean, and back.
inline void multiply_alpha(Pixels& p) {
    for (size_t i = 0; i < p.data.size(); i += 4)
        for (int c = 0; c < 3; c++) p.data[i + c] *= p.data[i + 3];
}
inline void divide_alpha(Pixels& p) {
    for (size_t i = 0; i < p.data.size(); i += 4)
        for (int c = 0; c < 3; c++) p.data[i + c] = p.data[i + 3] > 0 ? p.data[i + c] / p.data[i + 3] : 0.0f;
}

// One axis of a new size: a tent as wide as a new pixel, or as an old one
// when the picture grows. `wrap` takes what lies past an edge from the other side.
inline Pixels resized_along(const Pixels& from, bool across, int size, bool wrap) {
    const int old_size = across ? from.width : from.height;
    Pixels to(across ? size : from.width, across ? from.height : size);
    const double scale = (double)old_size / size, reach = std::max(1.0, scale);
    for (int n = 0; n < size; n++) {
        const double middle = (n + 0.5) * scale - 0.5;
        const int first = (int)std::ceil(middle - reach), last = (int)std::floor(middle + reach);
        std::vector<float> share;
        double sum = 0;
        for (int k = first; k <= last; k++) {
            const double s = std::max(0.0, 1.0 - std::fabs(k - middle) / reach);
            share.push_back((float)s);
            sum += s;
        }
        for (float& s : share) s = (float)(s / sum);
        const int lines = across ? from.height : from.width;
        for (int line = 0; line < lines; line++) {
            float* out = across ? to.at(n, line) : to.at(line, n);
            for (int c = 0; c < 4; c++) out[c] = 0;
            for (int k = first; k <= last; k++) {
                const int held = place_in(k, old_size, wrap);
                const float* in = across ? from.at(held, line) : from.at(line, held);
                for (int c = 0; c < 4; c++) out[c] += in[c] * share[(size_t)(k - first)];
            }
        }
    }
    return to;
}

inline Pixels resized(Pixels from, int width, int height, bool wrap) {
    if (from.width == width && from.height == height) return from;
    multiply_alpha(from);
    if (from.width != width) from = resized_along(from, true, width, wrap);
    if (from.height != height) from = resized_along(from, false, height, wrap);
    divide_alpha(from);
    return from;
}

// The picture without its last `margin` columns or rows, which fade into the
// first ones: what follows the last line kept is what the first line shows.
inline Pixels joined_along(const Pixels& from, bool across, int margin) {
    const int size = (across ? from.width : from.height) - margin;
    Pixels to(across ? size : from.width, across ? from.height : size);
    const int lines = across ? from.height : from.width;
    for (int n = 0; n < size; n++) {
        const float t = n < margin ? (float)n / (float)margin : 1.0f;
        const float share = t * t * (3.0f - 2.0f * t);
        for (int line = 0; line < lines; line++) {
            const float* here = across ? from.at(n, line) : from.at(line, n);
            float* out = across ? to.at(n, line) : to.at(line, n);
            for (int c = 0; c < 4; c++) out[c] = here[c];
            if (n >= margin) continue;
            const float* past = across ? from.at(size + n, line) : from.at(line, size + n);
            for (int c = 0; c < 4; c++) out[c] = here[c] * share + past[c] * (1.0f - share);
        }
    }
    return to;
}

// A picture of the same size that repeats without a seam. `blend` is the part
// of each side that fades.
inline Pixels tile_of(Pixels from, double blend) {
    const int width = from.width, height = from.height;
    multiply_alpha(from);
    const int mx = std::min(width / 2, std::max(1, (int)std::lround(width * blend)));
    const int my = std::min(height / 2, std::max(1, (int)std::lround(height * blend)));
    if (mx > 0) from = joined_along(from, true, mx);
    if (my > 0) from = joined_along(from, false, my);
    if (from.width != width) from = resized_along(from, true, width, true);
    if (from.height != height) from = resized_along(from, false, height, true);
    divide_alpha(from);
    return from;
}

inline std::vector<float> brightness_of(const Pixels& p) {
    std::vector<float> out(p.data.size() / 4);
    for (size_t i = 0; i < out.size(); i++)
        out[i] = 0.299f * p.data[i * 4] + 0.587f * p.data[i * 4 + 1] + 0.114f * p.data[i * 4 + 2];
    return out;
}

// The directions of a relief whose height is the brightness; white stands
// `depth` widths of the picture above black.
inline Pixels normals_of(const Pixels& from, double depth, bool wrap) {
    const int w = from.width, h = from.height;
    const std::vector<float> tall = brightness_of(from);
    const auto height = [&](int x, int y) {
        return (double)tall[(size_t)place_in(y, h, wrap) * (size_t)w + (size_t)place_in(x, w, wrap)];
    };
    Pixels to(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const double right = height(x + 1, y - 1) + 2 * height(x + 1, y) + height(x + 1, y + 1);
            const double left = height(x - 1, y - 1) + 2 * height(x - 1, y) + height(x - 1, y + 1);
            const double up = height(x - 1, y - 1) + 2 * height(x, y - 1) + height(x + 1, y - 1);
            const double down = height(x - 1, y + 1) + 2 * height(x, y + 1) + height(x + 1, y + 1);
            const double nx = (left - right) / 8 * depth * w, ny = (down - up) / 8 * depth * w;
            const double unit = 1 / std::sqrt(nx * nx + ny * ny + 1);
            float* out = to.at(x, y);
            out[0] = (float)(nx * unit * 0.5 + 0.5);
            out[1] = (float)(ny * unit * 0.5 + 0.5);
            out[2] = (float)(unit * 0.5 + 0.5);
            out[3] = 1;
        }
    return to;
}

// Grey: `low` where the picture is brightest, `high` where it is darkest.
inline Pixels roughness_of(const Pixels& from, double low, double high) {
    const std::vector<float> light = brightness_of(from);
    const auto ends = std::minmax_element(light.begin(), light.end());
    const double darkest = *ends.first, span = *ends.second - darkest;
    Pixels to(from.width, from.height);
    for (size_t i = 0; i < light.size(); i++) {
        const double part = span > 0 ? (light[i] - darkest) / span : 0.5;
        const float v = (float)(high + (low - high) * part);
        to.data[i * 4] = to.data[i * 4 + 1] = to.data[i * 4 + 2] = v;
        to.data[i * 4 + 3] = 1;
    }
    return to;
}

// The mean of the 2 * radius + 1 values around each one, along rows or columns.
inline void smooth_along(std::vector<float>& v, int w, int h, bool across, int radius, bool wrap) {
    const int size = across ? w : h, lines = across ? h : w;
    const size_t step = across ? 1 : (size_t)w;
    std::vector<float> line((size_t)size);
    for (int n = 0; n < lines; n++) {
        float* first = v.data() + (across ? (size_t)n * (size_t)w : (size_t)n);
        for (int i = 0; i < size; i++) line[(size_t)i] = first[(size_t)i * step];
        double sum = 0;
        for (int k = -radius; k <= radius; k++) sum += line[(size_t)place_in(k, size, wrap)];
        for (int i = 0; i < size; i++) {
            first[(size_t)i * step] = (float)(sum / (2 * radius + 1));
            sum += line[(size_t)place_in(i + radius + 1, size, wrap)] - line[(size_t)place_in(i - radius, size, wrap)];
        }
    }
}

// How open each place of the relief is: 1, less where the brightness lies below
// the mean around it. `alone` answers that as grey, else it darkens the colours.
inline Pixels occlusion_of(const Pixels& from, int radius, double strength, bool alone, bool wrap) {
    const std::vector<float> tall = brightness_of(from);
    std::vector<float> around = tall;
    for (int turn = 0; turn < 2; turn++) {
        smooth_along(around, from.width, from.height, true, radius, wrap);
        smooth_along(around, from.width, from.height, false, radius, wrap);
    }
    Pixels to = from;
    for (size_t i = 0; i < tall.size(); i++) {
        const double below = std::max(0.0, (double)around[i] - tall[i]);
        const float open = (float)std::max(0.0, 1.0 - 2.0 * strength * below);
        for (int c = 0; c < 3; c++) to.data[i * 4 + c] = alone ? open : from.data[i * 4 + c] * open;
        if (alone) to.data[i * 4 + 3] = 1;
    }
    return to;
}

}  // namespace scene
#endif
