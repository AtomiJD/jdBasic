#ifdef OPENGL
#include "scene_pick.h"
#include "scene_core.h"
#include "errors.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>

namespace scene {

// A tree of boxes around the triangles of a shape. The two children of an
// inner node lie at `first` and `first + 1`; a leaf holds `count` triangles
// from `first` on in `triangles`.
struct PickTree {
    struct Node {
        float lo[3], hi[3];
        uint32_t first = 0, count = 0;  // count 0: an inner node
    };
    std::vector<Node> nodes;
    std::vector<uint32_t> triangles;
};

// The inverse matrix and the box of each instance of a mesh, and what they
// were made from.
struct PickBoxes {
    uint64_t places_revision = 0;
    int64_t geometry = 0;
    std::weak_ptr<const Shape> shape;
    std::vector<double> inverse;  // 16 per instance
    std::vector<double> boxes;    // 6 per instance, in the space of the mesh
};

namespace {

const double kPi = 3.14159265358979323846;
const double kDegToRad = kPi / 180.0;
const double kRadToDeg = 180.0 / kPi;
const size_t kTreeFrom = 64;
const uint32_t kLeafMost = 4;
const double kMostDrawn = 50000000.0;
const double kEdge = 1e-12;

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

bool same_distance(double a, double b) { return std::fabs(a - b) <= 1e-9 * std::max(1.0, std::fabs(a)); }

void point_times(const double m[16], const double p[3], double out[3]) {
    for (int row = 0; row < 3; row++) out[row] = m[row] * p[0] + m[4 + row] * p[1] + m[8 + row] * p[2] + m[12 + row];
}

void direction_times(const double m[16], const double d[3], double out[3]) {
    for (int row = 0; row < 3; row++) out[row] = m[row] * d[0] + m[4 + row] * d[1] + m[8 + row] * d[2];
}

// The transpose of the upper 3 x 3 of m times n: a normal carried out of the
// space of a matrix whose inverse is m.
void normal_times(const double m[16], const double n[3], double out[3]) {
    for (int col = 0; col < 3; col++) out[col] = m[col * 4] * n[0] + m[col * 4 + 1] * n[1] + m[col * 4 + 2] * n[2];
}

double length3(const double v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

bool all_finite(const double* v, int n) {
    for (int i = 0; i < n; i++)
        if (!std::isfinite(v[i])) return false;
    return true;
}

// Where the ray o + t d, t from 0 to most, enters the box; false when it
// misses it. A ray that only touches the box counts.
bool enters(const double lo[3], const double hi[3], const double o[3], const double d[3], double most, double& enter) {
    double t0 = 0, t1 = most;
    for (int axis = 0; axis < 3; axis++) {
        if (d[axis] == 0) {
            const double pad = 1e-12 * (1.0 + std::fabs(lo[axis]) + std::fabs(hi[axis]));
            if (!(o[axis] >= lo[axis] - pad && o[axis] <= hi[axis] + pad)) return false;
            continue;
        }
        const double inv = 1.0 / d[axis];
        double ta = (lo[axis] - o[axis]) * inv, tb = (hi[axis] - o[axis]) * inv;
        if (ta > tb) std::swap(ta, tb);
        if (ta > t0) t0 = ta;
        if (tb < t1) t1 = tb;
        if (!(t0 <= t1 + 1e-9 * (1.0 + std::fabs(t0)))) return false;
    }
    enter = t0;
    return true;
}

// The front face of the triangle a, b, c met by o + t d: its corners run
// counter-clockwise as the ray sees them. Edges and corners count.
bool meet(const double* a, const double* b, const double* c, const double o[3], const double d[3],
          double& t, double& u, double& v) {
    const double e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const double e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const double p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
    const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (!(det > 0) || !std::isfinite(det)) return false;
    const double inv = 1.0 / det;
    const double s[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
    u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
    if (!(u >= -kEdge && u <= 1 + kEdge)) return false;
    const double q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
    v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
    if (!(v >= -kEdge && u + v <= 1 + kEdge)) return false;
    t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    return std::isfinite(t);
}

std::shared_ptr<const PickTree> build_tree(const Shape& shape) {
    auto tree = std::make_shared<PickTree>();
    const size_t count = shape.indices.size() / 3;
    // a box and a middle for each triangle with finite corners
    std::vector<float> lo, hi, middle;
    lo.reserve(count * 3);
    hi.reserve(count * 3);
    middle.reserve(count * 3);
    tree->triangles.reserve(count);
    const double* pos = shape.positions.data();
    for (size_t tri = 0; tri < count; tri++) {
        const double* corner[3] = {pos + (size_t)shape.indices[tri * 3] * 3, pos + (size_t)shape.indices[tri * 3 + 1] * 3,
                                   pos + (size_t)shape.indices[tri * 3 + 2] * 3};
        bool usable = true;
        double l[3], h[3];
        for (int axis = 0; axis < 3; axis++) {
            l[axis] = std::min({corner[0][axis], corner[1][axis], corner[2][axis]});
            h[axis] = std::max({corner[0][axis], corner[1][axis], corner[2][axis]});
            if (!(std::fabs(l[axis]) <= 1e37 && std::fabs(h[axis]) <= 1e37)) usable = false;
        }
        if (!usable) continue;
        tree->triangles.push_back((uint32_t)tri);
        for (int axis = 0; axis < 3; axis++) {
            // rounded outwards, so the box of floats holds the triangle
            float fl = (float)l[axis], fh = (float)h[axis];
            if ((double)fl > l[axis]) fl = std::nextafter(fl, -std::numeric_limits<float>::infinity());
            if ((double)fh < h[axis]) fh = std::nextafter(fh, std::numeric_limits<float>::infinity());
            lo.push_back(fl);
            hi.push_back(fh);
            middle.push_back((float)((l[axis] + h[axis]) * 0.5));
        }
    }
    const uint32_t n = (uint32_t)tree->triangles.size();
    if (n == 0) return tree;
    // The triangles in the order of a curve through space (Morton order), so
    // that halving a stretch of the order halves a stretch of space.
    float mlo[3], mhi[3];
    for (int axis = 0; axis < 3; axis++) {
        mlo[axis] = std::numeric_limits<float>::infinity();
        mhi[axis] = -std::numeric_limits<float>::infinity();
    }
    for (uint32_t k = 0; k < n; k++)
        for (int axis = 0; axis < 3; axis++) {
            mlo[axis] = std::min(mlo[axis], middle[k * 3 + axis]);
            mhi[axis] = std::max(mhi[axis], middle[k * 3 + axis]);
        }
    auto spread = [](uint64_t v) {
        v &= 0x1fffff;
        v = (v | v << 32) & 0x1f00000000ffffULL;
        v = (v | v << 16) & 0x1f0000ff0000ffULL;
        v = (v | v << 8) & 0x100f00f00f00f00fULL;
        v = (v | v << 4) & 0x10c30c30c30c30c3ULL;
        v = (v | v << 2) & 0x1249249249249249ULL;
        return v;
    };
    std::vector<std::pair<uint64_t, uint32_t>> keyed(n);
    for (uint32_t k = 0; k < n; k++) {
        uint64_t code = 0;
        for (int axis = 0; axis < 3; axis++) {
            const double extent = (double)mhi[axis] - (double)mlo[axis];
            const double part = extent > 0 ? ((double)middle[k * 3 + axis] - mlo[axis]) / extent : 0.0;
            code |= spread((uint64_t)std::min(2097151.0, std::max(0.0, part * 2097151.0))) << axis;
        }
        keyed[k] = {code, k};
    }
    std::sort(keyed.begin(), keyed.end());
    tree->nodes.reserve(2 * (n / kLeafMost) + 2);

    // Stretches of the order, halved down to leaves; a child is made after
    // its parent, so going back through the list finishes the children first.
    struct Todo { uint32_t node, begin, end; };
    std::vector<Todo> todo;
    tree->nodes.emplace_back();
    todo.push_back({0, 0, n});
    while (!todo.empty()) {
        const Todo at = todo.back();
        todo.pop_back();
        if (at.end - at.begin <= kLeafMost) {
            tree->nodes[at.node].first = at.begin;
            tree->nodes[at.node].count = at.end - at.begin;
            continue;
        }
        const uint32_t mid = at.begin + (at.end - at.begin) / 2;
        const uint32_t children = (uint32_t)tree->nodes.size();
        tree->nodes.emplace_back();
        tree->nodes.emplace_back();
        tree->nodes[at.node].first = children;
        tree->nodes[at.node].count = 0;
        todo.push_back({children, at.begin, mid});
        todo.push_back({children + 1, mid, at.end});
    }
    for (size_t i = tree->nodes.size(); i-- > 0;) {
        PickTree::Node& node = tree->nodes[i];
        for (int axis = 0; axis < 3; axis++) {
            node.lo[axis] = std::numeric_limits<float>::infinity();
            node.hi[axis] = -std::numeric_limits<float>::infinity();
        }
        if (node.count > 0) {
            for (uint32_t j = node.first; j < node.first + node.count; j++) {
                const uint32_t k = keyed[j].second;
                for (int axis = 0; axis < 3; axis++) {
                    node.lo[axis] = std::min(node.lo[axis], lo[k * 3 + axis]);
                    node.hi[axis] = std::max(node.hi[axis], hi[k * 3 + axis]);
                }
            }
        } else {
            for (uint32_t c = node.first; c < node.first + 2; c++)
                for (int axis = 0; axis < 3; axis++) {
                    node.lo[axis] = std::min(node.lo[axis], tree->nodes[c].lo[axis]);
                    node.hi[axis] = std::max(node.hi[axis], tree->nodes[c].hi[axis]);
                }
        }
    }
    // the leaves name triangles by their place in the order
    std::vector<uint32_t> placed(n);
    for (uint32_t i = 0; i < n; i++) placed[i] = tree->triangles[keyed[i].second];
    tree->triangles = std::move(placed);
    return tree;
}

const PickTree& tree_of(const Shape& shape) {
    if (!shape.pick_tree) shape.pick_tree = build_tree(shape);
    return *shape.pick_tree;
}

const PickBoxes& boxes_of(const Object& mesh, const Object& geometry, int64_t handle) {
    const std::shared_ptr<const Shape> shown = mesh_shape(mesh, geometry, handle);
    const Shape& shape = *shown;
    const PickBoxes* kept = mesh.pick_boxes.get();
    if (kept && kept->places_revision == mesh.places_revision && kept->geometry == mesh.geometry &&
        kept->shape.lock() == shown)
        return *kept;
    auto made = std::make_shared<PickBoxes>();
    made->places_revision = mesh.places_revision;
    made->geometry = mesh.geometry;
    made->shape = shown;
    const size_t count = mesh.instances.size() / 9;
    made->inverse.resize(count * 16);
    made->boxes.resize(count * 6);
    double centre[3], half[3];
    for (int axis = 0; axis < 3; axis++) {
        centre[axis] = (shape.lo[axis] + shape.hi[axis]) * 0.5;
        half[axis] = (shape.hi[axis] - shape.lo[axis]) * 0.5;
    }
    for (size_t i = 0; i < count; i++) {
        double m[16];
        instance_matrix(&mesh.instances[i * 9], m);
        if (!mat4_invert(&made->inverse[i * 16], m))
            for (int k = 0; k < 16; k++) made->inverse[i * 16 + k] = std::nan("");
        for (int row = 0; row < 3; row++) {
            const double at = m[row] * centre[0] + m[4 + row] * centre[1] + m[8 + row] * centre[2] + m[12 + row];
            const double reach = std::fabs(m[row]) * half[0] + std::fabs(m[4 + row]) * half[1] + std::fabs(m[8 + row]) * half[2];
            const double pad = 1e-9 * (std::fabs(at) + reach);
            made->boxes[i * 6 + row] = at - reach - pad;
            made->boxes[i * 6 + 3 + row] = at + reach + pad;
        }
    }
    mesh.pick_boxes = made;
    return *made;
}

// A hit with its place in the order that breaks a tie.
struct Found {
    Hit hit;
    int64_t order = 0;  // of the mesh in the tree
};

bool comes_first(const Found& a, const Found& b) {
    if (a.order != b.order) return a.order < b.order;
    if (a.hit.instance != b.hit.instance) return a.hit.instance < b.hit.instance;
    return a.hit.triangle < b.hit.triangle;
}

struct Search {
    const Ray& ray;
    bool every;  // all hits, or the nearest one
    bool have = false;
    Found best;
    std::vector<Found> found;
    size_t limit = 0;  // of all hits, the nearest this many are wanted
    double cut = 0;    // the distance of the farthest hit still wanted
    bool have_cut = false;

    Search(const Ray& r, bool all, size_t most = 0) : ray(r), every(all), limit(most) {}

    // The farthest distance that can still change the answer.
    double reach() const {
        if (every) return have_cut ? std::min(ray.reach, cut + 1e-9 * std::max(1.0, std::fabs(cut))) : ray.reach;
        if (!have) return ray.reach;
        return std::min(ray.reach, best.hit.distance + 1e-9 * std::max(1.0, std::fabs(best.hit.distance)));
    }

    // Keeps the nearest `limit` hits and those as far as the last of them;
    // of a longer run at one distance the first ones in the order of the tree.
    void trim() {
        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
            if (a.hit.distance != b.hit.distance) return a.hit.distance < b.hit.distance;
            return comes_first(a, b);
        });
        cut = found[limit - 1].hit.distance;
        have_cut = true;
        size_t keep = limit;
        while (keep < found.size() && same_distance(cut, found[keep].hit.distance)) keep++;
        if (keep > 2 * limit + 64) keep = limit;
        found.resize(keep);
    }

    void offer(const Found& f) {
        if (every) {
            if (have_cut && f.hit.distance > cut && !same_distance(cut, f.hit.distance)) return;
            found.push_back(f);
            if (found.size() > 2 * limit + 64) trim();
            return;
        }
        if (!have || (f.hit.distance < best.hit.distance && !same_distance(best.hit.distance, f.hit.distance)) ||
            (same_distance(best.hit.distance, f.hit.distance) && comes_first(f, best))) {
            best = f;
            have = true;
        }
    }
};

// One mesh, or one instance of it, on its way through a search.
struct Place {
    const Shape* shape = nullptr;
    const double* inverse = nullptr;           // world to the mesh
    const double* instance_inverse = nullptr;  // the mesh to the instance, or none
    double o[3], d[3];                         // the ray in the space of the triangles
    int64_t node = 0, order = 0, instance = -1;
    int side = 0;                              // the faces the material draws: 0 front, 1 back, 2 both
};

void try_triangle(Search& s, const Place& at, uint32_t tri) {
    const Shape& shape = *at.shape;
    const uint32_t ia = shape.indices[tri * 3], ib = shape.indices[tri * 3 + 1], ic = shape.indices[tri * 3 + 2];
    const double* a = &shape.positions[(size_t)ia * 3];
    const double* b = &shape.positions[(size_t)ib * 3];
    const double* c = &shape.positions[(size_t)ic * 3];
    double t, u, v;
    // The back of a triangle is the front of the one with two corners swapped.
    bool back = at.side == 1;
    if (back ? !meet(a, c, b, at.o, at.d, t, v, u) : !meet(a, b, c, at.o, at.d, t, u, v)) {
        if (at.side != 2 || !meet(a, c, b, at.o, at.d, t, v, u)) return;
        back = true;
    }
    if (!(t >= 0 && t <= s.reach())) return;
    Found f;
    f.order = at.order;
    f.hit.node = at.node;
    f.hit.distance = t;
    f.hit.triangle = tri;
    f.hit.instance = at.instance;
    for (int axis = 0; axis < 3; axis++) f.hit.point[axis] = s.ray.origin[axis] + t * s.ray.direction[axis];
    const double e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const double e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    double n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    if (back)
        for (double& x : n) x = -x;
    if (at.instance_inverse) {
        double in_mesh[3];
        normal_times(at.instance_inverse, n, in_mesh);
        std::memcpy(n, in_mesh, sizeof(n));
    }
    normal_times(at.inverse, n, f.hit.normal);
    const double len = length3(f.hit.normal);
    if (len > 0 && std::isfinite(len))
        for (double& x : f.hit.normal) x /= len;
    const double w = 1.0 - u - v;
    if (shape.uvs.size() >= shape.positions.size() / 3 * 2) {
        for (int k = 0; k < 2; k++)
            f.hit.uv[k] = w * shape.uvs[(size_t)ia * 2 + k] + u * shape.uvs[(size_t)ib * 2 + k] + v * shape.uvs[(size_t)ic * 2 + k];
    }
    s.offer(f);
}

void search_shape(Search& s, const Place& at) {
    const Shape& shape = *at.shape;
    const size_t count = shape.indices.size() / 3;
    if (count <= kTreeFrom) {
        for (size_t tri = 0; tri < count; tri++) try_triangle(s, at, (uint32_t)tri);
        return;
    }
    const PickTree& tree = tree_of(shape);
    if (tree.nodes.empty()) return;
    struct Next { uint32_t node; double enter; };
    Next stack[128];
    int depth = 0;
    double enter = 0;
    double lo[3], hi[3];
    auto box_of = [&](uint32_t i) {
        for (int axis = 0; axis < 3; axis++) { lo[axis] = tree.nodes[i].lo[axis]; hi[axis] = tree.nodes[i].hi[axis]; }
    };
    box_of(0);
    if (!enters(lo, hi, at.o, at.d, s.reach(), enter)) return;
    stack[depth++] = {0, enter};
    while (depth > 0) {
        const Next next = stack[--depth];
        if (next.enter > s.reach()) continue;
        const PickTree::Node& node = tree.nodes[next.node];
        if (node.count > 0) {
            for (uint32_t i = 0; i < node.count; i++) try_triangle(s, at, tree.triangles[node.first + i]);
            continue;
        }
        double near_enter = 0, far_enter = 0;
        box_of(node.first);
        const bool near_in = enters(lo, hi, at.o, at.d, s.reach(), near_enter);
        box_of(node.first + 1);
        const bool far_in = enters(lo, hi, at.o, at.d, s.reach(), far_enter);
        Next first = {node.first, near_enter}, second = {node.first + 1, far_enter};
        bool first_in = near_in, second_in = far_in;
        if (first_in && second_in && second.enter < first.enter) {
            std::swap(first, second);
        }
        // the nearer comes off the stack first
        if (second_in && depth < 128) stack[depth++] = second;
        if (first_in && depth < 128) stack[depth++] = first;
    }
}

void search_mesh(Search& s, int64_t handle, const Object& mesh, const double world[16], int64_t order) {
    const Object* geometry = find(mesh.geometry);
    if (!geometry || !find(mesh.material)) return;
    if (!all_finite(world, 16)) return;
    double inverse[16];
    if (!mat4_invert(inverse, world) || !all_finite(inverse, 16)) return;
    // with weights the mix of the morph targets
    const std::shared_ptr<const Shape> shown = mesh_shape(mesh, *geometry, handle);
    const Shape& shape = *shown;
    if (!shape.has_bounds) return;
    const double triangles = (double)(shape.indices.size() / 3);
    const double copies = mesh.instances.empty() ? 1.0 : (double)(mesh.instances.size() / 9);
    if (triangles * copies > kMostDrawn) return;

    Place at;
    at.shape = &shape;
    at.inverse = inverse;
    at.node = handle;
    at.order = order;
    at.side = find(mesh.material)->side;
    double o[3], d[3];
    point_times(inverse, s.ray.origin, o);
    direction_times(inverse, s.ray.direction, d);
    double lo[3], hi[3], enter = 0;
    if (mesh.instances.empty()) {
        for (int axis = 0; axis < 3; axis++) {
            const double pad = 1e-9 * (std::fabs(shape.lo[axis]) + std::fabs(shape.hi[axis]));
            lo[axis] = shape.lo[axis] - pad;
            hi[axis] = shape.hi[axis] + pad;
        }
        if (!enters(lo, hi, o, d, s.reach(), enter)) return;
        std::memcpy(at.o, o, sizeof(o));
        std::memcpy(at.d, d, sizeof(d));
        search_shape(s, at);
        return;
    }
    if (!instance_box(mesh, mesh.geometry, *geometry, lo, hi, handle)) return;
    for (int axis = 0; axis < 3; axis++) {
        const double pad = 1e-9 * (std::fabs(lo[axis]) + std::fabs(hi[axis]));
        lo[axis] -= pad;
        hi[axis] += pad;
    }
    if (!enters(lo, hi, o, d, s.reach(), enter)) return;
    const PickBoxes& boxes = boxes_of(mesh, *geometry, handle);
    const size_t count = boxes.boxes.size() / 6;
    for (size_t i = 0; i < count; i++) {
        const double* box = &boxes.boxes[i * 6];
        if (!enters(box, box + 3, o, d, s.reach(), enter)) continue;
        const double* own = &boxes.inverse[i * 16];
        if (!all_finite(own, 16)) continue;
        point_times(own, o, at.o);
        direction_times(own, d, at.d);
        at.instance = (int64_t)i;
        at.instance_inverse = own;
        search_shape(s, at);
    }
}

void search_tree(Search& s, int64_t root, const char* fn) {
    const Object& top = object_at(root, fn);
    if (!is_node(top.kind))
        fail(fn, "the first argument must be a node, " + std::to_string(root) + " is a \"" + kind_name(top.kind) + "\"");
    struct Visit { int64_t handle; double world[16]; };
    std::vector<Visit> pending;
    pending.emplace_back();
    pending.back().handle = root;
    world_matrix(root, pending.back().world);
    int64_t order = 0;
    while (!pending.empty()) {
        Visit at = pending.back();
        pending.pop_back();
        const Object* node = find(at.handle);
        if (!node || !node->visible) continue;
        if (node->kind == Kind::Mesh) search_mesh(s, at.handle, *node, at.world, order++);
        for (size_t i = node->children.size(); i-- > 0;) {
            const Object* child = find(node->children[i]);
            if (!child) continue;
            Visit next;
            next.handle = node->children[i];
            double local[16];
            local_matrix(*child, local);
            mat4_multiply(next.world, at.world, local);
            pending.push_back(next);
        }
    }
}

}  // namespace

Ray world_ray(const double origin[3], const double direction[3], double reach, const char* fn) {
    if (!all_finite(origin, 3)) fail(fn, "the origin needs 3 finite numbers");
    if (!all_finite(direction, 3)) fail(fn, "the direction needs 3 finite numbers");
    const double len = length3(direction);
    if (!(len > 0) || !std::isfinite(len)) fail(fn, "the direction has length 0");
    if (!(reach > 0)) fail(fn, "far must be a number above 0");
    Ray ray;
    for (int axis = 0; axis < 3; axis++) {
        ray.origin[axis] = origin[axis];
        ray.direction[axis] = direction[axis] / len;
    }
    ray.reach = reach;
    return ray;
}

Ray picture_ray(int64_t camera, double x, double y, double width, double height, const char* fn) {
    const Object& cam = object_at(camera, fn);
    if (!is_camera(cam.kind))
        fail(fn, "the second argument must be a camera, " + std::to_string(camera) + " is a \"" + kind_name(cam.kind) + "\"");
    if (!std::isfinite(x) || !std::isfinite(y)) fail(fn, "x and y must be finite numbers");
    double aspect_for_zero = 0;
    if (width == 0) {
        if (!viewport_size || !viewport_size(width, height))
            fail(fn, "there is no GL window: give the width and the height of the picture");
    } else {
        aspect_for_zero = width / height;
    }
    double projection[16], view[16], both[16], inverse[16];
    camera_matrices(cam, camera, aspect_for_zero, projection, view, fn);
    mat4_multiply(both, projection, view);
    if (!mat4_invert(inverse, both) || !all_finite(inverse, 16)) fail(fn, "the camera's projection cannot be inverted");
    const double nx = 2.0 * x / width - 1.0, ny = 1.0 - 2.0 * y / height;
    double ends[2][3];
    for (int end = 0; end < 2; end++) {
        const double p[4] = {nx, ny, end == 0 ? -1.0 : 1.0, 1.0};
        double q[4];
        for (int row = 0; row < 4; row++)
            q[row] = inverse[row] * p[0] + inverse[4 + row] * p[1] + inverse[8 + row] * p[2] + inverse[12 + row] * p[3];
        for (int axis = 0; axis < 3; axis++) ends[end][axis] = q[axis] / q[3];
    }
    const double along[3] = {ends[1][0] - ends[0][0], ends[1][1] - ends[0][1], ends[1][2] - ends[0][2]};
    const double len = length3(along);
    if (!all_finite(ends[0], 3) || !(len > 0) || !std::isfinite(len))
        fail(fn, "the camera's projection cannot be inverted");
    Ray ray;
    for (int axis = 0; axis < 3; axis++) {
        ray.origin[axis] = ends[0][axis];
        ray.direction[axis] = along[axis] / len;
    }
    ray.reach = len;
    return ray;
}

bool nearest_hit(int64_t root, const Ray& ray, Hit& out, const char* fn) {
    Search s(ray, false);
    search_tree(s, root, fn);
    if (!s.have) return false;
    out = s.best.hit;
    return true;
}

std::vector<Hit> all_hits(int64_t root, const Ray& ray, size_t limit, const char* fn) {
    Search s(ray, true, std::max<size_t>(limit, 1));
    search_tree(s, root, fn);
    std::vector<Found>& f = s.found;
    std::sort(f.begin(), f.end(), [](const Found& a, const Found& b) {
        if (a.hit.distance != b.hit.distance) return a.hit.distance < b.hit.distance;
        return comes_first(a, b);
    });
    // a run of hits at the same distance in the order of the tree
    for (size_t begin = 0; begin < f.size();) {
        size_t end = begin + 1;
        while (end < f.size() && same_distance(f[begin].hit.distance, f[end].hit.distance)) end++;
        if (end - begin > 1) std::sort(f.begin() + begin, f.begin() + end, comes_first);
        begin = end;
    }
    std::vector<Hit> out;
    for (size_t i = 0; i < f.size() && i < limit; i++) out.push_back(f[i].hit);
    return out;
}

namespace {

// Puts a camera at a place of the world and turns it to look at `target`.
void put_camera(Object& cam, int64_t camera, const double place[3], const double target[3], const char* fn) {
    if (!all_finite(target, 3) || !all_finite(place, 3)) fail(fn, "the new place of the camera is not finite");
    double local[3] = {place[0], place[1], place[2]};
    if (cam.parent != 0) {
        double parent[16], inverse[16];
        world_matrix(cam.parent, parent);
        if (!mat4_invert(inverse, parent) || !all_finite(inverse, 16))
            fail(fn, "the transform of the camera's parent cannot be inverted");
        point_times(inverse, place, local);
        if (!all_finite(local, 3)) fail(fn, "the new place of the camera is not finite");
    }
    for (int axis = 0; axis < 3; axis++) cam.position[axis] = local[axis];
    Prop look;
    look.type = Prop::Vector;
    look.vector.assign(target, target + 3);
    set(camera, "lookat", look, fn);
}

}  // namespace

void fly(int64_t camera, double turnx, double turny, const double move[3], double place[3], const char* fn) {
    Object& cam = object_at(camera, fn);
    if (!is_camera(cam.kind))
        fail(fn, "the first argument must be a camera, " + std::to_string(camera) + " is a \"" + kind_name(cam.kind) + "\"");
    if (!std::isfinite(turnx) || !std::isfinite(turny)) fail(fn, "the turns must be finite numbers");
    if (!all_finite(move, 3)) fail(fn, "forward, right and up must be finite numbers");
    double world[16];
    world_matrix(camera, world);
    if (!all_finite(world, 16)) fail(fn, "the camera's place is not finite");
    // The camera looks against its z axis; straight up or down its x axis tells where it heads.
    double back[3] = {world[8], world[9], world[10]};
    const double length = length3(back);
    if (!(length > 0)) fail(fn, "the camera has a scale of 0");
    for (double& c : back) c /= length;
    double around = std::hypot(back[0], back[2]) > 1e-6 ? std::atan2(back[0], back[2]) : std::atan2(-world[2], world[0]);
    double height = -std::asin(std::max(-1.0, std::min(1.0, back[1]))) * kRadToDeg;
    around -= turnx * kDegToRad;
    height = std::max(-89.0, std::min(89.0, height + turny)) * kDegToRad;
    const double ahead[3] = {-std::cos(height) * std::sin(around), std::sin(height), -std::cos(height) * std::cos(around)};
    const double right[3] = {std::cos(around), 0, -std::sin(around)};
    for (int axis = 0; axis < 3; axis++)
        place[axis] = world[12 + axis] + move[0] * ahead[axis] + move[1] * right[axis] + (axis == 1 ? move[2] : 0.0);
    // Far enough ahead that the direction keeps its digits far away from the origin.
    const double reach = std::max(1.0, length3(place));
    double target[3];
    for (int axis = 0; axis < 3; axis++) target[axis] = place[axis] + ahead[axis] * reach;
    put_camera(cam, camera, place, target, fn);
}

void orbit(int64_t camera, const double target[3], double turnx, double turny, double zoom,
           double panx, double pany, double new_target[3], const char* fn) {
    Object& cam = object_at(camera, fn);
    if (!is_camera(cam.kind))
        fail(fn, "the first argument must be a camera, " + std::to_string(camera) + " is a \"" + kind_name(cam.kind) + "\"");
    if (!all_finite(target, 3)) fail(fn, "the target needs 3 finite numbers");
    if (!std::isfinite(turnx) || !std::isfinite(turny)) fail(fn, "the turns must be finite numbers");
    if (!std::isfinite(zoom) || !(zoom > 0)) fail(fn, "the zoom must be a number above 0");
    if (!std::isfinite(panx) || !std::isfinite(pany)) fail(fn, "the pans must be finite numbers");

    double world[16];
    world_matrix(camera, world);
    double offset[3] = {world[12] - target[0], world[13] - target[1], world[14] - target[2]};
    double d = length3(offset);
    if (!std::isfinite(d)) fail(fn, "the camera's place is not finite");
    if (!(d > 0)) fail(fn, "the camera is at the target");
    double around = std::atan2(offset[0], offset[2]) * kRadToDeg;
    double height = std::asin(std::max(-1.0, std::min(1.0, offset[1] / d))) * kRadToDeg;
    around += turnx;
    height = std::max(-89.0, std::min(89.0, height + turny));

    const bool perspective = cam.kind == Kind::Perspective;
    double sides[4] = {cam.left, cam.right, cam.bottom, cam.top};
    double view_height = 0;
    if (perspective) {
        d = std::max(d * zoom, 2.0 * cam.near_plane);
        view_height = 2.0 * d * std::tan(cam.fov * kDegToRad * 0.5);
    } else {
        const double tall = std::fabs(cam.top - cam.bottom);
        double factor = zoom;
        if (tall > 0 && tall * factor < 0.001) factor = 0.001 / tall;
        const double mx = (cam.left + cam.right) * 0.5, my = (cam.bottom + cam.top) * 0.5;
        sides[0] = mx + (cam.left - mx) * factor;
        sides[1] = mx + (cam.right - mx) * factor;
        sides[2] = my + (cam.bottom - my) * factor;
        sides[3] = my + (cam.top - my) * factor;
        view_height = sides[3] - sides[2];
    }
    const double a = around * kDegToRad, h = height * kDegToRad;
    const double z[3] = {std::cos(h) * std::sin(a), std::sin(h), std::cos(h) * std::cos(a)};
    // the camera's own x and y axes once it looks at the target, as "lookat" makes them
    double x[3] = {z[2], 0, -z[0]};
    const double xl = length3(x);
    for (double& c : x) c /= xl;
    const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
    double place[3];
    for (int axis = 0; axis < 3; axis++) {
        const double shift = (panx * x[axis] + pany * y[axis]) * view_height;
        new_target[axis] = target[axis] + shift;
        place[axis] = target[axis] + d * z[axis] + shift;
    }
    if (!all_finite(new_target, 3) || !all_finite(place, 3) || !all_finite(sides, 4))
        fail(fn, "the new place of the camera is not finite");
    put_camera(cam, camera, place, new_target, fn);
    if (!perspective) {
        cam.left = sides[0];
        cam.right = sides[1];
        cam.bottom = sides[2];
        cam.top = sides[3];
    }
}

}  // namespace scene
#endif
