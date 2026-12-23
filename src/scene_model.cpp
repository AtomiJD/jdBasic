#ifdef OPENGL
#include "scene_model.h"
#include "scene_font.h"
#include <map>
#include <set>
#include <stdexcept>
#include "errors.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace scene {

namespace {

const double kTwoPi = 6.283185307179586476925286766559;
const size_t kMostCorners = 10000;
const size_t kMostHoles = 1000;
const size_t kMostPathPoints = 100000;

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// The options of one operation; every name that is asked for is known, and
// `done` refuses the ones that were given but never asked for.
struct Options {
    const ModelOptions& given;
    const std::string& operation;
    const char* fn;
    std::vector<std::string> known;

    const Prop* value(const std::string& name) {
        known.push_back(name);
        for (const auto& v : given.values)
            if (v.first == name) return &v.second;
        return nullptr;
    }

    const std::vector<std::vector<double>>* lists(const std::string& name) {
        for (const auto& v : given.lists)
            if (v.first == name) return &v.second;
        return nullptr;
    }

    bool has(const std::string& name) {
        for (const auto& v : given.values)
            if (v.first == name) return true;
        for (const auto& v : given.lists)
            if (v.first == name) return true;
        return false;
    }

    double number(const std::string& name, double fallback) {
        const Prop* p = value(name);
        if (lists(name)) fail(fn, quoted(name) + " must be a number");
        if (!p) return fallback;
        if (p->type != Prop::Number) fail(fn, quoted(name) + " must be a number");
        if (!std::isfinite(p->number)) fail(fn, quoted(name) + " is not finite");
        return p->number;
    }

    int whole(const std::string& name, int fallback, int lo, int hi) {
        const double n = number(name, fallback);
        if (n != std::floor(n) || n < lo || n > hi)
            fail(fn, quoted(name) + " must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
        return (int)n;
    }

    bool flag(const std::string& name, bool fallback) {
        const Prop* p = value(name);
        if (lists(name)) fail(fn, quoted(name) + " must be TRUE or FALSE");
        if (!p) return fallback;
        if (p->type != Prop::Boolean) fail(fn, quoted(name) + " must be TRUE or FALSE");
        return p->flag;
    }

    // A flat array of numbers with `each` numbers for a point; nullptr when
    // the option is not given.
    const std::vector<double>* points(const std::string& name, size_t each, size_t fewest, const char* what) {
        const Prop* p = value(name);
        if (lists(name) || (p && p->type != Prop::Vector))
            fail(fn, quoted(name) + " must be a flat array of numbers");
        if (!p) return nullptr;
        for (double d : p->vector)
            if (!std::isfinite(d)) fail(fn, quoted(name) + " holds a number that is not finite");
        if (p->vector.size() % each != 0)
            fail(fn, quoted(name) + " must hold " + std::to_string(each) + " numbers for each " + what);
        if (p->vector.size() / each < fewest)
            fail(fn, quoted(name) + " needs at least " + std::to_string(fewest) + " " + what + "s");
        return &p->vector;
    }

    void done() {
        auto check = [&](const std::string& name) {
            if (std::find(known.begin(), known.end(), name) == known.end())
                fail(fn, quoted(operation) + " has no option " + quoted(name));
        };
        for (const auto& v : given.values) check(v.first);
        for (const auto& v : given.lists) check(v.first);
    }
};

struct Vec {
    double x = 0, y = 0, z = 0;
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double length(Vec a) { return std::sqrt(dot(a, a)); }
Vec unit(Vec a) {
    const double len = length(a);
    return len > 0 ? a * (1.0 / len) : a;
}

struct Built {
    std::vector<double> positions, normals, uvs, indices;

    uint32_t vertex(Vec p, Vec n, double u, double v) {
        positions.insert(positions.end(), {p.x, p.y, p.z});
        normals.insert(normals.end(), {n.x, n.y, n.z});
        uvs.insert(uvs.end(), {u, v});
        return (uint32_t)(positions.size() / 3 - 1);
    }
    void triangle(uint32_t a, uint32_t b, uint32_t c) {
        indices.insert(indices.end(), {(double)a, (double)b, (double)c});
    }
};

void check_size(double vertices, double triangles, const char* fn) {
    if (!(vertices <= (double)kMostVertices) || !(triangles <= (double)kMostVertices))
        fail(fn, "the result would have more than " + std::to_string(kMostVertices) + " vertices or triangles");
}

int64_t finish(const Built& b, const char* fn) {
    for (double d : b.positions)
        if (!std::isfinite(d)) fail(fn, "the numbers are too large: a vertex of the result is not at a finite place");
    const int64_t h = create("geometry", fn);
    try {
        Prop p;
        p.type = Prop::Vector;
        p.vector = b.positions;
        set(h, "positions", p, fn);
        p.vector = b.normals;
        set(h, "normals", p, fn);
        p.vector = b.uvs;
        set(h, "uvs", p, fn);
        p.vector = b.indices;
        set(h, "indices", p, fn);
    } catch (...) {
        free_object(h, fn);
        throw;
    }
    return h;
}

// ── outlines ────────────────────────────────────────────

struct P2 {
    double x = 0, y = 0;
};

double area_of(const std::vector<P2>& o) {
    double sum = 0;
    for (size_t i = 0; i < o.size(); i++) {
        const P2& a = o[i];
        const P2& b = o[(i + 1) % o.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return sum / 2;
}

// An outline with its corners running counter-clockwise when `ccw`.
std::vector<P2> outline_of(const std::vector<double>& flat, const std::string& name, bool ccw, const char* fn) {
    if (flat.size() % 2 != 0) fail(fn, quoted(name) + " must hold 2 numbers for each corner");
    if (flat.size() / 2 < 3) fail(fn, quoted(name) + " needs at least 3 corners");
    std::vector<P2> o;
    for (size_t i = 0; i + 1 < flat.size(); i += 2) {
        if (!std::isfinite(flat[i]) || !std::isfinite(flat[i + 1]))
            fail(fn, quoted(name) + " holds a number that is not finite");
        o.push_back({flat[i], flat[i + 1]});
    }
    for (size_t i = 0; i < o.size(); i++) {
        const P2& a = o[i];
        const P2& b = o[(i + 1) % o.size()];
        if (a.x == b.x && a.y == b.y) fail(fn, quoted(name) + " has two neighbouring corners at the same place");
    }
    const double area = area_of(o);
    if (!std::isfinite(area) || area == 0) fail(fn, quoted(name) + " is an outline without area");
    if ((area > 0) != ccw) std::reverse(o.begin(), o.end());
    return o;
}

double turn(const P2& a, const P2& b, const P2& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

bool crosses(const P2& a, const P2& b, const P2& c, const P2& d) {
    const double d1 = turn(a, b, c), d2 = turn(a, b, d), d3 = turn(c, d, a), d4 = turn(c, d, b);
    return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
}

bool inside(const P2& p, const P2& a, const P2& b, const P2& c) {
    return turn(a, b, p) >= 0 && turn(b, c, p) >= 0 && turn(c, a, p) >= 0;
}

// The triangles of an outline with holes, as places in `pts`: the outline
// first (counter-clockwise), then the holes (clockwise), `starts` holding
// where each of them begins. Each hole is joined to the ring around it by a
// cut, then ears are taken off.
std::vector<uint32_t> triangulate(const std::vector<P2>& pts, const std::vector<size_t>& starts) {
    auto ring_end = [&](size_t r) { return r + 1 < starts.size() ? starts[r + 1] : pts.size(); };
    std::vector<uint32_t> ring;
    for (size_t i = starts[0]; i < ring_end(0); i++) ring.push_back((uint32_t)i);

    std::vector<size_t> holes;
    for (size_t r = 1; r < starts.size(); r++) holes.push_back(r);
    auto rightmost = [&](size_t r) {
        size_t best = starts[r];
        for (size_t i = starts[r]; i < ring_end(r); i++)
            if (pts[i].x > pts[best].x) best = i;
        return best;
    };
    std::sort(holes.begin(), holes.end(), [&](size_t a, size_t b) { return pts[rightmost(a)].x > pts[rightmost(b)].x; });

    for (size_t hi = 0; hi < holes.size(); hi++) {
        const size_t r = holes[hi];
        const size_t m = rightmost(r);
        // The nearest corner of the ring the cut to which crosses nothing.
        size_t best = ring.size();
        double best_far = 0;
        for (size_t k = 0; k < ring.size(); k++) {
            const P2& v = pts[ring[k]];
            const double far = (v.x - pts[m].x) * (v.x - pts[m].x) + (v.y - pts[m].y) * (v.y - pts[m].y);
            if (best != ring.size() && far >= best_far) continue;
            // A corner may be in the ring twice, once for each side of a cut:
            // the new cut must leave it between its two edges there.
            const P2& before = pts[ring[(k + ring.size() - 1) % ring.size()]];
            const P2& after = pts[ring[(k + 1) % ring.size()]];
            const bool left_in = turn(before, v, pts[m]) > 0, left_out = turn(v, after, pts[m]) > 0;
            bool free_way = turn(before, v, after) > 0 ? (left_in && left_out) : (left_in || left_out);
            for (size_t e = 0; e < ring.size() && free_way; e++)
                if (crosses(pts[m], v, pts[ring[e]], pts[ring[(e + 1) % ring.size()]])) free_way = false;
            for (size_t hj = hi; hj < holes.size() && free_way; hj++) {
                const size_t from = starts[holes[hj]], to = ring_end(holes[hj]);
                for (size_t e = from; e < to && free_way; e++)
                    if (crosses(pts[m], v, pts[e], pts[e + 1 < to ? e + 1 : from])) free_way = false;
            }
            if (free_way) {
                best = k;
                best_far = far;
            }
        }
        if (best == ring.size()) best = 0;
        std::vector<uint32_t> joined(ring.begin(), ring.begin() + best + 1);
        const size_t from = starts[r], n = ring_end(r) - from;
        for (size_t k = 0; k <= n; k++) joined.push_back((uint32_t)(from + (m - from + k) % n));
        joined.insert(joined.end(), ring.begin() + best, ring.end());
        ring.swap(joined);
    }

    std::vector<uint32_t> out;
    size_t at = 0, tried = 0;
    while (ring.size() > 3) {
        const size_t n = ring.size();
        const uint32_t ia = ring[(at + n - 1) % n], ib = ring[at % n], ic = ring[(at + 1) % n];
        const P2 &a = pts[ia], &b = pts[ib], &c = pts[ic];
        bool ear = turn(a, b, c) > 0;
        // After a full round without an ear the next corner that does not
        // turn the wrong way is taken, so the loop ends for any input.
        if (!ear && tried >= n) ear = turn(a, b, c) >= 0 || tried >= 2 * n;
        if (ear && tried < n) {
            for (size_t k = 0; k < n && ear; k++) {
                const uint32_t ip = ring[k];
                if (ip == ia || ip == ib || ip == ic) continue;
                const P2& p = pts[ip];
                if ((p.x == a.x && p.y == a.y) || (p.x == b.x && p.y == b.y) || (p.x == c.x && p.y == c.y)) continue;
                if (inside(p, a, b, c)) ear = false;
            }
        }
        if (ear) {
            out.insert(out.end(), {ia, ib, ic});
            ring.erase(ring.begin() + (at % n));
            tried = 0;
            if (at > 0) at--;
        } else {
            at = (at + 1) % n;
            tried++;
        }
    }
    if (ring.size() == 3) out.insert(out.end(), {ring[0], ring[1], ring[2]});
    return out;
}

bool holds(const std::vector<P2>& ring, const P2& p) {
    bool in = false;
    for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const P2 &a = ring[i], &b = ring[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}

void box_of(const std::vector<P2>& o, size_t count, P2& lo, P2& span) {
    lo = o[0];
    P2 hi = o[0];
    for (size_t i = 0; i < count; i++) {
        lo.x = std::min(lo.x, o[i].x);
        lo.y = std::min(lo.y, o[i].y);
        hi.x = std::max(hi.x, o[i].x);
        hi.y = std::max(hi.y, o[i].y);
    }
    span = {hi.x - lo.x, hi.y - lo.y};
    if (!(span.x > 0)) span.x = 1;
    if (!(span.y > 0)) span.y = 1;
}

// ── lathe ───────────────────────────────────────────────

int64_t lathe(Options& o, const char* fn) {
    const std::vector<double>* flat = o.points("points", 2, 2, "point");
    const int segments = o.whole("segments", 24, 3, 1024);
    const double angle = o.number("angle", 360);
    const bool smooth = o.flag("smooth", true);
    o.done();
    if (!flat) fail(fn, "\"lathe\" needs \"points\"");
    if (!(angle > 0) || angle > 360) fail(fn, "\"angle\" must be above 0 and at most 360");
    std::vector<P2> pts;
    for (size_t i = 0; i + 1 < flat->size(); i += 2) {
        if ((*flat)[i] < 0) fail(fn, "\"points\" has an x below 0");
        pts.push_back({(*flat)[i], (*flat)[i + 1]});
    }
    const size_t n = pts.size();
    if (n > kMostPathPoints) fail(fn, "\"points\" has more than " + std::to_string(kMostPathPoints) + " points");
    check_size((smooth ? (double)n : 2.0 * (double)(n - 1)) * (segments + 1), 2.0 * (double)(n - 1) * segments, fn);

    std::vector<double> along(n, 0.0);
    std::vector<P2> stretch(n - 1);
    for (size_t j = 0; j + 1 < n; j++) {
        const double dx = pts[j + 1].x - pts[j].x, dy = pts[j + 1].y - pts[j].y;
        const double len = std::sqrt(dx * dx + dy * dy);
        along[j + 1] = along[j] + len;
        stretch[j] = len > 0 ? P2{dy / len, -dx / len} : P2{0, 0};
    }
    const double total = along[n - 1];
    if (!std::isfinite(total) || !(total > 0)) fail(fn, "the profile of \"points\" has no length");

    Built b;
    const double turned = angle / 360.0 * kTwoPi;
    auto row = [&](size_t j, P2 normal) {
        const double len = std::sqrt(normal.x * normal.x + normal.y * normal.y);
        if (len > 0) normal = {normal.x / len, normal.y / len};
        else normal = {1, 0};
        const uint32_t first = (uint32_t)(b.positions.size() / 3);
        for (int i = 0; i <= segments; i++) {
            const double t = turned * i / segments, c = std::cos(t), s = std::sin(t);
            b.vertex({pts[j].x * c, pts[j].y, -pts[j].x * s}, {normal.x * c, normal.y, -normal.x * s},
                     (double)i / segments, along[j] / total);
        }
        return first;
    };
    auto faces = [&](size_t j, uint32_t ra, uint32_t rb) {
        for (int i = 0; i < segments; i++) {
            const uint32_t a0 = ra + i, a1 = ra + i + 1, b0 = rb + i, b1 = rb + i + 1;
            if (pts[j].x != 0) b.triangle(a0, a1, b0);
            if (pts[j + 1].x != 0) b.triangle(a1, b1, b0);
        }
    };
    if (smooth) {
        std::vector<uint32_t> rows(n);
        for (size_t j = 0; j < n; j++) {
            P2 normal{0, 0};
            if (j > 0) normal = {normal.x + stretch[j - 1].x, normal.y + stretch[j - 1].y};
            if (j + 1 < n) normal = {normal.x + stretch[j].x, normal.y + stretch[j].y};
            rows[j] = row(j, normal);
        }
        for (size_t j = 0; j + 1 < n; j++) faces(j, rows[j], rows[j + 1]);
    } else {
        for (size_t j = 0; j + 1 < n; j++) {
            const uint32_t ra = row(j, stretch[j]);
            const uint32_t rb = row(j + 1, stretch[j]);
            faces(j, ra, rb);
        }
    }
    return finish(b, fn);
}

// ── extrude ─────────────────────────────────────────────

// The corners of a shape and its holes in one list, with where each ring
// begins.
struct Rings {
    std::vector<P2> pts;
    std::vector<size_t> starts;
};

Rings rings_of(Options& o, const char* fn) {
    Rings r;
    const std::vector<double>* shape = o.points("shape", 2, 3, "corner");
    if (!shape) fail(fn, quoted(o.operation) + " needs \"shape\"");
    r.pts = outline_of(*shape, "shape", true, fn);
    r.starts.push_back(0);
    const Prop* flat = o.value("holes");
    if (flat && (flat->type != Prop::Vector || !flat->vector.empty()))
        fail(fn, "\"holes\" must be an array of outlines");
    if (const auto* holes = o.lists("holes")) {
        if (holes->size() > kMostHoles) fail(fn, "an outline has at most " + std::to_string(kMostHoles) + " holes");
        for (const auto& h : *holes) {
            const std::vector<P2> hole = outline_of(h, "holes", false, fn);
            r.starts.push_back(r.pts.size());
            r.pts.insert(r.pts.end(), hole.begin(), hole.end());
        }
    }
    if (r.pts.size() > kMostCorners)
        fail(fn, "an outline has at most " + std::to_string(kMostCorners) + " corners, holes included");
    return r;
}

// The corners of `r` moved into the shape by `width`, square to their edges.
std::vector<P2> inset_of(const Rings& r, double width, const char* fn) {
    const char* wide = "\"bevel\" is too wide for the outline: a part of the shape is thinner than twice its width, or a curve is tighter than it";
    const size_t n = r.pts.size();
    std::vector<P2> moved(n);
    std::vector<size_t> next(n);
    for (size_t ring = 0; ring < r.starts.size(); ring++) {
        const size_t from = r.starts[ring], to = ring + 1 < r.starts.size() ? r.starts[ring + 1] : n;
        for (size_t i = from; i < to; i++) {
            next[i] = i + 1 < to ? i + 1 : from;
            const P2 &a = r.pts[i > from ? i - 1 : to - 1], &p = r.pts[i], &d = r.pts[next[i]];
            const Vec n_in = unit({p.y - a.y, -(p.x - a.x), 0}), n_out = unit({d.y - p.y, -(d.x - p.x), 0});
            const Vec mid = unit(n_in + n_out);
            const double reach = width / dot(mid, n_out);
            if (!std::isfinite(reach)) fail(fn, wide);
            moved[i] = {p.x - mid.x * reach, p.y - mid.y * reach};
        }
    }
    for (size_t i = 0; i < n; i++) {
        const P2 &a = r.pts[i], &c = r.pts[next[i]], &ma = moved[i], &mc = moved[next[i]];
        if (!((c.x - a.x) * (mc.x - ma.x) + (c.y - a.y) * (mc.y - ma.y) > 0)) fail(fn, wide);
        for (size_t k = i + 1; k < n; k++)
            if (crosses(ma, mc, moved[k], moved[next[k]])) fail(fn, wide);
    }
    const std::vector<P2> outer(moved.begin(), moved.begin() + (r.starts.size() > 1 ? r.starts[1] : n));
    for (size_t ring = 1; ring < r.starts.size(); ring++)
        if (!holds(outer, moved[r.starts[ring]])) fail(fn, wide);
    return moved;
}

// "extrude" whose edges at the back and at the front are quarters of a pipe of the radius `bevel`.
int64_t extrude_rounded(const Rings& r, double depth, double bevel, int steps, const char* fn) {
    const size_t n = r.pts.size();
    const bool wall = bevel < depth / 2;
    const size_t rows = 2 * (size_t)steps + (wall ? 2 : 1);
    check_size((2.0 + 2.0 * (double)rows) * (double)n, 2.0 * (double)n * (double)(rows + 1), fn);
    const std::vector<P2> moved = inset_of(r, bevel, fn);
    const std::vector<uint32_t> tris = triangulate(moved, r.starts);

    Built b;
    P2 lo, span;
    box_of(r.pts, r.starts.size() > 1 ? r.starts[1] : n, lo, span);
    for (int side = 0; side < 2; side++) {
        const uint32_t first = (uint32_t)(b.positions.size() / 3);
        for (const P2& p : moved)
            b.vertex({p.x, p.y, side ? depth : 0.0}, {0, 0, side ? 1.0 : -1.0}, (p.x - lo.x) / span.x, (p.y - lo.y) / span.y);
        for (size_t t = 0; t + 2 < tris.size(); t += 3) {
            if (side) b.triangle(first + tris[t], first + tris[t + 1], first + tris[t + 2]);
            else b.triangle(first + tris[t], first + tris[t + 2], first + tris[t + 1]);
        }
    }
    const double cos_sharp = std::cos(30.0 / 360.0 * kTwoPi);
    for (size_t ring = 0; ring < r.starts.size(); ring++) {
        const size_t from = r.starts[ring], to = ring + 1 < r.starts.size() ? r.starts[ring + 1] : n, count = to - from;
        std::vector<Vec> out(count);  // of the edge that begins at a corner
        for (size_t i = 0; i < count; i++) {
            const P2 &a = r.pts[from + i], &c = r.pts[from + (i + 1) % count];
            out[i] = unit({c.y - a.y, -(c.x - a.x), 0});
        }
        // The normal at a corner as the edge `edge` beside it sees it.
        auto normal_at = [&](size_t corner, size_t edge) {
            const Vec &before = out[(corner + count - 1) % count], &after = out[corner];
            return dot(before, after) > cos_sharp ? unit(before + after) : out[edge];
        };
        for (size_t i = 0; i < count; i++) {
            const size_t j = (i + 1) % count;
            const Vec na = normal_at(i, i), nc = normal_at(j, i);
            const uint32_t first = (uint32_t)(b.positions.size() / 3);
            for (size_t row = 0; row < rows; row++) {
                const bool front = row > (size_t)steps || (wall && row == (size_t)steps + 1);
                const size_t step = front ? rows - 1 - row : row;
                const double turned = kTwoPi / 4 * (double)step / steps;
                const double side = step == (size_t)steps ? 1 : std::sin(turned), up = step == (size_t)steps ? 0 : std::cos(turned);
                const double low = bevel * (1 - up), z = front ? depth - low : low;
                auto corner = [&](size_t k, const Vec& normal, double u) {
                    const P2 &p = r.pts[from + k], &m = moved[from + k];
                    b.vertex({m.x + (p.x - m.x) * side, m.y + (p.y - m.y) * side, z},
                             {normal.x * side, normal.y * side, front ? up : -up}, u, z / depth);
                };
                corner(i, na, 0);
                corner(j, nc, 1);
                if (row == 0) continue;
                const uint32_t a0 = first + 2 * (uint32_t)(row - 1), c0 = a0 + 1, a1 = a0 + 2, c1 = a0 + 3;
                b.triangle(a0, c0, c1);
                b.triangle(a0, c1, a1);
            }
        }
    }
    return finish(b, fn);
}

int64_t extrude(Options& o, const char* fn) {
    const Rings r = rings_of(o, fn);
    const double depth = o.number("depth", 1);
    const double bevel = o.number("bevel", 0);
    const int steps = o.whole("bevelsegments", 4, 1, 32);
    o.done();
    if (!(depth > 0)) fail(fn, "\"depth\" must be above 0");
    if (!(bevel >= 0) || !(bevel <= depth / 2)) fail(fn, "\"bevel\" must be from 0 to half the depth");
    if (bevel > 0) return extrude_rounded(r, depth, bevel, steps, fn);
    const size_t n = r.pts.size();
    check_size(6.0 * (double)n, 4.0 * (double)n, fn);

    Built b;
    P2 lo, span;
    box_of(r.pts, r.starts.size() > 1 ? r.starts[1] : n, lo, span);
    const std::vector<uint32_t> tris = triangulate(r.pts, r.starts);
    auto clamp01 = [](double v) { return v < 0 ? 0.0 : (v > 1 ? 1.0 : v); };
    for (int side = 0; side < 2; side++) {
        const uint32_t first = (uint32_t)(b.positions.size() / 3);
        for (const P2& p : r.pts)
            b.vertex({p.x, p.y, side ? depth : 0.0}, {0, 0, side ? 1.0 : -1.0}, clamp01((p.x - lo.x) / span.x),
                     clamp01((p.y - lo.y) / span.y));
        for (size_t t = 0; t + 2 < tris.size(); t += 3) {
            if (side) b.triangle(first + tris[t], first + tris[t + 1], first + tris[t + 2]);
            else b.triangle(first + tris[t], first + tris[t + 2], first + tris[t + 1]);
        }
    }
    for (size_t ring = 0; ring < r.starts.size(); ring++) {
        const size_t from = r.starts[ring], to = ring + 1 < r.starts.size() ? r.starts[ring + 1] : n;
        for (size_t i = from; i < to; i++) {
            const P2& a = r.pts[i];
            const P2& c = r.pts[i + 1 < to ? i + 1 : from];
            const Vec normal = unit({c.y - a.y, -(c.x - a.x), 0});
            const uint32_t a0 = b.vertex({a.x, a.y, 0}, normal, 0, 0);
            const uint32_t b0 = b.vertex({c.x, c.y, 0}, normal, 1, 0);
            const uint32_t b1 = b.vertex({c.x, c.y, depth}, normal, 1, 1);
            const uint32_t a1 = b.vertex({a.x, a.y, depth}, normal, 0, 1);
            b.triangle(a0, b0, b1);
            b.triangle(a0, b1, a1);
        }
    }
    return finish(b, fn);
}

// ── sweep ───────────────────────────────────────────────

Vec turned_about(Vec v, Vec axis, double angle) {
    const double c = std::cos(angle), s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1 - c));
}

int64_t sweep(Options& o, const char* fn) {
    const std::vector<double>* flat = o.points("path", 3, 2, "point");
    const std::vector<double>* shape = o.points("shape", 2, 3, "corner");
    const bool has_radius = o.has("radius");
    const double radius = o.number("radius", 0.1);
    const int radial = o.whole("radialsegments", 8, 3, 256);
    const bool closed = o.flag("closed", false);
    const bool caps = o.flag("caps", true);
    const int smooth = o.whole("smooth", 0, 0, 64);
    o.done();
    if (!flat) fail(fn, "\"sweep\" needs \"path\"");
    if (shape && has_radius) fail(fn, "\"shape\" and \"radius\" cannot be given together");
    if (!shape && !(radius > 0)) fail(fn, "\"radius\" must be above 0");

    std::vector<Vec> given;
    for (size_t i = 0; i + 2 < flat->size(); i += 3) given.push_back({(*flat)[i], (*flat)[i + 1], (*flat)[i + 2]});
    if (given.size() > kMostPathPoints)
        fail(fn, "\"path\" has more than " + std::to_string(kMostPathPoints) + " points");
    if (closed && given.size() < 3) fail(fn, "a closed \"path\" needs at least 3 points");
    const size_t count = given.size(), stretches = closed ? count : count - 1;
    for (size_t i = 0; i < stretches; i++) {
        const Vec d = given[(i + 1) % count] - given[i];
        if (d.x == 0 && d.y == 0 && d.z == 0) fail(fn, "\"path\" has two neighbouring points at the same place");
    }

    // The cross-section, counter-clockwise, and how its wall is cut into
    // vertices: a circle shares them around, an outline has two for an edge.
    std::vector<P2> section;
    if (shape) {
        section = outline_of(*shape, "shape", true, fn);
        if (section.size() > kMostCorners)
            fail(fn, "an outline has at most " + std::to_string(kMostCorners) + " corners");
    } else {
        for (int k = 0; k < radial; k++)
            section.push_back({radius * std::cos(kTwoPi * k / radial), radius * std::sin(kTwoPi * k / radial)});
    }
    const size_t corners = section.size();
    const size_t per_ring = shape ? 2 * corners : corners + 1;
    const double m_points = (double)count + (double)smooth * (double)stretches;
    const double rings_n = m_points + (closed ? 1 : 0);
    check_size(rings_n * (double)per_ring + 2.0 * (double)corners,
               2.0 * (double)corners * (rings_n - 1) + 2.0 * (double)corners, fn);

    std::vector<Vec> path;
    if (smooth == 0) {
        path = given;
    } else {
        auto at = [&](long long i) -> Vec {
            const long long n = (long long)count;
            if (closed) return given[(size_t)(((i % n) + n) % n)];
            if (i < 0) return given[0] * 2 - given[1];
            if (i >= n) return given[count - 1] * 2 - given[count - 2];
            return given[(size_t)i];
        };
        for (size_t i = 0; i < stretches; i++) {
            const Vec p0 = at((long long)i - 1), p1 = at((long long)i), p2 = at((long long)i + 1), p3 = at((long long)i + 2);
            for (int k = 0; k <= smooth; k++) {
                const double t = (double)k / (smooth + 1), t2 = t * t, t3 = t2 * t;
                path.push_back((p1 * 2 + (p2 - p0) * t + (p0 * 2 - p1 * 5 + p2 * 4 - p3) * t2 +
                                (p1 * 3 - p0 - p2 * 3 + p3) * t3) * 0.5);
            }
        }
        if (!closed) path.push_back(given[count - 1]);
    }
    const size_t m = path.size();

    std::vector<Vec> tangent(m);
    for (size_t i = 0; i < m; i++) {
        const bool first = i == 0 && !closed, last = i + 1 == m && !closed;
        const Vec before = first ? Vec{} : unit(path[i] - path[(i + m - 1) % m]);
        const Vec after = last ? Vec{} : unit(path[(i + 1) % m] - path[i]);
        const Vec sum = before + after;
        if (!(length(sum) > 1e-12)) fail(fn, "\"path\" turns straight back on itself");
        tangent[i] = unit(sum);
    }

    // The first frame takes the axis the path leans on least; each next one
    // is the one before, turned as the path turns.
    std::vector<Vec> side(m);
    {
        const Vec t = tangent[0];
        const double ax = std::fabs(t.x), ay = std::fabs(t.y), az = std::fabs(t.z);
        const Vec axis = ax <= ay && ax <= az ? Vec{1, 0, 0} : (ay <= az ? Vec{0, 1, 0} : Vec{0, 0, 1});
        side[0] = unit(cross(cross(t, axis), t));
    }
    for (size_t i = 1; i < m; i++) {
        const Vec axis = cross(tangent[i - 1], tangent[i]);
        const double len = length(axis);
        side[i] = side[i - 1];
        if (len > 1e-12) {
            const double c = std::max(-1.0, std::min(1.0, dot(tangent[i - 1], tangent[i])));
            side[i] = turned_about(side[i - 1], axis * (1.0 / len), std::acos(c));
        }
        side[i] = unit(side[i] - tangent[i] * dot(side[i], tangent[i]));
    }
    if (closed) {
        // What the frame is off by after one round is spread over the rings.
        Vec back = side[m - 1];
        const Vec axis = cross(tangent[m - 1], tangent[0]);
        const double len = length(axis);
        if (len > 1e-12) {
            const double c = std::max(-1.0, std::min(1.0, dot(tangent[m - 1], tangent[0])));
            back = turned_about(back, axis * (1.0 / len), std::acos(c));
        }
        double off = std::acos(std::max(-1.0, std::min(1.0, dot(side[0], back))));
        if (dot(tangent[0], cross(side[0], back)) > 0) off = -off;
        for (size_t i = 1; i < m; i++) side[i] = turned_about(side[i], tangent[i], off * (double)i / (double)m);
    }

    std::vector<double> along(m + 1, 0.0);
    for (size_t i = 1; i <= m; i++) along[i] = along[i - 1] + length(path[i % m] - path[i - 1]);
    const double total = closed ? along[m] : along[m - 1];
    if (!std::isfinite(total) || !(total > 0)) fail(fn, "\"path\" has no length");

    std::vector<double> around(corners + 1, 0.0);
    for (size_t k = 1; k <= corners; k++) {
        const P2 &a = section[k - 1], &c = section[k % corners];
        around[k] = around[k - 1] + std::sqrt((c.x - a.x) * (c.x - a.x) + (c.y - a.y) * (c.y - a.y));
    }

    Built b;
    const size_t rings = closed ? m + 1 : m;
    auto place = [&](size_t i, const P2& p) {
        const Vec up = cross(tangent[i], side[i]);
        return path[i] + side[i] * p.x + up * p.y;
    };
    auto lean = [&](size_t i, double nx, double ny) {
        const Vec up = cross(tangent[i], side[i]);
        return unit(side[i] * nx + up * ny);
    };
    for (size_t ring = 0; ring < rings; ring++) {
        const size_t i = ring % m;
        const double v = std::min(1.0, along[ring] / total);
        if (shape) {
            for (size_t k = 0; k < corners; k++) {
                const P2 &a = section[k], &c = section[(k + 1) % corners];
                const double nx = c.y - a.y, ny = -(c.x - a.x);
                b.vertex(place(i, a), lean(i, nx, ny), around[k] / around[corners], v);
                b.vertex(place(i, c), lean(i, nx, ny), around[k + 1] / around[corners], v);
            }
        } else {
            for (size_t k = 0; k <= corners; k++) {
                const P2& a = section[k % corners];
                b.vertex(place(i, a), lean(i, a.x, a.y), (double)k / (double)corners, v);
            }
        }
    }
    for (size_t ring = 0; ring + 1 < rings; ring++) {
        const uint32_t r0 = (uint32_t)(ring * per_ring), r1 = (uint32_t)((ring + 1) * per_ring);
        for (size_t k = 0; k < corners; k++) {
            const uint32_t a = (uint32_t)(shape ? 2 * k : k), c = a + 1;
            b.triangle(r0 + a, r0 + c, r1 + c);
            b.triangle(r0 + a, r1 + c, r1 + a);
        }
    }
    if (!closed && caps) {
        P2 lo, span;
        box_of(section, corners, lo, span);
        const std::vector<uint32_t> tris = triangulate(section, {0});
        for (int end = 0; end < 2; end++) {
            const size_t i = end ? m - 1 : 0;
            const Vec normal = end ? tangent[i] : tangent[i] * -1.0;
            const uint32_t first = (uint32_t)(b.positions.size() / 3);
            for (const P2& p : section)
                b.vertex(place(i, p), normal, std::max(0.0, std::min(1.0, (p.x - lo.x) / span.x)),
                         std::max(0.0, std::min(1.0, (p.y - lo.y) / span.y)));
            for (size_t t = 0; t + 2 < tris.size(); t += 3) {
                if (end) b.triangle(first + tris[t], first + tris[t + 1], first + tris[t + 2]);
                else b.triangle(first + tris[t], first + tris[t + 2], first + tris[t + 1]);
            }
        }
    }
    return finish(b, fn);
}

// ── shapes with their vertices taken as one ─────────────

struct Corner {
    uint32_t place = 0;
    double u = 0, v = 0;
};

// A shape as places and flat faces. The corners of a face run
// counter-clockwise seen from its front.
struct Solid {
    std::vector<Vec> places;
    std::vector<std::vector<Corner>> faces;
    bool holed = false;  // a flat face with a hole was left as its triangles
    // Flat parts kept whole: each is its rings, the outline and the holes.
    std::vector<std::vector<std::vector<Corner>>> flats;
    Vec lo, hi;
};

uint64_t edge_key(uint32_t a, uint32_t b) {
    return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
}

Vec normal_of(const Solid& s, const std::vector<Corner>& face) {
    Vec sum;
    for (size_t i = 0; i < face.size(); i++) {
        const Vec& a = s.places[face[i].place];
        const Vec& b = s.places[face[(i + 1) % face.size()].place];
        sum = sum + cross(a, b);
    }
    return unit(sum);
}

const Shape& input_shape(Options& o, const char* fn) {
    const Prop* p = o.value("geometry");
    if (!p) fail(fn, quoted(o.operation) + " needs \"geometry\"");
    if (p->type != Prop::Number || !std::isfinite(p->number) || p->number != std::floor(p->number))
        fail(fn, "\"geometry\" must be the handle of a geometry");
    const Object* g = std::fabs(p->number) <= 9e15 ? find((int64_t)p->number) : nullptr;
    if (!g || !is_geometry(g->kind)) fail(fn, "\"geometry\" must be the handle of a geometry");
    return shape_of(*g);
}

Solid solid_of(const Shape& shape, const char* fn, bool keep_flats = false) {
    Solid s;
    if (shape.positions.empty() || !shape.has_bounds) fail(fn, "the geometry has no triangle");
    s.lo = {shape.lo[0], shape.lo[1], shape.lo[2]};
    s.hi = {shape.hi[0], shape.hi[1], shape.hi[2]};
    const double extent = std::max({s.hi.x - s.lo.x, s.hi.y - s.lo.y, s.hi.z - s.lo.z, 1e-300});
    const double grain = extent * 1e-9;

    std::map<std::array<long long, 3>, uint32_t> seen;
    const size_t n_vertices = shape.positions.size() / 3;
    std::vector<uint32_t> place_of(n_vertices);
    for (size_t i = 0; i < n_vertices; i++) {
        const Vec p{shape.positions[3 * i], shape.positions[3 * i + 1], shape.positions[3 * i + 2]};
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            fail(fn, "a vertex of the geometry is not at a finite place");
        const std::array<long long, 3> key{std::llround((p.x - s.lo.x) / grain), std::llround((p.y - s.lo.y) / grain),
                                           std::llround((p.z - s.lo.z) / grain)};
        auto found = seen.find(key);
        if (found == seen.end()) {
            found = seen.emplace(key, (uint32_t)s.places.size()).first;
            s.places.push_back(p);
        }
        place_of[i] = found->second;
    }

    struct Tri {
        uint32_t v[3];
        Corner c[3];
        Vec normal;
    };
    std::vector<Tri> tris;
    for (size_t t = 0; t + 2 < shape.indices.size(); t += 3) {
        Tri tri;
        for (int k = 0; k < 3; k++) {
            const uint32_t i = shape.indices[t + k];
            tri.v[k] = place_of[i];
            tri.c[k].place = place_of[i];
            if (2 * (size_t)i + 1 < shape.uvs.size()) {
                tri.c[k].u = shape.uvs[2 * i];
                tri.c[k].v = shape.uvs[2 * i + 1];
            }
        }
        if (tri.v[0] == tri.v[1] || tri.v[1] == tri.v[2] || tri.v[0] == tri.v[2]) continue;
        const Vec n = cross(s.places[tri.v[1]] - s.places[tri.v[0]], s.places[tri.v[2]] - s.places[tri.v[0]]);
        if (!(length(n) > 0)) continue;
        tri.normal = unit(n);
        tris.push_back(tri);
    }
    if (tris.empty()) fail(fn, "the geometry has no triangle");

    // Triangles on each edge; those in one plane are joined into a face.
    std::map<uint64_t, std::vector<uint32_t>> on_edge;
    for (size_t t = 0; t < tris.size(); t++)
        for (int k = 0; k < 3; k++) on_edge[edge_key(tris[t].v[k], tris[t].v[(k + 1) % 3])].push_back((uint32_t)t);
    std::vector<uint32_t> group(tris.size());
    for (size_t t = 0; t < tris.size(); t++) group[t] = (uint32_t)t;
    auto top = [&](uint32_t t) {
        while (group[t] != t) t = group[t] = group[group[t]];
        return t;
    };
    for (const auto& e : on_edge) {
        if (e.second.size() > 2) fail(fn, "more than two triangles of the geometry share one edge");
        if (e.second.size() == 2 && dot(tris[e.second[0]].normal, tris[e.second[1]].normal) > 1 - 1e-9)
            group[top(e.second[0])] = top(e.second[1]);
    }
    std::map<uint32_t, std::vector<uint32_t>> members;
    for (size_t t = 0; t < tris.size(); t++) members[top((uint32_t)t)].push_back((uint32_t)t);

    for (const auto& m : members) {
        // The edges of the group that only one of its triangles has, each
        // from its start to its end.
        std::map<uint32_t, Corner> start;
        std::map<uint32_t, uint32_t> next;
        bool simple = true;
        size_t border = 0;
        for (uint32_t t : m.second)
            for (int k = 0; k < 3; k++) {
                const uint32_t a = tris[t].v[k], b = tris[t].v[(k + 1) % 3];
                const auto& both = on_edge[edge_key(a, b)];
                const bool inner = both.size() == 2 && top(both[0]) == top(both[1]);
                if (inner) continue;
                if (next.count(a)) simple = false;
                next[a] = b;
                start[a] = tris[t].c[k];
                border++;
            }
        if (keep_flats && simple && !next.empty() && m.second.size() > 1) {
            // Every ring of the border. A flat part with a hole, or with a
            // corner that points inward, is kept as its rings.
            std::vector<std::vector<Corner>> rings;
            std::set<uint32_t> walked;
            bool whole = true;
            for (const auto& first : next) {
                if (walked.count(first.first)) continue;
                std::vector<Corner> ring;
                uint32_t at = first.first;
                for (size_t steps = 0; steps <= border; steps++) {
                    if (walked.count(at)) break;
                    walked.insert(at);
                    ring.push_back(start[at]);
                    auto step = next.find(at);
                    if (step == next.end()) { whole = false; break; }
                    at = step->second;
                }
                if (at != first.first || ring.size() < 3) whole = false;
                rings.push_back(std::move(ring));
            }
            bool inward = false;
            if (whole && rings.size() == 1) {
                const Vec& n = tris[m.second[0]].normal;
                const auto& ring = rings[0];
                for (size_t i = 0; i < ring.size() && !inward; i++) {
                    const Vec a = s.places[ring[i].place] - s.places[ring[(i + ring.size() - 1) % ring.size()].place];
                    const Vec c = s.places[ring[(i + 1) % ring.size()].place] - s.places[ring[i].place];
                    if (dot(cross(a, c), n) < -1e-9 * length(a) * length(c)) inward = true;
                }
            }
            if (whole && (rings.size() > 1 || inward)) {
                s.flats.push_back(std::move(rings));
                continue;
            }
        }
        std::vector<Corner> face;
        if (simple && !next.empty()) {
            uint32_t at = next.begin()->first;
            for (size_t steps = 0; steps < border; steps++) {
                face.push_back(start[at]);
                auto step = next.find(at);
                if (step == next.end()) { simple = false; break; }
                at = step->second;
                if (at == next.begin()->first) break;
            }
            // One ring that takes in every border edge; a second ring is a hole.
            if (at != next.begin()->first || face.size() != border) simple = false;
        }
        if (simple && face.size() >= 3) {
            s.faces.push_back(face);
        } else {
            if (m.second.size() > 1) s.holed = true;
            for (uint32_t t : m.second) s.faces.push_back({tris[t].c[0], tris[t].c[1], tris[t].c[2]});
        }
    }
    return s;
}

// ── subdivide ───────────────────────────────────────────

int64_t subdivide(Options& o, const char* fn) {
    const Shape& shape = input_shape(o, fn);
    const int levels = o.whole("levels", 1, 1, 6);
    o.done();
    Solid s = solid_of(shape, fn, true);
    double quads = 0;
    for (const auto& f : s.faces) quads += (double)f.size();
    for (const auto& flat : s.flats)
        for (const auto& ring : flat) quads += (double)ring.size();
    check_size(4 * quads * std::pow(4.0, levels - 1), 2 * quads * std::pow(4.0, levels - 1), fn);

    for (int level = 0; level < levels; level++) {
        struct Edge {
            uint32_t a = 0, b = 0;
            int faces[2] = {-1, -1};
            int n_faces = 0;
            uint32_t place = 0;
        };
        std::map<uint64_t, uint32_t> edge_at;
        std::vector<Edge> edges;
        for (size_t f = 0; f < s.faces.size(); f++) {
            const auto& face = s.faces[f];
            for (size_t i = 0; i < face.size(); i++) {
                const uint32_t a = face[i].place, b = face[(i + 1) % face.size()].place;
                auto found = edge_at.find(edge_key(a, b));
                if (found == edge_at.end()) {
                    found = edge_at.emplace(edge_key(a, b), (uint32_t)edges.size()).first;
                    Edge e;
                    e.a = a;
                    e.b = b;
                    edges.push_back(e);
                }
                Edge& e = edges[found->second];
                if (e.n_faces < 2) e.faces[e.n_faces] = (int)f;
                e.n_faces++;
            }
        }
        for (const auto& flat : s.flats)
            for (const auto& ring : flat)
                for (size_t i = 0; i < ring.size(); i++) {
                    const uint32_t a = ring[i].place, b = ring[(i + 1) % ring.size()].place;
                    if (edge_at.count(edge_key(a, b))) continue;
                    edge_at.emplace(edge_key(a, b), (uint32_t)edges.size());
                    Edge e;
                    e.a = a;
                    e.b = b;
                    edges.push_back(e);
                }
        const size_t n_places = s.places.size(), n_edges = edges.size(), n_faces = s.faces.size();
        std::vector<Vec> face_point(n_faces);
        for (size_t f = 0; f < n_faces; f++) {
            Vec sum;
            for (const Corner& c : s.faces[f]) sum = sum + s.places[c.place];
            face_point[f] = sum * (1.0 / (double)s.faces[f].size());
        }
        std::vector<Vec> moved(n_places + n_edges + n_faces);
        std::vector<Vec> face_sum(n_places), middle_sum(n_places), border_sum(n_places);
        std::vector<int> n_around(n_places, 0), n_face_around(n_places, 0), n_border(n_places, 0);
        for (size_t f = 0; f < n_faces; f++)
            for (const Corner& c : s.faces[f]) {
                face_sum[c.place] = face_sum[c.place] + face_point[f];
                n_face_around[c.place]++;
            }
        for (size_t e = 0; e < n_edges; e++) {
            Edge& edge = edges[e];
            edge.place = (uint32_t)(n_places + e);
            const Vec middle = (s.places[edge.a] + s.places[edge.b]) * 0.5;
            if (edge.n_faces == 2)
                moved[edge.place] = (s.places[edge.a] + s.places[edge.b] + face_point[edge.faces[0]] + face_point[edge.faces[1]]) * 0.25;
            else
                moved[edge.place] = middle;
            for (uint32_t end : {edge.a, edge.b}) {
                middle_sum[end] = middle_sum[end] + middle;
                n_around[end]++;
                if (edge.n_faces != 2) {
                    border_sum[end] = border_sum[end] + s.places[end == edge.a ? edge.b : edge.a];
                    n_border[end]++;
                }
            }
        }
        for (size_t p = 0; p < n_places; p++) {
            const Vec& here = s.places[p];
            if (n_border[p] == 2) {
                moved[p] = here * 0.75 + border_sum[p] * 0.125;
            } else if (n_border[p] == 0 && n_around[p] >= 3 && n_face_around[p] > 0) {
                const double n = n_around[p];
                moved[p] = (face_sum[p] * (1.0 / n_face_around[p]) + middle_sum[p] * (2.0 / n) + here * (n - 3)) * (1.0 / n);
            } else {
                moved[p] = here;
            }
        }
        std::vector<std::vector<Corner>> faces;
        faces.reserve((size_t)quads);
        for (size_t f = 0; f < n_faces; f++) {
            const auto& face = s.faces[f];
            const size_t k = face.size();
            Corner centre;
            centre.place = (uint32_t)(n_places + n_edges + f);
            moved[centre.place] = face_point[f];
            for (const Corner& c : face) {
                centre.u += c.u / (double)k;
                centre.v += c.v / (double)k;
            }
            for (size_t i = 0; i < k; i++) {
                const Corner& here = face[i];
                const Corner& after = face[(i + 1) % k];
                const Corner& before = face[(i + k - 1) % k];
                Corner out_edge, in_edge;
                out_edge.place = edges[edge_at[edge_key(here.place, after.place)]].place;
                out_edge.u = (here.u + after.u) / 2;
                out_edge.v = (here.v + after.v) / 2;
                in_edge.place = edges[edge_at[edge_key(before.place, here.place)]].place;
                in_edge.u = (before.u + here.u) / 2;
                in_edge.v = (before.v + here.v) / 2;
                faces.push_back({here, out_edge, centre, in_edge});
            }
        }
        // A flat part gets a corner in the middle of each edge of its rings.
        for (auto& flat : s.flats)
            for (auto& ring : flat) {
                std::vector<Corner> longer;
                longer.reserve(ring.size() * 2);
                for (size_t i = 0; i < ring.size(); i++) {
                    const Corner& here = ring[i];
                    const Corner& after = ring[(i + 1) % ring.size()];
                    Corner middle;
                    middle.place = edges[edge_at[edge_key(here.place, after.place)]].place;
                    middle.u = (here.u + after.u) / 2;
                    middle.v = (here.v + after.v) / 2;
                    longer.push_back(here);
                    longer.push_back(middle);
                }
                ring.swap(longer);
            }
        s.places.swap(moved);
        s.faces.swap(faces);
        quads *= 4;
    }

    std::vector<Vec> normal(s.places.size());
    for (const auto& face : s.faces)
        for (size_t i = 1; i + 1 < face.size(); i++) {
            const Vec n = cross(s.places[face[i].place] - s.places[face[0].place],
                                s.places[face[i + 1].place] - s.places[face[0].place]);
            for (const Corner& c : {face[0], face[i], face[i + 1]}) normal[c.place] = normal[c.place] + n;
        }
    Built b;
    std::map<std::array<double, 3>, uint32_t> made;
    auto vertex = [&](const Corner& c) {
        const double u = std::max(0.0, std::min(1.0, c.u)), v = std::max(0.0, std::min(1.0, c.v));
        const std::array<double, 3> key{(double)c.place, u, v};
        auto found = made.find(key);
        if (found != made.end()) return found->second;
        Vec n = unit(normal[c.place]);
        if (!(length(n) > 0)) n = {0, 1, 0};
        return made[key] = b.vertex(s.places[c.place], n, u, v);
    };
    for (const auto& face : s.faces)
        for (size_t i = 1; i + 1 < face.size(); i++) {
            const uint32_t a = vertex(face[0]), c = vertex(face[i]), d = vertex(face[i + 1]);
            b.triangle(a, c, d);
        }
    // A flat part is drawn in its plane, with its own normal.
    for (const auto& flat : s.flats) {
        Vec across;
        for (const auto& ring : flat)
            for (size_t i = 0; i < ring.size(); i++)
                across = across + cross(s.places[ring[i].place], s.places[ring[(i + 1) % ring.size()].place]);
        const Vec n = unit(across);
        if (!(length(n) > 0)) continue;
        const Vec lean = std::fabs(n.x) < 0.9 ? Vec{1, 0, 0} : Vec{0, 1, 0};
        const Vec ux = unit(cross(lean, n));
        const Vec uy = cross(n, ux);
        std::vector<std::vector<P2>> flat2;
        size_t outer = 0;
        double largest = 0;
        for (size_t r = 0; r < flat.size(); r++) {
            std::vector<P2> ring2;
            for (const Corner& c : flat[r]) ring2.push_back({dot(s.places[c.place], ux), dot(s.places[c.place], uy)});
            const double area = area_of(ring2);
            if (area > largest) {
                largest = area;
                outer = r;
            }
            flat2.push_back(std::move(ring2));
        }
        if (!(largest > 0)) continue;
        std::vector<P2> pts;
        std::vector<size_t> starts;
        std::vector<Corner> corners;
        for (size_t turn = 0; turn < flat.size(); turn++) {
            const size_t r = turn == 0 ? outer : (turn <= outer ? turn - 1 : turn);
            if (turn > 0 && area_of(flat2[r]) >= 0) continue;
            starts.push_back(pts.size());
            pts.insert(pts.end(), flat2[r].begin(), flat2[r].end());
            corners.insert(corners.end(), flat[r].begin(), flat[r].end());
        }
        const std::vector<uint32_t> tris = triangulate(pts, starts);
        std::vector<uint32_t> drawn(corners.size());
        for (size_t i = 0; i < corners.size(); i++)
            drawn[i] = b.vertex(s.places[corners[i].place], n, std::max(0.0, std::min(1.0, corners[i].u)),
                                std::max(0.0, std::min(1.0, corners[i].v)));
        for (size_t t = 0; t + 2 < tris.size(); t += 3) b.triangle(drawn[tris[t]], drawn[tris[t + 1]], drawn[tris[t + 2]]);
    }
    return finish(b, fn);
}

// ── bevel ───────────────────────────────────────────────

int64_t bevel(Options& o, const char* fn) {
    const Shape& shape = input_shape(o, fn);
    const double width = o.number("width", 0.1);
    const int segments = o.whole("segments", 4, 1, 32);
    o.done();
    if (!(width > 0)) fail(fn, "\"width\" must be above 0");
    const Solid s = solid_of(shape, fn);
    if (s.holed) fail(fn, "\"bevel\" cannot round a flat face with a hole");
    const size_t n_faces = s.faces.size(), n_places = s.places.size();
    const double extent = std::max({s.hi.x - s.lo.x, s.hi.y - s.lo.y, s.hi.z - s.lo.z});

    std::vector<Vec> normal(n_faces), middle(n_faces);
    for (size_t f = 0; f < n_faces; f++) {
        normal[f] = normal_of(s, s.faces[f]);
        Vec sum;
        for (const Corner& c : s.faces[f]) sum = sum + s.places[c.place];
        middle[f] = sum * (1.0 / (double)s.faces[f].size());
    }
    // The face on the other side of each edge, by the edge's direction.
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> face_of;
    for (size_t f = 0; f < n_faces; f++)
        for (size_t i = 0; i < s.faces[f].size(); i++) {
            const std::pair<uint32_t, uint32_t> key{s.faces[f][i].place, s.faces[f][(i + 1) % s.faces[f].size()].place};
            if (face_of.count(key)) fail(fn, "\"bevel\" needs a closed shape whose faces all look outward");
            face_of[key] = (uint32_t)f;
        }
    double n_strips = 0;
    for (const auto& e : face_of) {
        auto other = face_of.find({e.first.second, e.first.first});
        if (other == face_of.end()) fail(fn, "\"bevel\" needs a closed shape; this one has an open edge");
        const uint32_t f = e.second, g = other->second;
        if (dot(normal[f], middle[g] - s.places[e.first.first]) > extent * 1e-9)
            fail(fn, "\"bevel\" needs a convex shape; this one has an edge that folds inward");
        n_strips += 0.5;
    }

    // The faces around each corner, counter-clockwise seen from outside,
    // and the corner moved inward by the width along all of them.
    std::vector<std::vector<uint32_t>> around(n_places);
    std::vector<Vec> inner(n_places);
    double n_patches = 0;
    for (size_t f = 0; f < n_faces; f++)
        for (size_t i = 0; i < s.faces[f].size(); i++) {
            const uint32_t v = s.faces[f][i].place;
            if (!around[v].empty()) continue;
            uint32_t at = (uint32_t)f;
            for (size_t steps = 0; steps <= n_faces; steps++) {
                around[v].push_back(at);
                const auto& face = s.faces[at];
                size_t k = 0;
                while (k < face.size() && face[k].place != v) k++;
                const uint32_t before = face[(k + face.size() - 1) % face.size()].place;
                at = face_of[{v, before}];
                if (at == f) break;
            }
            if (around[v].size() < 3 || around[v].size() > n_faces)
                fail(fn, "\"bevel\" needs corners where at least three faces meet");
            double a[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, rhs[3] = {0, 0, 0};
            for (uint32_t g : around[v]) {
                const double n[3] = {normal[g].x, normal[g].y, normal[g].z};
                for (int r = 0; r < 3; r++) {
                    rhs[r] += n[r];
                    for (int c = 0; c < 3; c++) a[r][c] += n[r] * n[c];
                }
            }
            const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                               a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
            if (!std::isfinite(det) || std::fabs(det) < 1e-12)
                fail(fn, "the faces of a corner, moved inward by the width, do not meet in one point");
            Vec y;
            y.x = (rhs[0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (rhs[1] * a[2][2] - a[1][2] * rhs[2]) +
                   a[0][2] * (rhs[1] * a[2][1] - a[1][1] * rhs[2])) / det;
            y.y = (a[0][0] * (rhs[1] * a[2][2] - a[1][2] * rhs[2]) - rhs[0] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                   a[0][2] * (a[1][0] * rhs[2] - rhs[1] * a[2][0])) / det;
            y.z = (a[0][0] * (a[1][1] * rhs[2] - rhs[1] * a[2][1]) - a[0][1] * (a[1][0] * rhs[2] - rhs[1] * a[2][0]) +
                   rhs[0] * (a[1][0] * a[2][1] - a[1][1] * a[2][0])) / det;
            for (uint32_t g : around[v])
                if (std::fabs(dot(normal[g], y) - 1) > 1e-6)
                    fail(fn, "the faces of a corner, moved inward by the width, do not meet in one point");
            inner[v] = s.places[v] - y * width;
            n_patches += around[v].size() == 3 ? 1 : (double)around[v].size();
        }
    for (size_t f = 0; f < n_faces; f++)
        for (size_t i = 0; i < s.faces[f].size(); i++) {
            const uint32_t a = s.faces[f][i].place, c = s.faces[f][(i + 1) % s.faces[f].size()].place;
            if (!(dot(inner[c] - inner[a], s.places[c] - s.places[a]) > 0))
                fail(fn, "\"width\" is so large that a face or an edge would vanish");
        }
    double corners_all = 0;
    for (const auto& f : s.faces) corners_all += (double)f.size();
    const double seg = segments;
    check_size(corners_all + n_strips * 2 * (seg + 1) + n_patches * (seg + 1) * (seg + 2) / 2,
               corners_all + n_strips * 2 * seg + n_patches * seg * seg, fn);

    Built b;
    // A direction between up to three faces by whole weights; the terms
    // are added in the order of the face numbers, so two neighbours get
    // the same numbers for the points they share. n_faces stands for the
    // middle of a corner of more than three faces.
    Vec extra;
    auto blend = [&](uint32_t f0, int w0, uint32_t f1, int w1, uint32_t f2, int w2) {
        std::array<std::pair<uint32_t, int>, 3> terms{{{f0, w0}, {f1, w1}, {f2, w2}}};
        std::sort(terms.begin(), terms.end());
        Vec sum;
        int used = 0;
        Vec only;
        for (const auto& t : terms) {
            if (t.second == 0) continue;
            const Vec n = t.first == n_faces ? extra : normal[t.first];
            sum = sum + n * (double)t.second;
            only = n;
            used++;
        }
        return used == 1 ? only : unit(sum);
    };
    auto put = [&](uint32_t v, Vec dir) {
        const Vec p = inner[v] + dir * width;
        const double ax = std::fabs(dir.x), ay = std::fabs(dir.y), az = std::fabs(dir.z);
        const Vec span{std::max(s.hi.x - s.lo.x, 1e-300), std::max(s.hi.y - s.lo.y, 1e-300), std::max(s.hi.z - s.lo.z, 1e-300)};
        const Vec rel{(p.x - s.lo.x) / span.x, (p.y - s.lo.y) / span.y, (p.z - s.lo.z) / span.z};
        double u = rel.x, w = rel.y;
        if (ax >= ay && ax >= az) { u = rel.z; w = rel.y; }
        else if (ay >= az) { u = rel.x; w = rel.z; }
        return b.vertex(p, dir, std::max(0.0, std::min(1.0, u)), std::max(0.0, std::min(1.0, w)));
    };

    for (size_t f = 0; f < n_faces; f++) {
        const uint32_t first = (uint32_t)(b.positions.size() / 3);
        for (const Corner& c : s.faces[f]) put(c.place, normal[f]);
        for (size_t i = 1; i + 1 < s.faces[f].size(); i++) b.triangle(first, first + (uint32_t)i, first + (uint32_t)i + 1);
    }
    for (const auto& e : face_of) {
        const uint32_t va = e.first.first, vb = e.first.second, f = e.second, g = face_of[{vb, va}];
        if (f > g) continue;
        std::vector<uint32_t> row_a, row_b;
        for (int k = 0; k <= segments; k++) {
            const Vec dir = blend(f, segments - k, g, k, f, 0);
            row_a.push_back(put(va, dir));
            row_b.push_back(put(vb, dir));
        }
        for (int k = 0; k < segments; k++) {
            b.triangle(row_a[k], row_a[k + 1], row_b[k]);
            b.triangle(row_a[k + 1], row_b[k + 1], row_b[k]);
        }
    }
    for (size_t v = 0; v < n_places; v++) {
        const auto& faces = around[v];
        if (faces.empty()) continue;
        auto patch = [&](uint32_t fa, uint32_t fb, uint32_t fc) {
            std::vector<std::vector<uint32_t>> grid(segments + 1);
            for (int i = 0; i <= segments; i++)
                for (int j = 0; i + j <= segments; j++) grid[i].push_back(put((uint32_t)v, blend(fa, segments - i - j, fb, i, fc, j)));
            for (int i = 0; i < segments; i++)
                for (int j = 0; i + j < segments; j++) {
                    b.triangle(grid[i][j], grid[i + 1][j], grid[i][j + 1]);
                    if (i + j < segments - 1) b.triangle(grid[i + 1][j], grid[i + 1][j + 1], grid[i][j + 1]);
                }
        };
        if (faces.size() == 3) {
            patch(faces[0], faces[1], faces[2]);
        } else {
            Vec sum;
            for (uint32_t g : faces) sum = sum + normal[g];
            extra = unit(sum);
            for (size_t k = 0; k < faces.size(); k++) patch((uint32_t)n_faces, faces[k], faces[(k + 1) % faces.size()]);
        }
    }
    return finish(b, fn);
}

// ── grids ───────────────────────────────────────────────

const double kMostGridNumbers = 16000000;

struct Grid {
    int n[3] = {0, 0, 0};
    const std::vector<double>* numbers = nullptr;
    double at(int x, int y, int z) const { return (*numbers)[(size_t)x + (size_t)n[0] * ((size_t)y + (size_t)n[1] * (size_t)z)]; }
};

Grid grid_of(Options& o, const char* array_name, int fewest, const char* fn) {
    Grid g;
    const std::vector<double>* size = o.points("size", 1, 1, "number");
    g.numbers = o.points(array_name, 1, 1, "number");
    if (!size) fail(fn, quoted(o.operation) + " needs \"size\"");
    if (size->size() != 3) fail(fn, "\"size\" must be three whole numbers");
    double all = 1;
    for (int k = 0; k < 3; k++) {
        const double d = (*size)[k];
        if (d != std::floor(d) || d < fewest || d > kMostGridNumbers)
            fail(fn, "\"size\" must be three whole numbers of at least " + std::to_string(fewest));
        g.n[k] = (int)d;
        all *= d;
    }
    if (all > kMostGridNumbers) fail(fn, "a grid has at most 16000000 numbers");
    if (!g.numbers) fail(fn, quoted(o.operation) + " needs " + quoted(array_name));
    if ((double)g.numbers->size() != all)
        fail(fn, quoted(array_name) + " must hold " + std::to_string((long long)all) + " numbers for this \"size\", not " +
                     std::to_string(g.numbers->size()));
    return g;
}

void room_for(const Built& b, const char* fn) {
    if (b.positions.size() / 3 > kMostVertices || b.indices.size() / 3 > kMostVertices)
        fail(fn, "the result would have more than " + std::to_string(kMostVertices) + " vertices or triangles");
}

// Two of the three coordinates of a place, measured across a box: the two
// its normal leans on least.
void box_uv(Vec p, Vec dir, Vec lo, Vec hi, double& u, double& w) {
    const double ax = std::fabs(dir.x), ay = std::fabs(dir.y), az = std::fabs(dir.z);
    const Vec span{std::max(hi.x - lo.x, 1e-300), std::max(hi.y - lo.y, 1e-300), std::max(hi.z - lo.z, 1e-300)};
    const Vec rel{(p.x - lo.x) / span.x, (p.y - lo.y) / span.y, (p.z - lo.z) / span.z};
    u = rel.x;
    w = rel.y;
    if (ax >= ay && ax >= az) { u = rel.z; w = rel.y; }
    else if (ay >= az) { u = rel.x; w = rel.z; }
    u = std::max(0.0, std::min(1.0, u));
    w = std::max(0.0, std::min(1.0, w));
}

int64_t voxels(Options& o, const char* fn) {
    const Grid g = grid_of(o, "cells", 1, fn);
    const double scale = o.number("scale", 1);
    o.done();
    if (!(scale > 0)) fail(fn, "\"scale\" must be above 0");
    bool any = false;
    for (double d : *g.numbers)
        if (d != 0) { any = true; break; }
    if (!any) fail(fn, "\"cells\" has no filled cell");

    Built b;
    for (int d = 0; d < 3; d++) {
        const int u = (d + 1) % 3, v = (d + 2) % 3;
        const int nu = g.n[u], nv = g.n[v];
        // What shows in one plane across d: the number of the cell whose
        // side it is, and which way the side faces.
        std::vector<double> kind((size_t)nu * nv);
        std::vector<signed char> facing((size_t)nu * nv);
        for (int q = 0; q <= g.n[d]; q++) {
            for (int j = 0; j < nv; j++)
                for (int i = 0; i < nu; i++) {
                    int c[3];
                    c[u] = i;
                    c[v] = j;
                    c[d] = q - 1;
                    const double below = q > 0 ? g.at(c[0], c[1], c[2]) : 0.0;
                    c[d] = q;
                    const double above = q < g.n[d] ? g.at(c[0], c[1], c[2]) : 0.0;
                    const size_t at = (size_t)i + (size_t)nu * j;
                    facing[at] = 0;
                    if ((below != 0) == (above != 0)) continue;
                    facing[at] = below != 0 ? 1 : -1;
                    kind[at] = below != 0 ? below : above;
                }
            for (int j = 0; j < nv; j++)
                for (int i = 0; i < nu; i++) {
                    const size_t at = (size_t)i + (size_t)nu * j;
                    if (!facing[at]) continue;
                    const signed char way = facing[at];
                    const double what = kind[at];
                    auto same = [&](int ii, int jj) {
                        const size_t k = (size_t)ii + (size_t)nu * jj;
                        return facing[k] == way && kind[k] == what;
                    };
                    int w = 1, h = 1;
                    while (i + w < nu && same(i + w, j)) w++;
                    bool grows = true;
                    while (j + h < nv && grows) {
                        for (int k = 0; k < w && grows; k++) grows = same(i + k, j + h);
                        if (grows) h++;
                    }
                    for (int jj = 0; jj < h; jj++)
                        for (int ii = 0; ii < w; ii++) facing[(size_t)(i + ii) + (size_t)nu * (j + jj)] = 0;
                    auto corner = [&](int ii, int jj, double tu, double tv) {
                        double p[3];
                        p[u] = ii * scale;
                        p[v] = jj * scale;
                        p[d] = q * scale;
                        double n[3] = {0, 0, 0};
                        n[d] = way;
                        return b.vertex({p[0], p[1], p[2]}, {n[0], n[1], n[2]}, tu, tv);
                    };
                    const uint32_t a = corner(i, j, 0, 0), c1 = corner(i + w, j, 1, 0), c2 = corner(i + w, j + h, 1, 1),
                                   c3 = corner(i, j + h, 0, 1);
                    if (way > 0) {
                        b.triangle(a, c1, c2);
                        b.triangle(a, c2, c3);
                    } else {
                        b.triangle(a, c2, c1);
                        b.triangle(a, c3, c2);
                    }
                    room_for(b, fn);
                }
            room_for(b, fn);
        }
    }
    return finish(b, fn);
}

int64_t field(Options& o, const char* fn) {
    const Grid g = grid_of(o, "values", 2, fn);
    const double level = o.number("level", 0);
    const double spacing = o.number("spacing", 1);
    const std::vector<double>* origin = o.points("origin", 1, 1, "number");
    o.done();
    if (!(spacing > 0)) fail(fn, "\"spacing\" must be above 0");
    if (origin && origin->size() != 3) fail(fn, "\"origin\" must be three numbers");
    const Vec base = origin ? Vec{(*origin)[0], (*origin)[1], (*origin)[2]} : Vec{};
    bool inside_any = false, outside_any = false;
    for (double d : *g.numbers) {
        if (d < level) inside_any = true;
        else outside_any = true;
    }
    if (!inside_any) fail(fn, "no point of \"values\" is below the level, so there is no surface");
    if (!outside_any) fail(fn, "every point of \"values\" is below the level, so there is no surface");

    auto slope = [&](int x, int y, int z) {
        auto along = [&](int axis) {
            int c[3] = {x, y, z};
            const int here = c[axis];
            c[axis] = std::min(here + 1, g.n[axis] - 1);
            const int up = c[axis];
            const double after = g.at(c[0], c[1], c[2]);
            c[axis] = std::max(here - 1, 0);
            const double before = g.at(c[0], c[1], c[2]);
            return (after - before) / (double)(up - c[axis]);
        };
        return Vec{along(0), along(1), along(2)};
    };

    Built b;
    std::map<uint64_t, uint32_t> on_edge;
    const uint64_t points_all = (uint64_t)g.n[0] * g.n[1] * g.n[2];
    auto number_of = [&](const int c[3]) { return (uint64_t)c[0] + (uint64_t)g.n[0] * ((uint64_t)c[1] + (uint64_t)g.n[1] * (uint64_t)c[2]); };
    // The vertex on the grid edge from an inside point to an outside one.
    auto crossing = [&](const int in[3], const int out[3]) {
        const uint64_t a = number_of(in), c = number_of(out);
        const uint64_t key = a < c ? a * points_all + c : c * points_all + a;
        auto found = on_edge.find(key);
        if (found != on_edge.end()) return found->second;
        const double va = g.at(in[0], in[1], in[2]), vc = g.at(out[0], out[1], out[2]);
        const double t = (level - va) / (vc - va);
        const Vec p = base + Vec{(in[0] + (out[0] - in[0]) * t) * spacing, (in[1] + (out[1] - in[1]) * t) * spacing,
                                 (in[2] + (out[2] - in[2]) * t) * spacing};
        Vec n = unit(slope(in[0], in[1], in[2]) * (1 - t) + slope(out[0], out[1], out[2]) * t);
        if (!(length(n) > 0)) n = unit(Vec{(double)(out[0] - in[0]), (double)(out[1] - in[1]), (double)(out[2] - in[2])});
        return on_edge[key] = b.vertex(p, n, 0, 0);
    };
    auto place = [&](uint32_t i) { return Vec{b.positions[3 * i], b.positions[3 * i + 1], b.positions[3 * i + 2]}; };
    // A triangle whose front faces from the inside point to the outside one.
    auto emit = [&](uint32_t a, uint32_t c, uint32_t d, const int in[3], const int out[3]) {
        const Vec pa = place(a), pc = place(c), pd = place(d);
        const Vec n = cross(pc - pa, pd - pa);
        if (!(length(n) > 0)) return;
        const Vec away{(double)(out[0] - in[0]), (double)(out[1] - in[1]), (double)(out[2] - in[2])};
        if (dot(n, away) >= 0) b.triangle(a, c, d);
        else b.triangle(a, d, c);
        room_for(b, fn);
    };
    static const int kTets[6][4] = {{0, 1, 3, 7}, {0, 3, 2, 7}, {0, 2, 6, 7}, {0, 6, 4, 7}, {0, 4, 5, 7}, {0, 5, 1, 7}};
    for (int z = 0; z + 1 < g.n[2]; z++) {
        for (int y = 0; y + 1 < g.n[1]; y++)
            for (int x = 0; x + 1 < g.n[0]; x++) {
                int corner[8][3];
                bool in[8];
                int n_in = 0;
                for (int k = 0; k < 8; k++) {
                    corner[k][0] = x + (k & 1);
                    corner[k][1] = y + ((k >> 1) & 1);
                    corner[k][2] = z + ((k >> 2) & 1);
                    in[k] = g.at(corner[k][0], corner[k][1], corner[k][2]) < level;
                    n_in += in[k];
                }
                if (n_in == 0 || n_in == 8) continue;
                for (const auto& tet : kTets) {
                    int inside[4], outside[4], ni = 0, no = 0;
                    for (int k = 0; k < 4; k++) {
                        if (in[tet[k]]) inside[ni++] = tet[k];
                        else outside[no++] = tet[k];
                    }
                    if (ni == 0 || ni == 4) continue;
                    if (ni == 1) {
                        emit(crossing(corner[inside[0]], corner[outside[0]]), crossing(corner[inside[0]], corner[outside[1]]),
                             crossing(corner[inside[0]], corner[outside[2]]), corner[inside[0]], corner[outside[0]]);
                    } else if (ni == 3) {
                        emit(crossing(corner[inside[0]], corner[outside[0]]), crossing(corner[inside[1]], corner[outside[0]]),
                             crossing(corner[inside[2]], corner[outside[0]]), corner[inside[0]], corner[outside[0]]);
                    } else {
                        const uint32_t p00 = crossing(corner[inside[0]], corner[outside[0]]);
                        const uint32_t p01 = crossing(corner[inside[0]], corner[outside[1]]);
                        const uint32_t p10 = crossing(corner[inside[1]], corner[outside[0]]);
                        const uint32_t p11 = crossing(corner[inside[1]], corner[outside[1]]);
                        emit(p00, p01, p11, corner[inside[0]], corner[outside[0]]);
                        emit(p00, p11, p10, corner[inside[0]], corner[outside[0]]);
                    }
                }
            }
        room_for(b, fn);
    }
    if (b.indices.empty()) fail(fn, "the field gives no surface");
    Vec lo = place(0), hi = lo;
    const uint32_t n_vertices = (uint32_t)(b.positions.size() / 3);
    for (uint32_t i = 1; i < n_vertices; i++) {
        const Vec p = place(i);
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    for (uint32_t i = 0; i < n_vertices; i++)
        box_uv(place(i), Vec{b.normals[3 * i], b.normals[3 * i + 1], b.normals[3 * i + 2]}, lo, hi, b.uvs[2 * i], b.uvs[2 * i + 1]);
    return finish(b, fn);
}

// ── two solids together ─────────────────────────────────

const size_t kMostCutTriangles = 20000;
const size_t kMostCuts = 1000000;

struct Cut {
    struct Point {
        Vec p, n;
        double u = 0, v = 0;
    };
    struct Plane {
        Vec normal;
        double w = 0;
    };
    struct Piece {
        std::vector<Point> points;
        Plane plane;
    };
    struct Node {
        Plane plane;
        bool has_plane = false;
        int front = -1, back = -1;
        std::vector<Piece> pieces;
    };
    // A tree of planes; node 0 is its top.
    struct Tree {
        std::vector<Node> nodes;
    };

    double grain = 1e-9;
    const char* fn = "";
    mutable size_t cuts = 0;

    static void flip(Piece& piece) {
        std::reverse(piece.points.begin(), piece.points.end());
        for (Point& p : piece.points) p.n = p.n * -1.0;
        piece.plane.normal = piece.plane.normal * -1.0;
        piece.plane.w = -piece.plane.w;
    }

    // Sorts a piece by a plane: whole in front or behind, in the plane
    // (then by the way it faces), or cut into a front and a back part.
    void split(const Plane& plane, const Piece& piece, std::vector<Piece>& same_front, std::vector<Piece>& same_back,
               std::vector<Piece>& front, std::vector<Piece>& back) const {
        enum { kIn = 0, kFront = 1, kBack = 2, kBoth = 3 };
        int kind = 0;
        std::vector<int> kinds;
        kinds.reserve(piece.points.size());
        for (const Point& p : piece.points) {
            const double t = dot(plane.normal, p.p) - plane.w;
            const int k = t < -grain ? kBack : (t > grain ? kFront : kIn);
            kind |= k;
            kinds.push_back(k);
        }
        if (kind == kIn) {
            (dot(plane.normal, piece.plane.normal) > 0 ? same_front : same_back).push_back(piece);
        } else if (kind == kFront) {
            front.push_back(piece);
        } else if (kind == kBack) {
            back.push_back(piece);
        } else {
            if (++cuts > kMostCuts) fail(fn, "the two solids cut each other into too many pieces");
            Piece f, b;
            f.plane = b.plane = piece.plane;
            const size_t n = piece.points.size();
            for (size_t i = 0; i < n; i++) {
                const size_t j = (i + 1) % n;
                const Point& pi = piece.points[i];
                const Point& pj = piece.points[j];
                if (kinds[i] != kBack) f.points.push_back(pi);
                if (kinds[i] != kFront) b.points.push_back(pi);
                if ((kinds[i] | kinds[j]) == kBoth) {
                    const double t = (plane.w - dot(plane.normal, pi.p)) / dot(plane.normal, pj.p - pi.p);
                    Point mid;
                    mid.p = pi.p + (pj.p - pi.p) * t;
                    mid.n = pi.n + (pj.n - pi.n) * t;
                    mid.u = pi.u + (pj.u - pi.u) * t;
                    mid.v = pi.v + (pj.v - pi.v) * t;
                    f.points.push_back(mid);
                    b.points.push_back(mid);
                }
            }
            if (f.points.size() >= 3) front.push_back(std::move(f));
            if (b.points.size() >= 3) back.push_back(std::move(b));
        }
    }

    void build(Tree& tree, std::vector<Piece> pieces, const char* fn) const {
        if (tree.nodes.empty()) tree.nodes.emplace_back();
        std::vector<std::pair<int, std::vector<Piece>>> todo;
        todo.emplace_back(0, std::move(pieces));
        while (!todo.empty()) {
            const int at = todo.back().first;
            std::vector<Piece> mine = std::move(todo.back().second);
            todo.pop_back();
            if (mine.empty()) continue;
            if (!tree.nodes[at].has_plane) {
                tree.nodes[at].plane = mine[0].plane;
                tree.nodes[at].has_plane = true;
            }
            std::vector<Piece> front, back;
            const Plane plane = tree.nodes[at].plane;
            for (const Piece& piece : mine) split(plane, piece, tree.nodes[at].pieces, tree.nodes[at].pieces, front, back);
            if (!front.empty()) {
                if (tree.nodes[at].front < 0) {
                    tree.nodes[at].front = (int)tree.nodes.size();
                    tree.nodes.emplace_back();
                }
                todo.emplace_back(tree.nodes[at].front, std::move(front));
            }
            if (!back.empty()) {
                if (tree.nodes[at].back < 0) {
                    tree.nodes[at].back = (int)tree.nodes.size();
                    tree.nodes.emplace_back();
                }
                todo.emplace_back(tree.nodes[at].back, std::move(back));
            }
        }
    }

    static void invert(Tree& tree) {
        for (Node& node : tree.nodes) {
            for (Piece& piece : node.pieces) flip(piece);
            node.plane.normal = node.plane.normal * -1.0;
            node.plane.w = -node.plane.w;
            std::swap(node.front, node.back);
        }
    }

    // The parts of the pieces that are not inside the solid of the tree.
    std::vector<Piece> clipped(const Tree& tree, std::vector<Piece> pieces) const {
        if (tree.nodes.empty() || !tree.nodes[0].has_plane) return pieces;
        std::vector<Piece> kept;
        std::vector<std::pair<int, std::vector<Piece>>> todo;
        todo.emplace_back(0, std::move(pieces));
        while (!todo.empty()) {
            const int at = todo.back().first;
            const std::vector<Piece> mine = std::move(todo.back().second);
            todo.pop_back();
            const Node& node = tree.nodes[at];
            if (!node.has_plane) {
                kept.insert(kept.end(), mine.begin(), mine.end());
                continue;
            }
            std::vector<Piece> front, back;
            for (const Piece& piece : mine) split(node.plane, piece, front, back, front, back);
            if (node.front >= 0) todo.emplace_back(node.front, std::move(front));
            else kept.insert(kept.end(), front.begin(), front.end());
            if (node.back >= 0) todo.emplace_back(node.back, std::move(back));
        }
        return kept;
    }

    void clip_to(Tree& tree, const Tree& other) const {
        for (Node& node : tree.nodes) node.pieces = clipped(other, std::move(node.pieces));
    }

    static std::vector<Piece> all(const Tree& tree) {
        std::vector<Piece> out;
        for (const Node& node : tree.nodes) out.insert(out.end(), node.pieces.begin(), node.pieces.end());
        return out;
    }
};

// The triangles of a geometry, or of a mesh in its world, as pieces.
std::vector<Cut::Piece> pieces_of(Options& o, const char* name, const char* fn) {
    const Prop* p = o.value(name);
    if (!p) fail(fn, quoted(o.operation) + " needs " + quoted(name));
    if (p->type != Prop::Number || !std::isfinite(p->number) || p->number != std::floor(p->number) || std::fabs(p->number) > 9e15)
        fail(fn, quoted(name) + " must be the handle of a geometry or of a mesh");
    const int64_t handle = (int64_t)p->number;
    const Object* given = find(handle);
    double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const Object* geometry = given;
    if (given && given->kind == Kind::Mesh) {
        geometry = find(given->geometry);
        if (!geometry) fail(fn, "the mesh of " + quoted(name) + " has no geometry");
        world_matrix(handle, m);
    }
    if (!geometry || !is_geometry(geometry->kind)) fail(fn, quoted(name) + " must be the handle of a geometry or of a mesh");
    const Shape& shape = shape_of(*geometry);
    if (shape.indices.size() / 3 > kMostCutTriangles)
        fail(fn, "the two solids together have more than " + std::to_string(kMostCutTriangles) + " triangles");
    // Normals go with the cofactors of the matrix; a mirror turns the triangles over.
    const double c[9] = {m[5] * m[10] - m[9] * m[6], m[9] * m[2] - m[1] * m[10], m[1] * m[6] - m[5] * m[2],
                         m[8] * m[6] - m[4] * m[10], m[0] * m[10] - m[8] * m[2], m[4] * m[2] - m[0] * m[6],
                         m[4] * m[9] - m[8] * m[5], m[8] * m[1] - m[0] * m[9], m[0] * m[5] - m[4] * m[1]};
    const double det = m[0] * c[0] + m[4] * c[1] + m[8] * c[2];
    if (!std::isfinite(det) || det == 0) fail(fn, "the mesh of " + quoted(name) + " is scaled to nothing");
    std::vector<Cut::Piece> out;
    for (size_t t = 0; t + 2 < shape.indices.size(); t += 3) {
        Cut::Piece piece;
        for (int k = 0; k < 3; k++) {
            const uint32_t i = shape.indices[t + (det < 0 ? 2 - k : k)];
            const double x = shape.positions[3 * i], y = shape.positions[3 * i + 1], z = shape.positions[3 * i + 2];
            Cut::Point point;
            point.p = {m[0] * x + m[4] * y + m[8] * z + m[12], m[1] * x + m[5] * y + m[9] * z + m[13],
                       m[2] * x + m[6] * y + m[10] * z + m[14]};
            if (3 * (size_t)i + 2 < shape.normals.size()) {
                const double nx = shape.normals[3 * i], ny = shape.normals[3 * i + 1], nz = shape.normals[3 * i + 2];
                point.n = unit(Vec{c[0] * nx + c[3] * ny + c[6] * nz, c[1] * nx + c[4] * ny + c[7] * nz,
                                   c[2] * nx + c[5] * ny + c[8] * nz} * (det < 0 ? -1.0 : 1.0));
            }
            if (2 * (size_t)i + 1 < shape.uvs.size()) {
                point.u = shape.uvs[2 * i];
                point.v = shape.uvs[2 * i + 1];
            }
            if (!std::isfinite(point.p.x) || !std::isfinite(point.p.y) || !std::isfinite(point.p.z))
                fail(fn, "a vertex of " + quoted(name) + " is not at a finite place");
            piece.points.push_back(point);
        }
        const Vec n = cross(piece.points[1].p - piece.points[0].p, piece.points[2].p - piece.points[0].p);
        if (!(length(n) > 0)) continue;
        piece.plane.normal = unit(n);
        piece.plane.w = dot(piece.plane.normal, piece.points[0].p);
        out.push_back(std::move(piece));
    }
    if (out.empty()) fail(fn, quoted(name) + " has no triangle");
    return out;
}

int64_t combine(Options& o, int how, const char* fn) {
    std::vector<Cut::Piece> first = pieces_of(o, "a", fn);
    std::vector<Cut::Piece> second = pieces_of(o, "b", fn);
    o.done();
    if (first.size() + second.size() > kMostCutTriangles)
        fail(fn, "the two solids together have more than " + std::to_string(kMostCutTriangles) + " triangles");
    Cut cut;
    cut.fn = fn;
    double reach = 0;
    for (const auto* list : {&first, &second})
        for (const Cut::Piece& piece : *list)
            for (const Cut::Point& p : piece.points) reach = std::max({reach, std::fabs(p.p.x), std::fabs(p.p.y), std::fabs(p.p.z)});
    cut.grain = std::max(reach, 1e-300) * 1e-9;

    Cut::Tree a, b;
    cut.build(a, std::move(first), fn);
    cut.build(b, std::move(second), fn);
    if (how == 0) {
        cut.clip_to(a, b);
        cut.clip_to(b, a);
        Cut::invert(b);
        cut.clip_to(b, a);
        Cut::invert(b);
        cut.build(a, Cut::all(b), fn);
    } else if (how == 1) {
        Cut::invert(a);
        cut.clip_to(a, b);
        cut.clip_to(b, a);
        Cut::invert(b);
        cut.clip_to(b, a);
        Cut::invert(b);
        cut.build(a, Cut::all(b), fn);
        Cut::invert(a);
    } else {
        Cut::invert(a);
        cut.clip_to(b, a);
        Cut::invert(b);
        cut.clip_to(a, b);
        cut.clip_to(b, a);
        cut.build(a, Cut::all(b), fn);
        Cut::invert(a);
    }

    Built out;
    for (const Cut::Piece& piece : Cut::all(a)) {
        const uint32_t first_vertex = (uint32_t)(out.positions.size() / 3);
        for (const Cut::Point& p : piece.points) {
            Vec n = unit(p.n);
            if (!(length(n) > 0)) n = piece.plane.normal;
            out.vertex(p.p, n, std::max(0.0, std::min(1.0, p.u)), std::max(0.0, std::min(1.0, p.v)));
        }
        for (size_t i = 1; i + 1 < piece.points.size(); i++) {
            const Vec area = cross(piece.points[i].p - piece.points[0].p, piece.points[i + 1].p - piece.points[0].p);
            if (length(area) > 0) out.triangle(first_vertex, first_vertex + (uint32_t)i, first_vertex + (uint32_t)i + 1);
        }
        room_for(out, fn);
    }
    if (out.indices.empty()) fail(fn, "nothing is left of the two solids");
    return finish(out, fn);
}

// ── text ────────────────────────────────────────────────────────────────

const size_t kMostCharacters = 10000;
// The most the squares of the corners of all different letters of a text add up to.
const double kMostTextWork = 2e9;

// A part of a glyph: an outline, counter-clockwise, with its holes,
// clockwise, and the triangles of its face.
struct GlyphPart {
    std::vector<P2> pts;
    std::vector<size_t> starts;
    std::vector<uint32_t> tris;
};

struct GlyphShape {
    std::vector<GlyphPart> parts;
    double advance = 0;
};

GlyphShape shape_of_glyph(const GlyphOutline& outline) {
    GlyphShape shape;
    shape.advance = outline.advance;
    const size_t n = outline.contours.size();
    std::vector<std::vector<P2>> rings(n);
    std::vector<double> areas(n);
    for (size_t i = 0; i < n; i++) {
        for (const auto& p : outline.contours[i]) rings[i].push_back({p[0], p[1]});
        areas[i] = area_of(rings[i]);
    }
    // The outlines turn the way the largest one that lies in no other turns.
    double sign = 0, largest = 0;
    for (size_t i = 0; i < n; i++) {
        bool top = true;
        for (size_t k = 0; k < n && top; k++)
            if (k != i && holds(rings[k], rings[i][0])) top = false;
        if (top && std::fabs(areas[i]) > largest) {
            largest = std::fabs(areas[i]);
            sign = areas[i] > 0 ? 1 : -1;
        }
    }
    if (sign == 0) sign = -1;
    std::vector<size_t> outer;
    for (size_t i = 0; i < n; i++)
        if (areas[i] * sign > 0) outer.push_back(i);
    std::vector<std::vector<size_t>> holes(outer.size());
    for (size_t i = 0; i < n; i++) {
        if (areas[i] * sign > 0) continue;
        size_t home = outer.size();
        for (size_t k = 0; k < outer.size(); k++)
            if (holds(rings[outer[k]], rings[i][0]) &&
                (home == outer.size() || std::fabs(areas[outer[k]]) < std::fabs(areas[outer[home]])))
                home = k;
        if (home != outer.size()) holes[home].push_back(i);
    }
    for (size_t k = 0; k < outer.size(); k++) {
        GlyphPart part;
        std::vector<P2> ring = rings[outer[k]];
        if (areas[outer[k]] < 0) std::reverse(ring.begin(), ring.end());
        part.starts.push_back(0);
        part.pts = ring;
        for (size_t h : holes[k]) {
            std::vector<P2> hole = rings[h];
            if (areas[h] > 0) std::reverse(hole.begin(), hole.end());
            part.starts.push_back(part.pts.size());
            part.pts.insert(part.pts.end(), hole.begin(), hole.end());
        }
        part.tris = triangulate(part.pts, part.starts);
        shape.parts.push_back(std::move(part));
    }
    return shape;
}

int64_t text(Options& o, const char* fn) {
    const Prop* said = o.value("text");
    if (!said || said->type != Prop::Text) fail(fn, "\"text\" needs \"text\", the letters to make");
    const Prop* file = o.value("font");
    if (file && file->type != Prop::Text) fail(fn, "\"font\" must be the path of a font file");
    const Prop* side = o.value("align");
    if (side && side->type != Prop::Text) fail(fn, "\"align\" must be \"left\", \"center\" or \"right\"");
    const std::string align = side ? side->text : "left";
    if (align != "left" && align != "center" && align != "right")
        fail(fn, "\"align\" must be \"left\", \"center\" or \"right\"");
    const double size = o.number("size", 1);
    const double depth = o.number("depth", 0.2);
    const double bevel = o.number("bevel", 0);
    const int segments = o.whole("segments", 6, 1, 32);
    const double spacing = o.number("spacing", 0);
    const double linespacing = o.number("linespacing", 1);
    o.done();
    if (!(size > 0)) fail(fn, "\"size\" must be above 0");
    if (!(depth > 0)) fail(fn, "\"depth\" must be above 0");
    if (!(bevel >= 0) || !(bevel < depth / 2)) fail(fn, "\"bevel\" must be from 0 to less than half the depth");
    if (!(linespacing > 0)) fail(fn, "\"linespacing\" must be above 0");
    if (!std::isfinite(spacing)) fail(fn, "\"spacing\" must be a finite number");

    std::vector<uint32_t> letters;
    if (!characters_of(said->text, letters)) fail(fn, "\"text\" is not valid UTF-8");
    if (letters.size() > kMostCharacters)
        fail(fn, "\"text\" has more than " + std::to_string(kMostCharacters) + " characters");

    std::string path = file ? file->text : "";
    if (path.empty()) {
        path = default_font_path();
        if (path.empty()) fail(fn, "the font that comes with jdBasic is not found, give \"font\"");
    }

    Built b;
    std::vector<uint32_t> face_vertices;
    try {
        const Font& font = font_of(path);
        std::map<uint32_t, GlyphShape> shapes;
        // The outlines of all different letters, counted before a face is made.
        std::map<uint32_t, GlyphOutline> outlines;
        double work = 0;
        for (uint32_t c : letters) {
            if (c < 32 || c == 127) continue;
            const uint32_t glyph = font_glyph(font, c);
            if (outlines.count(glyph)) continue;
            const GlyphOutline& outline = outlines[glyph] = font_outline(font, glyph, segments);
            double corners = 0;
            for (const auto& ring : outline.contours) corners += (double)ring.size();
            work += corners * corners;
            if (work > kMostTextWork) throw std::runtime_error("the letters of the text have too many corners");
        }
        auto shape_for = [&](uint32_t letter) -> const GlyphShape& {
            const uint32_t glyph = font_glyph(font, letter);
            auto found = shapes.find(glyph);
            if (found != shapes.end()) return found->second;
            return shapes[glyph] = shape_of_glyph(outlines.at(glyph));
        };
        std::vector<std::vector<uint32_t>> lines(1);
        for (uint32_t c : letters) {
            if (c == 10) lines.emplace_back();
            else if (c >= 32 && c != 127) lines.back().push_back(c);
        }
        const double inset = bevel / size;
        const double cos_sharp = std::cos(30.0 * 3.14159265358979323846 / 180.0);
        for (size_t row = 0; row < lines.size(); row++) {
            double width = 0;
            for (uint32_t c : lines[row]) width += shape_for(c).advance + spacing;
            double pen = align == "center" ? -width / 2 : (align == "right" ? -width : 0);
            const double base = -(double)row * font_line_height(font) * linespacing;
            for (uint32_t c : lines[row]) {
                const GlyphShape& shape = shape_for(c);
                for (const GlyphPart& part : shape.parts) {
                    const size_t n = part.pts.size();
                    check_size((double)(b.positions.size() / 3) + 14.0 * (double)n, (double)(b.indices.size() / 3) + 8.0 * (double)n, fn);
                    // For each corner: the normals of the wall before and after it, and the corner moved in by the bevel.
                    std::vector<P2> before(n), after(n), moved(n);
                    for (size_t ring = 0; ring < part.starts.size(); ring++) {
                        const size_t from = part.starts[ring], to = ring + 1 < part.starts.size() ? part.starts[ring + 1] : n;
                        for (size_t i = from; i < to; i++) {
                            const P2& a = part.pts[i > from ? i - 1 : to - 1];
                            const P2& p = part.pts[i];
                            const P2& d = part.pts[i + 1 < to ? i + 1 : from];
                            const Vec n_in = unit({p.y - a.y, -(p.x - a.x), 0});
                            const Vec n_out = unit({d.y - p.y, -(d.x - p.x), 0});
                            Vec mid = unit(n_in + n_out);
                            if (!(length(mid) > 0)) mid = n_out;
                            const bool smooth = dot(n_in, n_out) > cos_sharp;
                            before[i] = smooth ? P2{mid.x, mid.y} : P2{n_in.x, n_in.y};
                            after[i] = smooth ? P2{mid.x, mid.y} : P2{n_out.x, n_out.y};
                            const double reach = inset / std::max(dot(mid, n_out), 0.5);
                            moved[i] = {p.x - mid.x * reach, p.y - mid.y * reach};
                        }
                    }
                    auto place = [&](const P2& p, double z) { return Vec{(pen + p.x) * size, (base + p.y) * size, z}; };
                    for (int front = 0; front < 2; front++) {
                        const uint32_t first = (uint32_t)(b.positions.size() / 3);
                        for (size_t i = 0; i < n; i++) {
                            face_vertices.push_back(b.vertex(place(moved[i], front ? depth : 0.0), {0, 0, front ? 1.0 : -1.0}, 0, 0));
                        }
                        for (size_t t = 0; t + 2 < part.tris.size(); t += 3) {
                            if (front) b.triangle(first + part.tris[t], first + part.tris[t + 1], first + part.tris[t + 2]);
                            else b.triangle(first + part.tris[t], first + part.tris[t + 2], first + part.tris[t + 1]);
                        }
                    }
                    for (size_t ring = 0; ring < part.starts.size(); ring++) {
                        const size_t from = part.starts[ring], to = ring + 1 < part.starts.size() ? part.starts[ring + 1] : n;
                        for (size_t i = from; i < to; i++) {
                            const size_t j = i + 1 < to ? i + 1 : from;
                            // The strips of this edge from back to front: bevel, wall, bevel.
                            for (int strip = 0; strip < 3; strip++) {
                                if (strip != 1 && !(bevel > 0)) continue;
                                const double z0 = strip == 0 ? 0 : (strip == 1 ? bevel : depth - bevel);
                                const double z1 = strip == 0 ? bevel : (strip == 1 ? depth - bevel : depth);
                                const P2& a_low = strip == 0 ? moved[i] : part.pts[i];
                                const P2& c_low = strip == 0 ? moved[j] : part.pts[j];
                                const P2& a_high = strip == 2 ? moved[i] : part.pts[i];
                                const P2& c_high = strip == 2 ? moved[j] : part.pts[j];
                                const double lean = strip == 0 ? -1.0 : (strip == 1 ? 0.0 : 1.0);
                                const Vec na = unit({after[i].x, after[i].y, lean});
                                const Vec nc = unit({before[j].x, before[j].y, lean});
                                const uint32_t a0 = b.vertex(place(a_low, z0), na, 0, z0 / depth);
                                const uint32_t c0 = b.vertex(place(c_low, z0), nc, 1, z0 / depth);
                                const uint32_t c1 = b.vertex(place(c_high, z1), nc, 1, z1 / depth);
                                const uint32_t a1 = b.vertex(place(a_high, z1), na, 0, z1 / depth);
                                b.triangle(a0, c0, c1);
                                b.triangle(a0, c1, a1);
                            }
                        }
                    }
                }
                pen += shape.advance + spacing;
            }
        }
    } catch (const jdError&) {
        throw;
    } catch (const std::bad_alloc&) {
        fail(fn, "not enough memory for the letters of the text");
    } catch (const std::runtime_error& e) {
        fail(fn, e.what());
    }
    if (b.indices.empty()) fail(fn, "\"text\" draws nothing");

    // On the faces u and v run over the box of the whole text.
    double lo[2] = {0, 0}, hi[2] = {0, 0};
    for (size_t v = 0; v < b.positions.size() / 3; v++)
        for (int axis = 0; axis < 2; axis++) {
            const double d = b.positions[v * 3 + axis];
            lo[axis] = v == 0 ? d : std::min(lo[axis], d);
            hi[axis] = v == 0 ? d : std::max(hi[axis], d);
        }
    for (uint32_t v : face_vertices)
        for (int axis = 0; axis < 2; axis++) {
            const double span = hi[axis] - lo[axis];
            const double part = span > 0 ? (b.positions[(size_t)v * 3 + axis] - lo[axis]) / span : 0;
            b.uvs[(size_t)v * 2 + axis] = std::max(0.0, std::min(1.0, part));
        }
    return finish(b, fn);
}

}  // namespace

int64_t model(const std::string& operation, const ModelOptions& options, const char* fn) {
    Options o{options, operation, fn, {}};
    if (operation == "lathe") return lathe(o, fn);
    if (operation == "extrude") return extrude(o, fn);
    if (operation == "sweep") return sweep(o, fn);
    if (operation == "text") return text(o, fn);
    if (operation == "subdivide") return subdivide(o, fn);
    if (operation == "bevel") return bevel(o, fn);
    if (operation == "voxels") return voxels(o, fn);
    if (operation == "field") return field(o, fn);
    if (operation == "union") return combine(o, 0, fn);
    if (operation == "subtract") return combine(o, 1, fn);
    if (operation == "intersect") return combine(o, 2, fn);
    fail(fn, "there is no operation " + quoted(operation) + "; there are lathe, extrude, text, sweep, subdivide, bevel, voxels, field, union, subtract and intersect");
}

}  // namespace scene
#endif
