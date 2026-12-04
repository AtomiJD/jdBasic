#ifdef OPENGL
#include "scene_model.h"
#include "errors.h"

#include <algorithm>
#include <cmath>

namespace scene {

namespace {

const double kTwoPi = 6.283185307179586476925286766559;
const size_t kMostCorners = 10000;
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
            bool free_way = true;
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

int64_t extrude(Options& o, const char* fn) {
    const Rings r = rings_of(o, fn);
    const double depth = o.number("depth", 1);
    o.done();
    if (!(depth > 0)) fail(fn, "\"depth\" must be above 0");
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

}  // namespace

int64_t model(const std::string& operation, const ModelOptions& options, const char* fn) {
    Options o{options, operation, fn, {}};
    if (operation == "lathe") return lathe(o, fn);
    if (operation == "extrude") return extrude(o, fn);
    if (operation == "sweep") return sweep(o, fn);
    fail(fn, "there is no operation " + quoted(operation) + "; there are \"lathe\", \"extrude\" and \"sweep\"");
}

}  // namespace scene
#endif
