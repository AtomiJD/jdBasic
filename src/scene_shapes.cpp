#ifdef OPENGL
#include "scene_core.h"

#include <cmath>

// The triangles of every geometry kind. No GL in here: the numbers also
// answer "bounds" and "vertices" without a window.

namespace scene {

namespace {

const double kTwoPi = 6.28318530717958647692;

struct Builder {
    Shape& s;

    uint32_t vertex(double x, double y, double z, double nx, double ny, double nz, double u, double v) {
        s.positions.push_back(x); s.positions.push_back(y); s.positions.push_back(z);
        s.normals.push_back((float)nx); s.normals.push_back((float)ny); s.normals.push_back((float)nz);
        s.uvs.push_back((float)u); s.uvs.push_back((float)v);
        return (uint32_t)(s.positions.size() / 3 - 1);
    }
    void triangle(uint32_t a, uint32_t b, uint32_t c) {
        s.indices.push_back(a); s.indices.push_back(b); s.indices.push_back(c);
    }
};

void normalize(double v[3]) {
    double len = std::sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (len > 0 && std::isfinite(len)) { v[0] /= len; v[1] /= len; v[2] /= len; }
    else { v[0] = 0; v[1] = 0; v[2] = 1; }
}

// Six faces of two triangles each, every face with its own four corners so
// that normals and texture coordinates do not blend over an edge.
void build_box(const Object& o, Builder& b) {
    static const double faces[6][3][3] = {
        // normal        u             v            (u x v = normal)
        {{ 1, 0, 0}, { 0, 0, -1}, {0, 1,  0}},
        {{-1, 0, 0}, { 0, 0,  1}, {0, 1,  0}},
        {{ 0, 1, 0}, { 1, 0,  0}, {0, 0, -1}},
        {{ 0,-1, 0}, { 1, 0,  0}, {0, 0,  1}},
        {{ 0, 0, 1}, { 1, 0,  0}, {0, 1,  0}},
        {{ 0, 0,-1}, {-1, 0,  0}, {0, 1,  0}},
    };
    static const int corner_signs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const double half[3] = {o.width * 0.5, o.height * 0.5, o.depth * 0.5};
    for (auto& face : faces) {
        uint32_t corner[4];
        for (int c = 0; c < 4; c++) {
            double p[3];
            for (int axis = 0; axis < 3; axis++)
                p[axis] = (face[0][axis] + corner_signs[c][0] * face[1][axis] + corner_signs[c][1] * face[2][axis]) * half[axis];
            corner[c] = b.vertex(p[0], p[1], p[2], face[0][0], face[0][1], face[0][2],
                                 corner_signs[c][0] > 0 ? 1 : 0, corner_signs[c][1] > 0 ? 1 : 0);
        }
        b.triangle(corner[0], corner[1], corner[2]);
        b.triangle(corner[0], corner[2], corner[3]);
    }
}

void build_sphere(const Object& o, Builder& b) {
    const int around = o.segments_a, down = o.segments_b;
    for (int iy = 0; iy <= down; iy++) {
        double v = (double)iy / down;
        for (int ix = 0; ix <= around; ix++) {
            double u = (double)ix / around;
            double n[3] = {-std::cos(u * kTwoPi) * std::sin(v * kTwoPi * 0.5), std::cos(v * kTwoPi * 0.5),
                           std::sin(u * kTwoPi) * std::sin(v * kTwoPi * 0.5)};
            b.vertex(n[0] * o.radius, n[1] * o.radius, n[2] * o.radius, n[0], n[1], n[2], u, 1 - v);
        }
    }
    for (int iy = 0; iy < down; iy++)
        for (int ix = 0; ix < around; ix++) {
            uint32_t a = (uint32_t)(iy * (around + 1) + ix + 1), bb = (uint32_t)(iy * (around + 1) + ix);
            uint32_t c = (uint32_t)((iy + 1) * (around + 1) + ix), d = (uint32_t)((iy + 1) * (around + 1) + ix + 1);
            if (iy != 0) b.triangle(a, bb, d);
            if (iy != down - 1) b.triangle(bb, c, d);
        }
}

void build_plane(const Object& o, Builder& b) {
    const int across = o.segments_a, up = o.segments_b;
    for (int iy = 0; iy <= up; iy++)
        for (int ix = 0; ix <= across; ix++) {
            double u = (double)ix / across, v = 1 - (double)iy / up;
            b.vertex((u - 0.5) * o.width, (v - 0.5) * o.height, 0, 0, 0, 1, u, v);
        }
    for (int iy = 0; iy < up; iy++)
        for (int ix = 0; ix < across; ix++) {
            uint32_t a = (uint32_t)(ix + (across + 1) * iy), bb = (uint32_t)(ix + (across + 1) * (iy + 1));
            uint32_t c = (uint32_t)(ix + 1 + (across + 1) * (iy + 1)), d = (uint32_t)(ix + 1 + (across + 1) * iy);
            b.triangle(a, bb, d);
            b.triangle(bb, c, d);
        }
}

void build_disc(const Object& o, Builder& b) {
    const int around = o.segments_a;
    const uint32_t centre = b.vertex(0, 0, 0, 0, 0, 1, 0.5, 0.5);
    for (int x = 0; x <= around; x++) {
        const double theta = (double)x / around * kTwoPi, c = std::cos(theta), s = std::sin(theta);
        b.vertex(o.radius * c, o.radius * s, 0, 0, 0, 1, c * 0.5 + 0.5, s * 0.5 + 0.5);
    }
    for (int x = 1; x <= around; x++) b.triangle(centre, centre + x, centre + x + 1);
}

void build_cylinder_end(const Object& o, Builder& b, bool top) {
    const int around = o.segments_a;
    const double radius = top ? o.radius : o.radius2, sign = top ? 1 : -1, y = o.height * 0.5 * sign;
    uint32_t centre = 0, rim = 0;
    for (int x = 0; x < around; x++) {
        uint32_t made = b.vertex(0, y, 0, 0, sign, 0, 0.5, 0.5);
        if (x == 0) centre = made;
    }
    for (int x = 0; x <= around; x++) {
        double theta = (double)x / around * kTwoPi, c = std::cos(theta), s = std::sin(theta);
        uint32_t made = b.vertex(radius * s, y, radius * c, 0, sign, 0, c * 0.5 + 0.5, s * 0.5 * sign + 0.5);
        if (x == 0) rim = made;
    }
    for (int x = 0; x < around; x++) {
        if (top) b.triangle(rim + x, rim + x + 1, centre + x);
        else b.triangle(rim + x + 1, rim + x, centre + x);
    }
}

void build_cylinder(const Object& o, Builder& b) {
    const int around = o.segments_a, rows = o.segments_b;
    const double slope = o.height != 0 ? (o.radius2 - o.radius) / o.height : 0;
    for (int y = 0; y <= rows; y++) {
        double v = (double)y / rows, radius = v * (o.radius2 - o.radius) + o.radius;
        for (int x = 0; x <= around; x++) {
            double u = (double)x / around, theta = u * kTwoPi, s = std::sin(theta), c = std::cos(theta);
            double n[3] = {s, slope, c};
            normalize(n);
            b.vertex(radius * s, -v * o.height + o.height * 0.5, radius * c, n[0], n[1], n[2], u, 1 - v);
        }
    }
    for (int x = 0; x < around; x++)
        for (int y = 0; y < rows; y++) {
            uint32_t a = (uint32_t)(y * (around + 1) + x), bb = (uint32_t)((y + 1) * (around + 1) + x);
            uint32_t c = (uint32_t)((y + 1) * (around + 1) + x + 1), d = (uint32_t)(y * (around + 1) + x + 1);
            if (o.radius > 0 || y != 0) b.triangle(a, bb, d);
            if (o.radius2 > 0 || y != rows - 1) b.triangle(bb, c, d);
        }
    if (!o.open) {
        if (o.radius > 0) build_cylinder_end(o, b, true);
        if (o.radius2 > 0) build_cylinder_end(o, b, false);
    }
}

void build_torus(const Object& o, Builder& b) {
    const int around_tube = o.segments_a, along = o.segments_b;
    for (int j = 0; j <= around_tube; j++)
        for (int i = 0; i <= along; i++) {
            double u = (double)i / along * kTwoPi, v = (double)j / around_tube * kTwoPi;
            double ring = o.radius + o.radius2 * std::cos(v);
            double p[3] = {ring * std::cos(u), ring * std::sin(u), o.radius2 * std::sin(v)};
            double n[3] = {p[0] - o.radius * std::cos(u), p[1] - o.radius * std::sin(u), p[2]};
            normalize(n);
            b.vertex(p[0], p[1], p[2], n[0], n[1], n[2], (double)i / along, (double)j / around_tube);
        }
    for (int j = 1; j <= around_tube; j++)
        for (int i = 1; i <= along; i++) {
            uint32_t a = (uint32_t)((along + 1) * j + i - 1), bb = (uint32_t)((along + 1) * (j - 1) + i - 1);
            uint32_t c = (uint32_t)((along + 1) * (j - 1) + i), d = (uint32_t)((along + 1) * j + i);
            b.triangle(a, bb, d);
            b.triangle(bb, c, d);
        }
}

// The program's own arrays. Missing normals are the area-weighted mean of
// the triangles that meet in a vertex; vertices that fill no triangle stay
// without one.
void build_own(const Object& o, Shape& s) {
    const size_t n = o.positions.size() / 3;
    s.positions = o.positions;
    if (!o.indices.empty()) {
        s.indices = o.indices;
    } else {
        s.indices.resize(n / 3 * 3);
        for (size_t i = 0; i < s.indices.size(); i++) s.indices[i] = (uint32_t)i;
    }
    s.colors.clear();
    if (n > 0 && o.colors.size() == n * 3)
        for (double c : o.colors) s.colors.push_back((float)(c / 255.0));
    if (o.uvs.size() == n * 2) s.uvs.assign(o.uvs.begin(), o.uvs.end());
    else s.uvs.assign(n * 2, 0.0f);
    if (o.normals.size() == n * 3) {
        s.normals.assign(o.normals.begin(), o.normals.end());
        return;
    }
    std::vector<double> sum(n * 3, 0.0);
    for (size_t t = 0; t + 2 < s.indices.size(); t += 3) {
        const uint32_t ia = s.indices[t], ib = s.indices[t + 1], ic = s.indices[t + 2];
        const double* a = &o.positions[ia * 3];
        const double* bq = &o.positions[ib * 3];
        const double* c = &o.positions[ic * 3];
        const double e1[3] = {bq[0] - a[0], bq[1] - a[1], bq[2] - a[2]};
        const double e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const double face[3] = {e1[1]*e2[2] - e1[2]*e2[1], e1[2]*e2[0] - e1[0]*e2[2], e1[0]*e2[1] - e1[1]*e2[0]};
        for (uint32_t corner : {ia, ib, ic})
            for (int axis = 0; axis < 3; axis++) sum[corner * 3 + axis] += face[axis];
    }
    s.normals.resize(n * 3);
    for (size_t v = 0; v < n; v++) {
        double d[3] = {sum[v * 3], sum[v * 3 + 1], sum[v * 3 + 2]};
        normalize(d);
        for (int axis = 0; axis < 3; axis++) s.normals[v * 3 + axis] = (float)d[axis];
    }
}

void measure(Shape& s) {
    const size_t n = s.positions.size() / 3;
    s.has_bounds = false;
    for (size_t v = 0; v < n; v++) {
        const double* p = &s.positions[v * 3];
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
        for (int axis = 0; axis < 3; axis++) {
            s.lo[axis] = s.has_bounds ? std::fmin(s.lo[axis], p[axis]) : p[axis];
            s.hi[axis] = s.has_bounds ? std::fmax(s.hi[axis], p[axis]) : p[axis];
        }
        s.has_bounds = true;
    }
    if (!s.has_bounds) return;
    double far2 = 0;
    for (int axis = 0; axis < 3; axis++) s.sphere[axis] = (s.lo[axis] + s.hi[axis]) * 0.5;
    for (size_t v = 0; v < n; v++) {
        const double* p = &s.positions[v * 3];
        double d2 = 0;
        for (int axis = 0; axis < 3; axis++) d2 += (p[axis] - s.sphere[axis]) * (p[axis] - s.sphere[axis]);
        if (std::isfinite(d2) && d2 > far2) far2 = d2;
    }
    s.sphere[3] = std::sqrt(far2);
}

}  // namespace

std::shared_ptr<const Shape> build_shape(const Object& o) {
    auto shape = std::make_shared<Shape>();
    Builder b{*shape};
    switch (o.kind) {
        case Kind::Box:      build_box(o, b); break;
        case Kind::Sphere:   build_sphere(o, b); break;
        case Kind::Plane:    build_plane(o, b); break;
        case Kind::Cylinder: build_cylinder(o, b); break;
        case Kind::Torus:    build_torus(o, b); break;
        case Kind::Disc:     build_disc(o, b); break;
        case Kind::Geometry: build_own(o, *shape); break;
        default: break;
    }
    measure(*shape);
    return shape;
}

void measure_shape(Shape& shape) { measure(shape); }

}  // namespace scene
#endif
