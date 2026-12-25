#ifdef OPENGL
#include "scene_core.h"
#include "scene_font.h"
#include "errors.h"
#include "jdb_crypto.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace scene {

double (*viewport_aspect)() = nullptr;
bool (*viewport_size)(double& width, double& height) = nullptr;

namespace {

const double kPi = 3.14159265358979323846;
const double kDegToRad = kPi / 180.0;
const double kRadToDeg = 180.0 / kPi;

// Index = handle - 1. A freed slot stays empty, so its handle never returns.
std::vector<std::unique_ptr<Object>> g_objects;

// The vertices the shapes of all "box" to "torus" objects have together.
size_t g_shape_vertices = 0;

// The vertices the shape of a geometry has at most, from its kind and segments.
size_t shape_vertices(const Object& o) {
    const size_t grid = ((size_t)o.segments_a + 1) * ((size_t)o.segments_b + 1);
    switch (o.kind) {
        case Kind::Box:      return 24;
        case Kind::Sphere:
        case Kind::Plane:
        case Kind::Torus:    return grid;
        case Kind::Cylinder: return grid + 2 * (2 * (size_t)o.segments_a + 1);
        case Kind::Disc:     return (size_t)o.segments_a + 2;
        default:             return 0;
    }
}

// The object SCENE.SET and SCENE.GET are working on; an error names it.
thread_local int64_t g_about = 0;
struct About {
    explicit About(int64_t handle) { g_about = handle; }
    ~About() { g_about = 0; }
};

[[noreturn]] void fail(const char* fn, const std::string& what) {
    std::string about = g_about != 0 ? label_of(g_about) : "";
    g_about = 0;
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what + (about.empty() ? "" : " (" + about + ")"));
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

// True for a number that a 32 bit number holds as a finite one.
bool fits_float(double d) { return std::isfinite(d) && std::fabs(d) <= (double)FLT_MAX; }

[[noreturn]] void over_budget(size_t wanted, const char* fn) {
    fail(fn, "the shapes of all \"box\", \"sphere\", \"plane\", \"cylinder\" and \"torus\" objects have at most " +
                 std::to_string(kMostShapeVertices) + " vertices together, with this one they would have " +
                 std::to_string(wanted));
}

enum class Access { None, ReadWrite, ReadOnly, WriteOnly };

bool one_of(const std::string& p, std::initializer_list<const char*> names) {
    for (const char* n : names) if (p == n) return true;
    return false;
}

// What every lit material has beyond its own row.
bool lit_extra(const std::string& p) {
    return one_of(p, {"opacity", "transparent", "blending", "alphatest", "emissiveintensity", "emissivemap", "normalmap", "normalscale",
                      "translucency", "translucentcolor", "triplanar"});
}

Access access_of(Kind k, const std::string& p) {
    if (p == "kind") return Access::ReadOnly;
    if (is_node(k)) {
        if (one_of(p, {"position", "rotation", "quaternion", "scale", "visible", "name"}))
            return Access::ReadWrite;
        if (p == "lookat") return Access::WriteOnly;
        if (one_of(p, {"parent", "children", "matrix", "worldmatrix", "path"})) return Access::ReadOnly;
        if (p == "animations") return Access::ReadWrite;
    }
    if (is_geometry(k) && one_of(p, {"vertices", "triangles", "bounds", "boundingsphere"})) return Access::ReadOnly;
    if (is_material(k) && p == "side") return Access::ReadWrite;
    if (k == Kind::Mesh && one_of(p, {"outline", "outlinecolor"})) return Access::ReadWrite;
    if (k == Kind::Geometry && p == "outlineweights") return Access::ReadWrite;
    switch (k) {
        case Kind::Toon:
            if (one_of(p, {"color", "map", "emissive", "shadecolor", "steps", "edge", "rim", "rimcolor", "highlight",
                           "highlightcolor", "highlightsize", "highlightband"}))
                return Access::ReadWrite;
            if (lit_extra(p)) return Access::ReadWrite;
            break;
        case Kind::Texture:
            if (one_of(p, {"file", "files", "wraps", "wrapt", "filter", "mipmaps", "repeat", "offset",
                           "camera", "mirror", "scene", "width", "height", "live"}))
                return Access::ReadWrite;
            if (p == "embedded") return Access::ReadOnly;
            break;
        case Kind::Emitter:
            if (one_of(p, {"rate", "burst", "start", "duration", "life", "lifespread", "radius",
                           "velocity", "spread", "speedspread", "gravity", "size", "sizeend", "color",
                           "colorend", "intensity", "opacity", "opacityend", "map", "blending", "seed",
                           "drag", "wander", "wanderspeed", "spin", "spinspread", "flutter", "landing", "floor"}))
                return Access::ReadWrite;
            break;
        case Kind::Sprite:
            if (one_of(p, {"map", "size", "aspect", "worldsize", "anchor", "color", "intensity", "opacity", "blending", "depthtest",
                           "frustumculled"}))
                return Access::ReadWrite;
            break;
        case Kind::Label:
            if (one_of(p, {"text", "font", "size", "color", "opacity", "align", "billboard", "resolution"}))
                return Access::ReadWrite;
            break;
        case Kind::Lines:
            if (one_of(p, {"positions", "mode", "strips", "width", "widths", "worldwidth", "color", "colors", "intensity",
                           "opacity", "blending", "cap", "dash", "gap", "dashoffset", "worlddash", "depthtest",
                           "frustumculled"}))
                return Access::ReadWrite;
            if (p == "vertices") return Access::ReadOnly;
            break;
        case Kind::Points:
            if (one_of(p, {"positions", "size", "sizes", "worldsize", "shape", "soft", "color", "colors", "intensity",
                           "opacity", "blending", "depthtest", "frustumculled"}))
                return Access::ReadWrite;
            if (p == "vertices") return Access::ReadOnly;
            break;
        case Kind::Ambient:
            if (one_of(p, {"color", "intensity"})) return Access::ReadWrite;
            break;
        case Kind::Hemisphere:
            if (one_of(p, {"color", "groundcolor", "intensity"})) return Access::ReadWrite;
            break;
        case Kind::Directional:
            if (one_of(p, {"color", "intensity", "target", "castshadow", "shadowsize", "shadowbias", "shadowsoft", "shadowbox", "shadowfar",
                           "cascades", "cascadesplit", "lightangle"}))
                return Access::ReadWrite;
            break;
        case Kind::Point:
            if (one_of(p, {"color", "intensity", "distance", "decay", "mindistance", "castshadow", "shadowsize", "shadowbias", "shadowsoft",
                           "shadowfar", "lightsize"}))
                return Access::ReadWrite;
            break;
        case Kind::Spot:
            if (one_of(p, {"color", "intensity", "distance", "decay", "mindistance", "target", "angle", "penumbra",
                           "castshadow", "shadowsize", "shadowbias", "shadowsoft", "shadowfar", "lightsize"}))
                return Access::ReadWrite;
            break;
        case Kind::Lambert:
            if (one_of(p, {"color", "map", "emissive"})) return Access::ReadWrite;
            if (lit_extra(p)) return Access::ReadWrite;
            break;
        case Kind::Phong:
            if (one_of(p, {"color", "map", "emissive", "specular", "shininess"})) return Access::ReadWrite;
            if (lit_extra(p)) return Access::ReadWrite;
            break;
        case Kind::Shader:
            if (p == "surface" || p == "values") return Access::ReadWrite;
            [[fallthrough]];
        case Kind::Standard:
            if (one_of(p, {"color", "map", "emissive", "metalness", "roughness", "roughnessmap", "metalnessmap"}))
                return Access::ReadWrite;
            if (lit_extra(p)) return Access::ReadWrite;
            break;
        case Kind::Sphere:
            if (one_of(p, {"radius", "widthsegments", "heightsegments"})) return Access::ReadWrite;
            break;
        case Kind::Plane:
            if (one_of(p, {"width", "height", "widthsegments", "heightsegments"})) return Access::ReadWrite;
            break;
        case Kind::Cylinder:
            if (one_of(p, {"radiustop", "radiusbottom", "height", "radialsegments", "heightsegments", "open"}))
                return Access::ReadWrite;
            break;
        case Kind::Torus:
            if (one_of(p, {"radius", "tube", "radialsegments", "tubularsegments"})) return Access::ReadWrite;
            break;
        case Kind::Disc:
            if (one_of(p, {"radius", "radialsegments"})) return Access::ReadWrite;
            break;
        case Kind::Geometry:
            if (one_of(p, {"positions", "normals", "uvs", "colors", "indices"})) return Access::ReadWrite;
            if (one_of(p, {"morph", "morphs"})) return Access::ReadWrite;
            if (one_of(p, {"joints", "jointweights"})) return Access::ReadWrite;
            break;
        case Kind::Scene:
            if (one_of(p, {"background", "view", "fog", "fogcolor", "fognear", "fogfar", "fogdensity",
                           "environment", "environmentintensity", "environmentrotation"}))
                return Access::ReadWrite;
            break;
        case Kind::Mesh:
            if (one_of(p, {"geometry", "material", "frustumculled", "castshadow", "receiveshadow", "instances", "instancecolors",
                           "instanceemissive", "sortfaces"}))
                return Access::ReadWrite;
            if (p == "weights") return Access::ReadWrite;
            if (one_of(p, {"bones", "bindmatrices"})) return Access::ReadWrite;
            break;
        case Kind::Perspective:
            if (one_of(p, {"fov", "aspect", "near", "far", "exposure", "tonemap", "gamma", "vignette", "bloom", "bloomthreshold",
                           "bloomradius", "aperture", "focus", "antialias", "samples",
                           "posterize", "halftone", "halftonesize", "halftoneangle", "halftonecolor", "halftonerange",
                           "speedlines", "speedcenter", "speedradius", "speedcolor", "speedseed", "speedrate",
                           "grain", "grainsize", "grainspeed", "occlusion", "occlusionradius"}))
                return Access::ReadWrite;
            if (p == "projection") return Access::ReadOnly;
            break;
        case Kind::Orthographic:
            if (one_of(p, {"left", "right", "bottom", "top", "near", "far", "exposure", "tonemap", "gamma", "vignette", "bloom", "bloomthreshold",
                           "bloomradius", "aperture", "focus", "antialias", "samples",
                           "posterize", "halftone", "halftonesize", "halftoneangle", "halftonecolor", "halftonerange",
                           "speedlines", "speedcenter", "speedradius", "speedcolor", "speedseed", "speedrate",
                           "grain", "grainsize", "grainspeed", "occlusion", "occlusionradius"}))
                return Access::ReadWrite;
            if (p == "projection") return Access::ReadOnly;
            break;
        case Kind::Box:
            if (one_of(p, {"width", "height", "depth"})) return Access::ReadWrite;
            break;
        case Kind::Clip:
            if (one_of(p, {"name", "tracks"})) return Access::ReadWrite;
            if (p == "duration") return Access::ReadOnly;
            break;
        case Kind::Basic:
            if (one_of(p, {"color", "map", "opacity", "transparent", "blending", "alphatest"})) return Access::ReadWrite;
            break;
        default:
            break;
    }
    return Access::None;
}

Access checked_access(const Object& o, const std::string& p, const char* fn) {
    Access a = access_of(o.kind, p);
    if (a == Access::None)
        fail(fn, std::string("a ") + quoted(kind_name(o.kind)) + " has no property " + quoted(p));
    return a;
}

double number_in(const Prop& v, const std::string& p, const char* fn) {
    if (v.type != Prop::Number) fail(fn, quoted(p) + " needs a number");
    return v.number;
}

void vector_in(const Prop& v, size_t n, double* out, const std::string& p, const char* fn) {
    if (v.type != Prop::Vector || v.vector.size() != n)
        fail(fn, quoted(p) + " needs " + std::to_string(n) + " numbers");
    for (size_t i = 0; i < n; i++) out[i] = v.vector[i];
}

int64_t handle_in(const Prop& v, const std::string& p, bool (*accepts)(Kind),
                  const char* what, const char* fn) {
    if (v.type != Prop::Number || !std::isfinite(v.number) || v.number != std::floor(v.number) ||
        std::fabs(v.number) > 9e15)
        fail(fn, quoted(p) + " needs the handle of a " + what);
    int64_t h = (int64_t)v.number;
    if (h == 0) return 0;
    Object* target = find(h);
    if (!target) fail(fn, "no object with handle " + std::to_string(h));
    if (!accepts(target->kind))
        fail(fn, quoted(p) + " needs the handle of a " + what + ", " + std::to_string(h) +
                 " is a " + quoted(kind_name(target->kind)));
    return h;
}

Prop number_out(double d) { Prop p; p.type = Prop::Number; p.number = d; return p; }
Prop handle_out(int64_t h) { Prop p; p.type = Prop::Handle; p.handle = h; return p; }
Prop vector_out(const double* d, size_t n) {
    Prop p; p.type = Prop::Vector; p.vector.assign(d, d + n); return p;
}

// ── quaternions ──────────────────────────────────────────────────────

void quat_multiply(double out[4], const double a[4], const double b[4]) {
    double x = a[0]*b[3] + a[3]*b[0] + a[1]*b[2] - a[2]*b[1];
    double y = a[1]*b[3] + a[3]*b[1] + a[2]*b[0] - a[0]*b[2];
    double z = a[2]*b[3] + a[3]*b[2] + a[0]*b[1] - a[1]*b[0];
    double w = a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2];
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

// r[row][col]
void quat_to_rows(const double q[4], double r[3][3]) {
    double x = q[0], y = q[1], z = q[2], w = q[3];
    r[0][0] = 1 - 2*(y*y + z*z); r[0][1] = 2*(x*y - z*w);     r[0][2] = 2*(x*z + y*w);
    r[1][0] = 2*(x*y + z*w);     r[1][1] = 1 - 2*(x*x + z*z); r[1][2] = 2*(y*z - x*w);
    r[2][0] = 2*(x*z - y*w);     r[2][1] = 2*(y*z + x*w);     r[2][2] = 1 - 2*(x*x + y*y);
}

void rows_to_quat(const double r[3][3], double q[4]) {
    double trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0) {
        double s = 0.5 / std::sqrt(trace + 1.0);
        q[3] = 0.25 / s;
        q[0] = (r[2][1] - r[1][2]) * s;
        q[1] = (r[0][2] - r[2][0]) * s;
        q[2] = (r[1][0] - r[0][1]) * s;
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        double s = 2.0 * std::sqrt(1.0 + r[0][0] - r[1][1] - r[2][2]);
        q[3] = (r[2][1] - r[1][2]) / s;
        q[0] = 0.25 * s;
        q[1] = (r[0][1] + r[1][0]) / s;
        q[2] = (r[0][2] + r[2][0]) / s;
    } else if (r[1][1] > r[2][2]) {
        double s = 2.0 * std::sqrt(1.0 + r[1][1] - r[0][0] - r[2][2]);
        q[3] = (r[0][2] - r[2][0]) / s;
        q[0] = (r[0][1] + r[1][0]) / s;
        q[1] = 0.25 * s;
        q[2] = (r[1][2] + r[2][1]) / s;
    } else {
        double s = 2.0 * std::sqrt(1.0 + r[2][2] - r[0][0] - r[1][1]);
        q[3] = (r[1][0] - r[0][1]) / s;
        q[0] = (r[0][2] + r[2][0]) / s;
        q[1] = (r[1][2] + r[2][1]) / s;
        q[2] = 0.25 * s;
    }
}

// Euler angles in degrees, applied as Rx * Ry * Rz.
void euler_to_quat(const double deg[3], double q[4]) {
    double hx = deg[0] * kDegToRad * 0.5, hy = deg[1] * kDegToRad * 0.5, hz = deg[2] * kDegToRad * 0.5;
    double c1 = std::cos(hx), c2 = std::cos(hy), c3 = std::cos(hz);
    double s1 = std::sin(hx), s2 = std::sin(hy), s3 = std::sin(hz);
    q[0] = s1*c2*c3 + c1*s2*s3;
    q[1] = c1*s2*c3 - s1*c2*s3;
    q[2] = c1*c2*s3 + s1*s2*c3;
    q[3] = c1*c2*c3 - s1*s2*s3;
}

// -180 reads as 180 and -0 as 0, so one orientation has one answer.
double tidy_degrees(double rad) {
    double d = rad * kRadToDeg;
    if (d <= -180.0 + 1e-9) d = 180.0;
    if (std::fabs(d) < 1e-12) d = 0.0;
    return d;
}

void quat_to_euler(const double q[4], double deg[3]) {
    double r[3][3];
    quat_to_rows(q, r);
    double sy = std::max(-1.0, std::min(1.0, r[0][2]));
    double x, z;
    if (std::fabs(sy) < 0.9999999) {
        x = std::atan2(-r[1][2], r[2][2]);
        z = std::atan2(-r[0][1], r[0][0]);
    } else {
        x = std::atan2(r[2][1], r[1][1]);
        z = 0;
    }
    deg[0] = tidy_degrees(x);
    deg[1] = tidy_degrees(std::asin(sy));
    deg[2] = tidy_degrees(z);
}

double length3(const double v[3]) { return std::sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]); }

void normalize3(double v[3]) {
    double len = length3(v);
    if (len > 0) { v[0] /= len; v[1] /= len; v[2] /= len; }
}

void cross3(double out[3], const double a[3], const double b[3]) {
    out[0] = a[1]*b[2] - a[2]*b[1];
    out[1] = a[2]*b[0] - a[0]*b[2];
    out[2] = a[0]*b[1] - a[1]*b[0];
}

void look_at(int64_t handle, Object& o, const double target[3]) {
    double wm[16];
    world_matrix(handle, wm);
    double z[3];
    for (int i = 0; i < 3; i++)
        z[i] = is_camera(o.kind) ? wm[12 + i] - target[i] : target[i] - wm[12 + i];
    if (length3(z) <= 1e-9 * (1 + length3(&wm[12]))) return;
    normalize3(z);
    const double up[3] = {0, 1, 0};
    double x[3];
    cross3(x, up, z);
    if (length3(x) < 1e-12) {
        z[2] += 1e-4;
        normalize3(z);
        cross3(x, up, z);
    }
    normalize3(x);
    double y[3];
    cross3(y, z, x);

    double r[3][3];
    for (int row = 0; row < 3; row++) { r[row][0] = x[row]; r[row][1] = y[row]; r[row][2] = z[row]; }
    double q_world[4];
    rows_to_quat(r, q_world);

    if (o.parent != 0) {
        double pm[16];
        world_matrix(o.parent, pm);
        double pr[3][3];
        for (int col = 0; col < 3; col++) {
            double axis[3] = {pm[col*4], pm[col*4 + 1], pm[col*4 + 2]};
            normalize3(axis);
            for (int row = 0; row < 3; row++) pr[row][col] = axis[row];
        }
        double qp[4];
        rows_to_quat(pr, qp);
        double qp_inverse[4] = {-qp[0], -qp[1], -qp[2], qp[3]};
        quat_multiply(o.quaternion, qp_inverse, q_world);
    } else {
        for (int i = 0; i < 4; i++) o.quaternion[i] = q_world[i];
    }
}

void detach(int64_t handle, Object& o) {
    if (o.parent == 0) return;
    if (Object* p = find(o.parent)) {
        auto& kids = p->children;
        kids.erase(std::remove(kids.begin(), kids.end(), handle), kids.end());
    }
    o.parent = 0;
}

}  // namespace

bool is_node(Kind k) {
    return k == Kind::Scene || k == Kind::Group || k == Kind::Mesh || k == Kind::Emitter || k == Kind::Label || k == Kind::Lines ||
           k == Kind::Points || k == Kind::Sprite || is_camera(k) ||
           is_light(k);
}
bool is_camera(Kind k) { return k == Kind::Perspective || k == Kind::Orthographic; }
bool is_geometry(Kind k) {
    return k == Kind::Box || k == Kind::Sphere || k == Kind::Plane || k == Kind::Cylinder ||
           k == Kind::Torus || k == Kind::Disc || k == Kind::Geometry;
}
bool is_light(Kind k) {
    return k == Kind::Ambient || k == Kind::Hemisphere || k == Kind::Directional || k == Kind::Point ||
           k == Kind::Spot;
}
bool is_texture(Kind k) { return k == Kind::Texture; }
bool is_lit(Kind k) { return k == Kind::Lambert || k == Kind::Phong || k == Kind::Standard || k == Kind::Toon || k == Kind::Shader; }
bool is_material(Kind k) { return k == Kind::Basic || k == Kind::Normal || is_lit(k); }

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Scene:        return "scene";
        case Kind::Group:        return "group";
        case Kind::Mesh:         return "mesh";
        case Kind::Perspective:  return "perspective";
        case Kind::Orthographic: return "orthographic";
        case Kind::Box:          return "box";
        case Kind::Sphere:       return "sphere";
        case Kind::Plane:        return "plane";
        case Kind::Cylinder:     return "cylinder";
        case Kind::Torus:        return "torus";
        case Kind::Disc:         return "disc";
        case Kind::Geometry:     return "geometry";
        case Kind::Texture:      return "texture";
        case Kind::Emitter:      return "emitter";
        case Kind::Label:        return "label";
        case Kind::Ambient:     return "ambient";
        case Kind::Hemisphere:   return "hemisphere";
        case Kind::Directional:  return "directional";
        case Kind::Point:        return "point";
        case Kind::Spot:         return "spot";
        case Kind::Lambert:      return "lambert";
        case Kind::Phong:        return "phong";
        case Kind::Standard:     return "standard";
        case Kind::Basic:        return "basic";
        case Kind::Normal:       return "normal";
        case Kind::Toon:         return "toon";
        case Kind::Shader:       return "shader";
        case Kind::Sprite:       return "sprite";
        case Kind::Lines:        return "lines";
        case Kind::Points:       return "points";
        case Kind::Clip:         return "clip";
    }
    return "";
}

Object* find(int64_t handle) {
    if (handle < 1 || handle > (int64_t)g_objects.size()) return nullptr;
    return g_objects[(size_t)handle - 1].get();
}

Object& object_at(int64_t handle, const char* fn) {
    Object* o = find(handle);
    if (!o) fail(fn, "no object with handle " + std::to_string(handle));
    return *o;
}

int64_t create(const std::string& kind, const char* fn) {
    static const Kind kinds[] = {Kind::Scene, Kind::Group, Kind::Mesh, Kind::Perspective,
                                 Kind::Orthographic, Kind::Box, Kind::Sphere, Kind::Plane, Kind::Cylinder,
                                 Kind::Torus, Kind::Geometry, Kind::Basic, Kind::Normal, Kind::Ambient,
                                 Kind::Hemisphere, Kind::Directional, Kind::Point, Kind::Spot, Kind::Lambert,
                                 Kind::Phong, Kind::Standard, Kind::Texture, Kind::Emitter, Kind::Label,
                                 Kind::Toon, Kind::Lines, Kind::Points, Kind::Clip, Kind::Shader, Kind::Sprite, Kind::Disc};
    for (Kind k : kinds) {
        if (kind == kind_name(k)) {
            auto o = std::make_unique<Object>();
            o->kind = k;
            switch (k) {
                case Kind::Sphere:   o->segments_a = 32; o->segments_b = 16; break;
                case Kind::Cylinder: o->segments_a = 32; o->segments_b = 1; break;
                case Kind::Torus:    o->radius2 = 0.4; o->segments_a = 12; o->segments_b = 48; break;
                case Kind::Disc:     o->segments_a = 32; break;
                case Kind::Label:    o->size = 1; break;
                case Kind::Points:   o->size = 4; break;
                case Kind::Sprite:   o->size = 1; o->world_units = true; o->aspect = 0; break;
                default: break;
            }
            const size_t vertices = shape_vertices(*o);
            if (g_shape_vertices + vertices > kMostShapeVertices) over_budget(g_shape_vertices + vertices, fn);
            g_shape_vertices += vertices;
            g_objects.push_back(std::move(o));
            return (int64_t)g_objects.size();
        }
    }
    fail(fn, "unknown kind " + quoted(kind));
}

// Points a mesh's geometry or material slot at another object and keeps both use counts.
static void use(int64_t& slot, int64_t next) {
    if (Object* old = find(slot)) old->users--;
    if (Object* now = find(next)) now->users++;
    slot = next;
}

// Which of the two segment counts a property names, and its limits.
struct Segments { int Object::*count; int least, most; };

bool segments_of(Kind k, const std::string& p, Segments& out) {
    if (p == "widthsegments")   { out = {&Object::segments_a, k == Kind::Sphere ? 3 : 1, 512}; return true; }
    if (p == "heightsegments")  { out = {&Object::segments_b, k == Kind::Sphere ? 2 : 1, 512}; return true; }
    if (p == "radialsegments")  { out = {&Object::segments_a, 3, 512}; return true; }
    if (p == "tubularsegments") { out = {&Object::segments_b, 3, 2048}; return true; }
    return false;
}

// The size a property of a geometry names, or nullptr.
double* size_of(Object& o, const std::string& p) {
    if (p == "width")  return &o.width;
    if (p == "height") return &o.height;
    if (p == "depth")  return &o.depth;
    if (p == "radius" || p == "radiustop") return &o.radius;
    if (p == "radiusbottom" || p == "tube") return &o.radius2;
    return nullptr;
}

void changed(Object& geometry) {
    geometry.shape.reset();
    geometry.revision++;
}

void array_in(const Prop& v, const std::string& p, const char* fn) {
    if (v.type != Prop::Vector) fail(fn, quoted(p) + " needs an array of numbers");
}

void set_instances(Object& o, const std::string& p, const Prop& v, const char* fn) {
    array_in(v, p, fn);
    const bool places = p == "instances";
    const size_t each = places ? 9 : 3;
    const size_t n = v.vector.size();
    if (n % each != 0)
        fail(fn, quoted(p) + " needs " + std::to_string(each) + " numbers for each instance, got " + std::to_string(n));
    if (n / each > kMostInstances) fail(fn, "a mesh holds at most " + std::to_string(kMostInstances) + " instances");
    for (size_t i = 0; i < n; i++) {
        const double d = v.vector[i];
        if (!std::isfinite(d)) fail(fn, quoted(p) + " needs finite numbers");
        if (places && i % 9 >= 6 && d <= 0)
            fail(fn, quoted(p) + ": the scale of instance " + std::to_string(i / 9) + " must be above 0");
        if (!places && (d < 0 || d > 255)) fail(fn, quoted(p) + " needs colours from 0 to 255");
    }
    (places ? o.instances : p == "instancecolors" ? o.instancecolors : o.instanceemissive) = v.vector;
    o.instance_revision++;
    if (places) o.places_revision++;
}

void set_own_array(Object& o, const std::string& p, const Prop& v, const char* fn) {
    array_in(v, p, fn);
    const size_t vertices = o.positions.size() / 3;
    const size_t n = v.vector.size();
    if (p == "positions") {
        if (n % 3 != 0) fail(fn, quoted(p) + " needs 3 numbers for each vertex, got " + std::to_string(n));
        if (n / 3 > kMostVertices) fail(fn, "a geometry holds at most " + std::to_string(kMostVertices) + " vertices");
        if (n / 3 != vertices) { o.normals.clear(); o.uvs.clear(); o.colors.clear(); o.indices.clear(); }
        if (n / 3 != vertices) o.morphs.clear();
        if (n / 3 != vertices) o.outlineweights.clear();
        if (n / 3 != vertices) { o.joints.clear(); o.jointweights.clear(); }
        o.positions = v.vector;
    } else if (p == "joints") {
        if (n != 0 && n != vertices * 4)
            fail(fn, quoted(p) + " needs 4 numbers for each of the " + std::to_string(vertices) + " vertices, got " + std::to_string(n));
        for (double d : v.vector)
            if (!(d >= 0 && d < (double)kMostBones) || d != std::floor(d))
                fail(fn, quoted(p) + " needs whole numbers from 0 to " + std::to_string(kMostBones - 1));
        o.joints = v.vector;
    } else if (p == "jointweights") {
        if (n != 0 && n != vertices * 4)
            fail(fn, quoted(p) + " needs 4 numbers for each of the " + std::to_string(vertices) + " vertices, got " + std::to_string(n));
        std::vector<double> shares = v.vector;
        for (size_t at = 0; at + 4 <= n; at += 4) {
            double sum = 0;
            for (size_t k = 0; k < 4; k++) {
                const double d = shares[at + k];
                if (!std::isfinite(d) || d < 0) fail(fn, quoted(p) + " needs finite numbers of 0 or more");
                sum += d;
            }
            if (!(sum > 0) || !std::isfinite(sum))
                fail(fn, quoted(p) + ": the four shares of vertex " + std::to_string(at / 4) + " are all 0");
            if (sum != 1.0)
                for (size_t k = 0; k < 4; k++) shares[at + k] /= sum;
        }
        o.jointweights = std::move(shares);
    } else if (p == "outlineweights") {
        if (n != 0 && n != vertices)
            fail(fn, quoted(p) + " needs 1 number for each of the " + std::to_string(vertices) + " vertices, got " + std::to_string(n));
        for (double d : v.vector)
            if (!(d >= 0 && d <= 1)) fail(fn, quoted(p) + " needs numbers from 0 to 1");
        o.outlineweights = v.vector;
    } else if (p == "colors") {
        if (n != 0 && n != vertices * 3)
            fail(fn, quoted(p) + " needs 3 numbers for each of the " + std::to_string(vertices) + " vertices, got " + std::to_string(n));
        for (double d : v.vector)
            if (!(d >= 0 && d <= 255)) fail(fn, quoted(p) + " needs colours from 0 to 255");
        o.colors = v.vector;
    } else if (p == "normals" || p == "uvs") {
        const size_t each = p == "normals" ? 3 : 2;
        if (n != 0 && n != vertices * each)
            fail(fn, quoted(p) + " needs " + std::to_string(each) + " numbers for each of the " +
                     std::to_string(vertices) + " vertices, got " + std::to_string(n));
        (p == "normals" ? o.normals : o.uvs) = v.vector;
    } else {
        if (n % 3 != 0) fail(fn, quoted(p) + " needs 3 numbers for each triangle, got " + std::to_string(n));
        if (n / 3 > kMostVertices) fail(fn, "a geometry holds at most " + std::to_string(kMostVertices) + " triangles");
        std::vector<uint32_t> indices(n);
        for (size_t i = 0; i < n; i++) {
            const double d = v.vector[i];
            if (!std::isfinite(d) || !(d >= 0) || d != std::floor(d) || d >= (double)vertices)
                fail(fn, "index " + std::to_string(i) + " of " + quoted(p) + " names no vertex; there are " +
                         std::to_string(vertices));
            indices[i] = (uint32_t)d;
        }
        o.indices = std::move(indices);
    }
    changed(o);
}

// The place of the morph target with a name, or the number of targets.
size_t morph_at(const std::vector<Morph>& morphs, const std::string& name) {
    size_t at = 0;
    while (at < morphs.size() && morphs[at].name != name) at++;
    return at;
}

// Adds or replaces the morph targets given; one without "positions" is taken out.
void set_morph(Object& o, const Prop& v, const char* fn) {
    if (v.type != Prop::Morphs)
        fail(fn, "\"morph\" needs a map with \"name\" and \"positions\", or an array of such maps");
    const size_t vertices = o.positions.size() / 3;
    // name and blocks of vertices of each target as they will be
    std::vector<std::pair<std::string, size_t>> plan;
    for (const Morph& m : o.morphs) plan.emplace_back(m.name, m.normals.empty() ? 1 : 2);
    for (const Morph& m : v.morphs) {
        if (m.name.empty()) fail(fn, "a morph target needs a \"name\"");
        const std::string said = "morph target " + quoted(m.name) + ": ";
        if (!m.positions.empty() && m.positions.size() != vertices * 3)
            fail(fn, said + "\"positions\" needs 3 numbers for each of the " + std::to_string(vertices) +
                     " vertices, got " + std::to_string(m.positions.size()));
        if (!m.normals.empty() && m.normals.size() != vertices * 3)
            fail(fn, said + "\"normals\" needs 3 numbers for each of the " + std::to_string(vertices) +
                     " vertices, got " + std::to_string(m.normals.size()));
        if (m.positions.empty() && !m.normals.empty()) fail(fn, said + "\"normals\" without \"positions\"");
        for (double d : m.positions)
            if (!std::isfinite(d)) fail(fn, said + "\"positions\" needs finite numbers");
        for (double d : m.normals)
            if (!std::isfinite(d)) fail(fn, said + "\"normals\" needs finite numbers");
        size_t at = 0;
        while (at < plan.size() && plan[at].first != m.name) at++;
        const size_t blocks = m.normals.empty() ? 1 : 2;
        if (m.positions.empty()) {
            if (at < plan.size()) plan.erase(plan.begin() + (ptrdiff_t)at);
        } else if (at < plan.size()) {
            plan[at].second = blocks;
        } else {
            plan.emplace_back(m.name, blocks);
        }
    }
    if (plan.size() > kMostMorphs)
        fail(fn, "a geometry holds at most " + std::to_string(kMostMorphs) + " morph targets");
    size_t blocks = 0;
    for (const auto& one : plan) blocks += one.second;
    if (blocks * vertices > kMostMorphVertices)
        fail(fn, "the morph targets of a geometry hold at most " + std::to_string(kMostMorphVertices) +
                 " vertices in all (a target counts its vertices once, and once more with \"normals\"), these would hold " +
                 std::to_string(blocks * vertices));
    for (const Morph& m : v.morphs) {
        const size_t at = morph_at(o.morphs, m.name);
        if (m.positions.empty()) {
            if (at < o.morphs.size()) o.morphs.erase(o.morphs.begin() + (ptrdiff_t)at);
            continue;
        }
        if (at == o.morphs.size()) o.morphs.emplace_back();
        Morph& into = o.morphs[at];
        into.name = m.name;
        into.positions = m.positions;
        into.normals = m.normals;
        for (int axis = 0; axis < 3; axis++) {
            into.lo[axis] = into.hi[axis] = into.positions[axis];
            for (size_t i = axis; i < into.positions.size(); i += 3) {
                into.lo[axis] = std::min(into.lo[axis], into.positions[i]);
                into.hi[axis] = std::max(into.hi[axis], into.positions[i]);
            }
        }
    }
    changed(o);
}

// Keeps the morph targets named, in the order they are named, and drops the others.
void keep_morphs(Object& o, const Prop& v, const char* fn) {
    if (v.type != Prop::Texts) fail(fn, "\"morphs\" needs an array of the names to keep");
    std::vector<size_t> order;
    for (const std::string& name : v.texts) {
        const size_t at = morph_at(o.morphs, name);
        if (at == o.morphs.size()) fail(fn, "\"morphs\": there is no morph target " + quoted(name));
        if (std::find(order.begin(), order.end(), at) != order.end())
            fail(fn, "\"morphs\" names the morph target " + quoted(name) + " twice");
        order.push_back(at);
    }
    std::vector<Morph> kept;
    kept.reserve(order.size());
    for (size_t at : order) kept.push_back(std::move(o.morphs[at]));
    o.morphs = std::move(kept);
    changed(o);
}

void set_weights(Object& o, const Prop& v, const char* fn) {
    if (v.type != Prop::Weights) fail(fn, "\"weights\" needs a map of names and numbers");
    if (v.weights.size() > kMostWeights)
        fail(fn, "a mesh holds at most " + std::to_string(kMostWeights) + " weights");
    for (const auto& w : v.weights) {
        if (w.first.empty()) fail(fn, "a weight needs the name of a morph target");
        if (!std::isfinite(w.second)) fail(fn, "the weight of " + quoted(w.first) + " must be a finite number");
    }
    o.weights = v.weights;
    o.weights_revision++;
}

void set_geometry(Object& o, const std::string& p, const Prop& v, const char* fn) {
    if (o.kind == Kind::Geometry) { set_own_array(o, p, v, fn); return; }
    if (p == "open") {
        if (v.type == Prop::Boolean) o.open = v.flag;
        else if (v.type == Prop::Number) o.open = v.number != 0;
        else fail(fn, quoted(p) + " needs TRUE or FALSE");
        changed(o);
        return;
    }
    const double n = number_in(v, p, fn);
    Segments s;
    if (segments_of(o.kind, p, s)) {
        if (!std::isfinite(n) || !(n >= s.least && n <= s.most) || n != std::floor(n))
            fail(fn, quoted(p) + " needs a whole number from " + std::to_string(s.least) + " to " +
                     std::to_string(s.most));
        const int before = o.*s.count;
        const size_t others = g_shape_vertices - shape_vertices(o);
        o.*s.count = (int)n;
        const size_t all = others + shape_vertices(o);
        if (all > kMostShapeVertices) {
            o.*s.count = before;
            over_budget(all, fn);
        }
        g_shape_vertices = all;
    } else {
        *size_of(o, p) = n;
    }
    changed(o);
}

Prop get_geometry(Object& o, const std::string& p) {
    if (p == "positions") return vector_out(o.positions.data(), o.positions.size());
    if (p == "normals")   return vector_out(o.normals.data(), o.normals.size());
    if (p == "uvs")       return vector_out(o.uvs.data(), o.uvs.size());
    if (p == "colors")    return vector_out(o.colors.data(), o.colors.size());
    if (p == "outlineweights") return vector_out(o.outlineweights.data(), o.outlineweights.size());
    if (p == "joints")       return vector_out(o.joints.data(), o.joints.size());
    if (p == "jointweights") return vector_out(o.jointweights.data(), o.jointweights.size());
    if (p == "indices") {
        Prop r; r.type = Prop::Vector; r.vector.assign(o.indices.begin(), o.indices.end()); return r;
    }
    if (p == "open") { Prop r; r.type = Prop::Boolean; r.flag = o.open; return r; }
    Segments s;
    if (segments_of(o.kind, p, s)) return handle_out(o.*s.count);
    if (double* size = size_of(o, p)) return number_out(*size);
    const Shape& shape = shape_of(o);
    if (p == "vertices")  return handle_out((int64_t)(shape.positions.size() / 3));
    if (p == "triangles") return handle_out((int64_t)(shape.indices.size() / 3));
    if (!shape.has_bounds) return vector_out(nullptr, 0);
    if (p == "bounds") {
        const double box[6] = {shape.lo[0], shape.lo[1], shape.lo[2], shape.hi[0], shape.hi[1], shape.hi[2]};
        return vector_out(box, 6);
    }
    return vector_out(shape.sphere, 4);
}

// A number property of a light or a lit material and the values it takes:
// from `least` (or above it) up to `most`.
struct Ranged { double Object::*field; double least, most; bool above_least; };

bool ranged_of(const std::string& p, Ranged& out) {
    const double none = HUGE_VAL;
    if (p == "intensity") { out = {&Object::intensity, 0, none, false}; return true; }
    if (p == "distance")  { out = {&Object::distance, 0, none, false}; return true; }
    if (p == "decay")     { out = {&Object::decay, 0, none, false}; return true; }
    if (p == "mindistance") { out = {&Object::mindistance, 0, none, true}; return true; }
    if (p == "angle")     { out = {&Object::angle, 0, 90, true}; return true; }
    if (p == "penumbra")  { out = {&Object::penumbra, 0, 1, false}; return true; }
    if (p == "shininess") { out = {&Object::shininess, 0, none, false}; return true; }
    if (p == "metalness") { out = {&Object::metalness, 0, 1, false}; return true; }
    if (p == "roughness") { out = {&Object::roughness, 0, 1, false}; return true; }
    if (p == "opacity")   { out = {&Object::opacity, 0, 1, false}; return true; }
    if (p == "alphatest") { out = {&Object::alphatest, 0, 1, false}; return true; }
    if (p == "fogdensity") { out = {&Object::fogdensity, 0, none, false}; return true; }
    if (p == "environmentintensity") { out = {&Object::environmentintensity, 0, none, false}; return true; }
    if (p == "shadowbias") { out = {&Object::shadowbias, 0, 1, false}; return true; }
    if (p == "shadowsoft") { out = {&Object::shadowsoft, 0, 8, false}; return true; }
    if (p == "shadowbox")  { out = {&Object::shadowbox, 0, none, true}; return true; }
    if (p == "shadowfar")  { out = {&Object::shadowfar, 0, none, true}; return true; }
    if (p == "cascadesplit") { out = {&Object::cascadesplit, 0, 1, false}; return true; }
    if (p == "lightsize")  { out = {&Object::lightsize, 0, none, false}; return true; }
    if (p == "lightangle") { out = {&Object::lightangle, 0, 30, false}; return true; }
    if (p == "emissiveintensity") { out = {&Object::emissiveintensity, 0, none, false}; return true; }
    if (p == "exposure")  { out = {&Object::exposure, 0, 100, false}; return true; }
    if (p == "gamma")     { out = {&Object::gamma, 0.1, 5, false}; return true; }
    if (p == "vignette")  { out = {&Object::vignette, 0, 1, false}; return true; }
    if (p == "bloom")     { out = {&Object::bloom, 0, 10, false}; return true; }
    if (p == "bloomthreshold") { out = {&Object::bloomthreshold, 0, none, false}; return true; }
    if (p == "bloomradius") { out = {&Object::bloomradius, 0, 1, false}; return true; }
    if (p == "aperture")  { out = {&Object::aperture, 0, 100, false}; return true; }
    if (p == "focus")     { out = {&Object::focus, 0, none, true}; return true; }
    if (p == "halftone")      { out = {&Object::halftone, 0, 1, false}; return true; }
    if (p == "halftonesize")  { out = {&Object::halftonesize, 2, 256, false}; return true; }
    if (p == "halftoneangle") { out = {&Object::halftoneangle, -360, 360, false}; return true; }
    if (p == "halftonerange") { out = {&Object::halftonerange, 0, 1, true}; return true; }
    if (p == "speedlines")    { out = {&Object::speedlines, 0, 1, false}; return true; }
    if (p == "speedradius")   { out = {&Object::speedradius, 0, 2, false}; return true; }
    if (p == "speedrate")     { out = {&Object::speedrate, 0, 1000, false}; return true; }
    if (p == "grain")         { out = {&Object::grain, 0, 1, false}; return true; }
    if (p == "grainsize")     { out = {&Object::grainsize, 0.5, 64, false}; return true; }
    if (p == "grainspeed")    { out = {&Object::grainspeed, 0, 1000, false}; return true; }
    if (p == "occlusion")     { out = {&Object::occlusion, 0, 1, false}; return true; }
    if (p == "occlusionradius") { out = {&Object::occlusionradius, 0, none, true}; return true; }
    if (p == "rate") { out = {&Object::rate, 0, 100000, false}; return true; }
    if (p == "duration") { out = {&Object::duration, 0, none, false}; return true; }
    if (p == "life") { out = {&Object::life, 0, 1000, true}; return true; }
    if (p == "lifespread") { out = {&Object::lifespread, 0, 1, false}; return true; }
    if (p == "radius") { out = {&Object::emit_radius, 0, none, false}; return true; }
    if (p == "spread") { out = {&Object::spread, 0, 180, false}; return true; }
    if (p == "speedspread") { out = {&Object::speedspread, 0, 1, false}; return true; }
    if (p == "size") { out = {&Object::size, 0, none, false}; return true; }
    if (p == "sizeend") { out = {&Object::sizeend, 0, none, false}; return true; }
    if (p == "opacityend") { out = {&Object::opacityend, 0, 1, false}; return true; }
    if (p == "drag") { out = {&Object::drag, 0, 100, false}; return true; }
    if (p == "wander") { out = {&Object::wander, 0, none, false}; return true; }
    if (p == "wanderspeed") { out = {&Object::wanderspeed, 0, 100, false}; return true; }
    if (p == "spin") { out = {&Object::spin, -36000, 36000, false}; return true; }
    if (p == "spinspread") { out = {&Object::spinspread, 0, 1, false}; return true; }
    if (p == "flutter") { out = {&Object::flutter, -36000, 36000, false}; return true; }
    if (p == "edge") { out = {&Object::edge, 0, 1, false}; return true; }
    if (p == "rim") { out = {&Object::rim, 0, 1, false}; return true; }
    if (p == "highlight") { out = {&Object::highlight, 0, 1, false}; return true; }
    if (p == "highlightsize") { out = {&Object::highlightsize, 0, 1, false}; return true; }
    if (p == "outline") { out = {&Object::outline, 0, 64, false}; return true; }
    if (p == "width") { out = {&Object::width, 0, none, false}; return true; }
    if (p == "dash") { out = {&Object::dash, 0, none, false}; return true; }
    if (p == "gap") { out = {&Object::gap, 0, none, false}; return true; }
    if (p == "soft") { out = {&Object::soft, 0, 1, false}; return true; }
    if (p == "triplanar") { out = {&Object::triplanar, 0, 1000000, false}; return true; }
    if (p == "translucency") { out = {&Object::translucency, 0, 1, false}; return true; }
    return false;
}

// The colour or place a property of a light or a lit material names, or nullptr.
double* triple_of(Object& o, const std::string& p) {
    if (p == "target")      return o.target;
    if (p == "groundcolor") return o.groundcolor;
    if (p == "velocity")    return o.velocity;
    if (p == "gravity")     return o.gravity;
    if (p == "colorend")    return o.colorend;
    if (p == "emissive")    return o.emissive;
    if (p == "specular")    return o.specular;
    if (p == "fogcolor")    return o.fogcolor;
    if (p == "halftonecolor") return o.halftonecolor;
    if (p == "speedcolor")    return o.speedcolor;
    if (p == "rimcolor")    return o.rimcolor;
    if (p == "highlightcolor") return o.highlightcolor;
    if (p == "outlinecolor") return o.outlinecolor;
    if (p == "translucentcolor") return o.translucentcolor;
    return nullptr;
}

std::string plain_number(double d) {
    std::string s = std::to_string(d);
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

void set_ranged(Object& o, const Ranged& r, const std::string& p, const Prop& v, const char* fn) {
    const double n = number_in(v, p, fn);
    const bool low = r.above_least ? n > r.least : n >= r.least;
    if (std::isnan(n) || !low || n > r.most || (r.most == HUGE_VAL && !std::isfinite(n))) {
        std::string need = std::string(r.above_least ? "above " : "from ") + plain_number(r.least);
        if (r.most != HUGE_VAL) need += std::string(r.above_least ? " up to " : " to ") + plain_number(r.most);
        else if (!r.above_least) need = "of " + plain_number(r.least) + " or more";
        fail(fn, quoted(p) + " needs a number " + need);
    }
    o.*r.field = n;
}

const char* const kMapNames[kMapSlots] = {"map", "emissivemap", "normalmap", "roughnessmap", "metalnessmap"};
const char* const kWrapNames[3] = {"repeat", "clamp", "mirror"};

int slot_of(const std::string& p) {
    for (int i = 0; i < kMapSlots; i++) if (p == kMapNames[i]) return i;
    return -1;
}

bool bool_in(const Prop& v, const std::string& p, const char* fn) {
    if (v.type == Prop::Boolean) return v.flag;
    if (v.type != Prop::Number) fail(fn, quoted(p) + " needs TRUE or FALSE");
    return v.number != 0;
}

Prop bool_out(bool b) { Prop r; r.type = Prop::Boolean; r.flag = b; return r; }
Prop text_out(const std::string& s) { Prop r; r.type = Prop::Text; r.text = s; return r; }

void set_map(Object& o, int slot, const std::string& p, const Prop& v, const char* fn) {
    MapSlot& m = o.maps[slot];
    if (v.type == Prop::Text) {
        use(m.texture, 0);
        m.texture = 0;
        m.path = v.text;
        return;
    }
    if (v.type != Prop::Number) fail(fn, quoted(p) + " needs the path of a picture or the handle of a \"texture\"");
    const int64_t texture = handle_in(v, p, is_texture, "\"texture\"", fn);
    if (const Object* t = find(texture))
        if (!t->files.empty())
            fail(fn, quoted(p) + " cannot show a cube map, texture " + std::to_string(texture) + " has \"files\"");
    use(m.texture, texture);
    m.texture = texture;
    m.path.clear();
}

// What a "sprite" has besides the properties read by name for every kind.
bool set_sprite(Object& o, const std::string& p, const Prop& v, const char* fn) {
    if (p == "anchor") {
        if (v.type != Prop::Vector || v.vector.size() != 2 || !std::isfinite(v.vector[0]) || !std::isfinite(v.vector[1]))
            fail(fn, quoted(p) + " needs 2 finite numbers");
        o.anchor[0] = v.vector[0];
        o.anchor[1] = v.vector[1];
    } else if (p == "aspect") {
        const double n = number_in(v, p, fn);
        if (!(n >= 0) || !std::isfinite(n)) fail(fn, quoted(p) + " needs a number of 0 or more");
        o.aspect = n;
    } else if (p == "blending") {
        if (v.type != Prop::Text || (v.text != "normal" && v.text != "additive"))
            fail(fn, quoted(p) + " needs \"normal\" or \"additive\"");
        o.additive = v.text == "additive";
    } else if (p == "depthtest") {
        o.depthtest = bool_in(v, p, fn);
    } else if (p == "worldsize") {
        o.world_units = bool_in(v, p, fn);
    } else {
        return false;
    }
    return true;
}

// "values" of a "shader": names and one to four numbers for each.
void set_values(Object& o, const Prop& v, const char* fn) {
    if (v.type != Prop::Values) fail(fn, "\"values\" needs a map of names and numbers");
    const std::vector<std::pair<std::string, Prop>> none;
    const auto& fields = v.records.empty() ? none : v.records[0].fields;
    if (fields.size() > kMostShaderValues)
        fail(fn, "\"values\" has at most " + std::to_string(kMostShaderValues) + " entries");
    std::vector<ShaderValue> values;
    for (const auto& field : fields) {
        const std::string& name = field.first;
        bool good = !name.empty() && name.size() <= 64 && std::isalpha((unsigned char)name[0]) &&
                    name.find("__") == std::string::npos && name.compare(0, 3, "gl_") != 0;
        for (char c : name) good = good && (std::isalnum((unsigned char)c) || c == '_');
        if (!good) fail(fn, "\"values\": " + quoted(name) + " is no name for a value (letters, digits and _, a letter first)");
        ShaderValue value;
        value.name = name;
        if (field.second.type == Prop::Number) value.numbers = {field.second.number};
        else if (field.second.type == Prop::Vector) value.numbers = field.second.vector;
        if (value.numbers.empty() || value.numbers.size() > 4 || (field.second.type == Prop::Vector && value.numbers.size() < 2))
            fail(fn, "\"values\": " + quoted(name) + " needs a number or an array of 2 to 4 numbers");
        for (double d : value.numbers)
            if (!std::isfinite(d) || std::fabs(d) > 3.4e38) fail(fn, "\"values\": " + quoted(name) + " has a number that is not finite");
        values.push_back(std::move(value));
    }
    o.values = std::move(values);
}

Prop values_out(const Object& o) {
    Prop r;
    r.type = Prop::Values;
    r.records.emplace_back();
    for (const ShaderValue& v : o.values)
        r.records[0].fields.emplace_back(v.name, v.numbers.size() == 1 ? number_out(v.numbers[0])
                                                                       : vector_out(v.numbers.data(), v.numbers.size()));
    return r;
}

// The picture of the surroundings of a scene: a path, or a "texture" with
// its "file" or its six "files".
void set_environment(Object& o, const std::string& p, const Prop& v, const char* fn) {
    MapSlot& m = o.environment;
    if (v.type == Prop::Text) {
        use(m.texture, 0);
        m.path = v.text;
        return;
    }
    if (v.type != Prop::Number) fail(fn, quoted(p) + " needs the path of a picture or the handle of a \"texture\"");
    const int64_t texture = handle_in(v, p, is_texture, "\"texture\"", fn);
    if (const Object* t = find(texture))
        if (t->picture_camera != 0 || t->picture_mirror != 0)
            fail(fn, quoted(p) + " needs a picture file, texture " + std::to_string(texture) + " is drawn by a camera or a mirror");
    use(m.texture, texture);
    m.path.clear();

}

// The properties of a texture whose picture the engine draws; false for any other.
bool set_drawn_picture(Object& o, const std::string& p, const Prop& v, const char* fn) {
    if (p == "camera" || p == "mirror") {
        const bool mirror = p == "mirror";
        const int64_t h = mirror ? handle_in(v, p, [](Kind k) { return k == Kind::Mesh; }, "\"mesh\" with a \"plane\"", fn)
                                 : handle_in(v, p, is_camera, "camera", fn);
        if (h != 0) {
            if (o.users > 0)
                for (const std::unique_ptr<Object>& user : g_objects)
                    if (user && user->environment.texture != 0 && find(user->environment.texture) == &o)
                        fail(fn, "the \"environment\" of a scene uses this texture and needs a picture file");
            o.file.clear();
            o.held.reset();
            o.files.clear();
            (mirror ? o.picture_camera : o.picture_mirror) = 0;
        }
        (mirror ? o.picture_mirror : o.picture_camera) = h;
    } else if (p == "scene") {
        o.picture_scene = handle_in(v, p, [](Kind k) { return k == Kind::Scene; }, "\"scene\"", fn);
    } else if (p == "width" || p == "height") {
        const double n = number_in(v, p, fn);
        if (!(n >= 1 && n <= 4096) || n != std::floor(n)) fail(fn, quoted(p) + " needs a whole number from 1 to 4096");
        (p == "width" ? o.picture_width : o.picture_height) = (int)n;
    } else if (p == "live") {
        o.picture_live = bool_in(v, p, fn);
    } else {
        return false;
    }
    o.picture_edit++;
    return true;
}

void set_texture(Object& o, const std::string& p, const Prop& v, const char* fn) {
    if (set_drawn_picture(o, p, v, fn)) return;
    if (p == "file") {
        if (v.type != Prop::Text) fail(fn, quoted(p) + " needs a string");
        o.file = v.text;
        o.held.reset();
        if (!o.file.empty()) { o.files.clear(); o.picture_camera = o.picture_mirror = 0; }
    } else if (p == "files") {
        const bool none = v.type == Prop::Vector && v.vector.empty();
        if (!none && (v.type != Prop::Texts || (v.texts.size() != 6 && !v.texts.empty())))
            fail(fn, quoted(p) + " needs an array of the six paths of a cube map (+x, -x, +y, -y, +z, -z), or an empty array");
        if (!none && !v.texts.empty() && o.users > 0)
            for (const std::unique_ptr<Object>& user : g_objects) {
                if (!user || (!is_material(user->kind) && user->kind != Kind::Sprite)) continue;
                for (const MapSlot& m : user->maps)
                    if (m.texture != 0 && find(m.texture) == &o)
                        fail(fn, quoted(p) + " makes a cube map, which the " +
                                 (user->kind == Kind::Sprite ? "sprite" : "material") + " that uses this texture cannot show");
            }
        o.files = none ? std::vector<std::string>() : v.texts;
        if (!o.files.empty()) { o.file.clear(); o.held.reset(); o.picture_camera = o.picture_mirror = 0; }
    } else if (p == "wraps" || p == "wrapt") {
        int found = -1;
        for (int i = 0; i < 3; i++) if (v.type == Prop::Text && v.text == kWrapNames[i]) found = i;
        if (found < 0) fail(fn, quoted(p) + " needs \"repeat\", \"clamp\" or \"mirror\"");
        (p == "wraps" ? o.wraps : o.wrapt) = found;
    } else if (p == "filter") {
        if (v.type != Prop::Text || (v.text != "linear" && v.text != "nearest"))
            fail(fn, quoted(p) + " needs \"linear\" or \"nearest\"");
        o.nearest = v.text == "nearest";
    } else if (p == "mipmaps") {
        o.mipmaps = bool_in(v, p, fn);
    } else {
        vector_in(v, 2, p == "repeat" ? o.repeat : o.offset, p, fn);
    }
}

Prop get_texture(const Object& o, const std::string& p) {
    if (p == "file")    return text_out(o.file);
    if (p == "embedded") return number_out(o.held ? (double)o.held->bytes.size() : 0);
    if (p == "files")   { Prop r; r.type = Prop::Texts; r.texts = o.files; return r; }
    if (p == "wraps")   return text_out(kWrapNames[o.wraps]);
    if (p == "wrapt")   return text_out(kWrapNames[o.wrapt]);
    if (p == "filter")  return text_out(o.nearest ? "nearest" : "linear");
    if (p == "mipmaps") return bool_out(o.mipmaps);
    if (p == "camera") return handle_out(o.picture_camera);
    if (p == "mirror") return handle_out(o.picture_mirror);
    if (p == "scene")  return handle_out(o.picture_scene);
    if (p == "width")  return number_out(o.picture_width);
    if (p == "height") return number_out(o.picture_height);
    if (p == "live")   return bool_out(o.picture_live);

    return vector_out(p == "repeat" ? o.repeat : o.offset, 2);
}

// A property of a "lines" or "points" node that only these two kinds have,
// or that they check in their own way; false for any other.
bool set_marks(Object& o, const std::string& p, const Prop& v, const char* fn) {
    const bool lines = o.kind == Kind::Lines;
    const size_t vertices = o.positions.size() / 3;
    if (p == "positions") {
        array_in(v, p, fn);
        const size_t n = v.vector.size();
        if (n % 3 != 0) fail(fn, quoted(p) + " needs 3 numbers for each vertex, got " + std::to_string(n));
        if (n / 3 > kMostMarks)
            fail(fn, std::string("a ") + quoted(kind_name(o.kind)) + " holds at most " + std::to_string(kMostMarks) + " vertices");
        if (lines && o.line_mode == 2 && (n / 3) % 2 != 0)
            fail(fn, quoted(p) + " needs an even number of vertices with the mode \"segments\", got " + std::to_string(n / 3));
        for (double d : v.vector)
            if (!std::isfinite(d)) fail(fn, quoted(p) + " needs finite numbers");
        if (n / 3 != vertices) { o.colors.clear(); o.factors.clear(); o.strips.clear(); }
        o.positions = v.vector;
        o.revision++;
        return true;
    }
    if (p == "colors") {
        array_in(v, p, fn);
        const size_t n = v.vector.size();
        if (n != 0 && n != vertices * 3)
            fail(fn, quoted(p) + " needs 3 numbers for each of the " + std::to_string(vertices) + " vertices, got " + std::to_string(n));
        for (double d : v.vector)
            if (!(d >= 0 && d <= 255)) fail(fn, quoted(p) + " needs colours from 0 to 255");
        o.colors = v.vector;
        o.revision++;
        return true;
    }
    if (p == (lines ? "widths" : "sizes")) {
        array_in(v, p, fn);
        const size_t n = v.vector.size();
        if (n != 0 && n != vertices)
            fail(fn, quoted(p) + " needs 1 number for each of the " + std::to_string(vertices) + " vertices, got " + std::to_string(n));
        for (double d : v.vector)
            if (!(d >= 0) || !std::isfinite(d)) fail(fn, quoted(p) + " needs numbers of 0 or more");
        o.factors = v.vector;
        o.revision++;
        return true;
    }
    if (p == "blending") {
        if (v.type != Prop::Text || (v.text != "normal" && v.text != "additive"))
            fail(fn, quoted(p) + " needs \"normal\" or \"additive\"");
        o.additive = v.text == "additive";
        return true;
    }
    if (p == "depthtest") { o.depthtest = bool_in(v, p, fn); return true; }
    if (p == (lines ? "worldwidth" : "worldsize")) { o.world_units = bool_in(v, p, fn); return true; }
    if (!lines) {
        if (p == "shape") {
            if (v.type != Prop::Text || (v.text != "round" && v.text != "square"))
                fail(fn, quoted(p) + " needs \"round\" or \"square\"");
            o.square = v.text == "square";
            return true;
        }
        return false;
    }
    if (p == "mode") {
        if (v.type != Prop::Text || (v.text != "strip" && v.text != "loop" && v.text != "segments"))
            fail(fn, quoted(p) + " needs \"strip\", \"loop\" or \"segments\"");
        if (v.text == "segments" && vertices % 2 != 0)
            fail(fn, "the mode \"segments\" needs an even number of vertices, there are " + std::to_string(vertices));
        o.line_mode = v.text == "loop" ? 1 : v.text == "segments" ? 2 : 0;
        o.revision++;
        return true;
    }
    if (p == "strips") {
        array_in(v, p, fn);
        double sum = 0;
        for (double d : v.vector) {
            if (!(d >= 1) || d != std::floor(d) || d > (double)kMostMarks)
                fail(fn, quoted(p) + " needs whole numbers of at least 1");
            sum += d;
        }
        if (!v.vector.empty() && sum != (double)vertices)
            fail(fn, quoted(p) + " must add up to the " + std::to_string(vertices) + " vertices, they add up to " + plain_number(sum));
        o.strips = v.vector;
        o.revision++;
        return true;
    }
    if (p == "cap") {
        if (v.type != Prop::Text || (v.text != "round" && v.text != "butt"))
            fail(fn, quoted(p) + " needs \"round\" or \"butt\"");
        o.butt = v.text == "butt";
        return true;
    }
    if (p == "worlddash") {
        o.world_dash = bool_in(v, p, fn);
        o.revision++;
        return true;
    }
    if (p == "dashoffset") {
        const double n = number_in(v, p, fn);
        if (!std::isfinite(n)) fail(fn, quoted(p) + " needs a finite number");
        o.dashoffset = n;
        return true;
    }
    return false;
}

// The same properties on their way out; false for any other.
bool get_marks(const Object& o, const std::string& p, Prop& out) {
    const bool lines = o.kind == Kind::Lines;
    if (p == "positions") { out = vector_out(o.positions.data(), o.positions.size()); return true; }
    if (p == "colors")    { out = vector_out(o.colors.data(), o.colors.size()); return true; }
    if (p == (lines ? "widths" : "sizes")) { out = vector_out(o.factors.data(), o.factors.size()); return true; }
    if (p == "vertices")  { out = handle_out((int64_t)(o.positions.size() / 3)); return true; }
    if (p == "blending")  { out = text_out(o.additive ? "additive" : "normal"); return true; }
    if (p == "depthtest") { out = bool_out(o.depthtest); return true; }
    if (p == (lines ? "worldwidth" : "worldsize")) { out = bool_out(o.world_units); return true; }
    if (!lines) {
        if (p == "shape") { out = text_out(o.square ? "square" : "round"); return true; }
        return false;
    }
    if (p == "mode")   { out = text_out(o.line_mode == 1 ? "loop" : o.line_mode == 2 ? "segments" : "strip"); return true; }
    if (p == "strips") { out = vector_out(o.strips.data(), o.strips.size()); return true; }
    if (p == "cap")    { out = text_out(o.butt ? "butt" : "round"); return true; }
    if (p == "worlddash")  { out = bool_out(o.world_dash); return true; }
    if (p == "dashoffset") { out = number_out(o.dashoffset); return true; }
    return false;
}

namespace {

// Counts every write, and the writes that can change which node a track reaches.
uint64_t g_edits = 1, g_structure = 1;
// The nodes that have animations; one that was freed stays until the next look.
std::vector<int64_t> g_players;

// The records of "tracks" and "animations": an array of maps, one map, or an empty array.
const std::vector<Record>& records_in(const Prop& v, const std::string& p, const char* what, const char* fn) {
    static const std::vector<Record> none;
    if (v.type == Prop::Records) return v.records;
    if (v.type == Prop::Vector && v.vector.empty()) return none;
    fail(fn, quoted(p) + " needs " + what);
}

double finite_in(const Prop& v, const std::string& said, const char* fn) {
    if (v.type != Prop::Number || !std::isfinite(v.number)) fail(fn, said + " needs a finite number");
    return v.number;
}

void set_tracks(Object& o, const Prop& v, const char* fn) {
    const std::vector<Record>& records = records_in(v, "tracks", "an array of maps with \"node\", \"property\", \"times\" and \"values\"", fn);
    if (records.size() > kMostTracks)
        fail(fn, "a clip holds at most " + std::to_string(kMostTracks) + " tracks");
    std::vector<Track> tracks;
    size_t numbers = 0, bytes = 0;
    double duration = 0;
    for (size_t at = 0; at < records.size(); at++) {
        const std::string said = "track " + std::to_string(at) + ": ";
        Track t;
        bool has_property = false, degrees = false;
        const Prop* times = nullptr;
        const Prop* values = nullptr;
        for (const auto& field : records[at].fields) {
            const std::string& name = field.first;
            const Prop& value = field.second;
            if (name == "node") {
                if (value.type != Prop::Text) fail(fn, said + "\"node\" needs a path as a string");
                if (value.text.size() > kMostPathBytes)
                    fail(fn, said + "\"node\" is a path of at most " + std::to_string(kMostPathBytes) + " bytes");
                t.node = value.text;
            } else if (name == "property") {
                if (value.type != Prop::Text) fail(fn, said + "\"property\" needs a string");
                if (value.text == "position") t.property = Track::Position;
                else if (value.text == "quaternion") t.property = Track::Quaternion;
                else if (value.text == "rotation") { t.property = Track::Quaternion; degrees = true; }
                else if (value.text == "scale") t.property = Track::Scale;
                else if (value.text == "weights") t.property = Track::Weights;
                else fail(fn, said + "\"property\" is \"position\", \"quaternion\", \"rotation\", \"scale\" or \"weights\", not " + quoted(value.text));
                has_property = true;
            } else if (name == "interpolation") {
                if (value.type != Prop::Text) fail(fn, said + "\"interpolation\" needs a string");
                if (value.text == "linear") t.interpolation = Track::Linear;
                else if (value.text == "step") t.interpolation = Track::Step;
                else if (value.text == "cubicspline") t.interpolation = Track::CubicSpline;
                else fail(fn, said + "\"interpolation\" is \"linear\", \"step\" or \"cubicspline\", not " + quoted(value.text));
            } else if (name == "times" || name == "values") {
                if (value.type != Prop::Vector) fail(fn, said + quoted(name) + " needs an array of numbers");
                (name == "times" ? times : values) = &value;
            } else if (name == "targets") {
                if (value.type == Prop::Texts) t.targets = value.texts;
                else if (!(value.type == Prop::Vector && value.vector.empty()))
                    fail(fn, said + "\"targets\" needs an array of names");
            } else {
                fail(fn, said + "a track has no member " + quoted(name));
            }
        }
        if (!has_property) fail(fn, said + "a track needs a \"property\"");
        if (!times || times->vector.empty()) fail(fn, said + "a track needs \"times\" with at least one key");
        if (!values) fail(fn, said + "a track needs \"values\"");
        const bool weights = t.property == Track::Weights;
        if (!weights && !t.targets.empty()) fail(fn, said + "only a \"weights\" track has \"targets\"");
        if (weights && (t.targets.empty() || t.targets.size() > kMostMorphs))
            fail(fn, said + "a \"weights\" track needs 1 to " + std::to_string(kMostMorphs) + " names in \"targets\"");
        bytes += t.node.size();
        for (const std::string& name : t.targets) {
            if (name.empty()) fail(fn, said + "a name in \"targets\" is empty");
            if (name.size() > kMostNameBytes)
                fail(fn, said + "a name in \"targets\" has at most " + std::to_string(kMostNameBytes) + " bytes");
            bytes += name.size();
        }
        if (bytes > kMostClipBytes)
            fail(fn, "the paths and names in the tracks of a clip hold at most " + std::to_string(kMostClipBytes) + " bytes");
        if (degrees && t.interpolation == Track::CubicSpline)
            fail(fn, said + "\"rotation\" cannot be \"cubicspline\"; give a \"quaternion\"");
        const size_t keys = times->vector.size();
        const size_t given = degrees ? 3 : (t.property == Track::Quaternion ? 4 : (weights ? t.targets.size() : 3));
        const size_t each = given * (t.interpolation == Track::CubicSpline ? 3 : 1);
        numbers += keys + values->vector.size();
        if (numbers > kMostClipNumbers)
            fail(fn, "the tracks of a clip hold at most " + std::to_string(kMostClipNumbers) + " numbers");
        if (values->vector.size() != keys * each)
            fail(fn, said + "\"values\" needs " + std::to_string(each) + " numbers for each of the " + std::to_string(keys) +
                     " keys, got " + std::to_string(values->vector.size()));
        for (size_t k = 0; k < keys; k++) {
            const double time = times->vector[k];
            if (!std::isfinite(time) || time < 0) fail(fn, said + "\"times\" needs finite numbers of 0 or more");
            if (k > 0 && !(time > times->vector[k - 1])) fail(fn, said + "each of the \"times\" must be larger than the one before");
        }
        for (double d : values->vector)
            if (!std::isfinite(d)) fail(fn, said + "\"values\" needs finite numbers");
        t.times = times->vector;
        if (degrees) {
            t.values.resize(keys * 4);
            for (size_t k = 0; k < keys; k++) euler_to_quat(&values->vector[k * 3], &t.values[k * 4]);
        } else {
            t.values = values->vector;
        }
        if (t.property == Track::Quaternion && !degrees) {
            const bool curve = t.interpolation == Track::CubicSpline;
            for (size_t k = 0; k < keys; k++) {
                double* q = &t.values[curve ? (k * 3 + 1) * 4 : k * 4];
                const double len = std::sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
                if (!(len > 0) || !std::isfinite(len)) fail(fn, said + "the quaternion of key " + std::to_string(k) + " has length 0");
                if (std::fabs(len - 1.0) > 1e-15)
                    for (int i = 0; i < 4; i++) q[i] /= len;
            }
        }
        duration = std::max(duration, t.times.back());
        tracks.push_back(std::move(t));
    }
    o.tracks = std::move(tracks);
    o.clip_duration = duration;
    g_structure++;
}

Prop tracks_out(const Object& o) {
    Prop out;
    out.type = Prop::Records;
    for (const Track& t : o.tracks) {
        Record r;
        auto text = [&](const char* name, const std::string& value) {
            Prop p; p.type = Prop::Text; p.text = value;
            r.fields.emplace_back(name, std::move(p));
        };
        text("node", t.node);
        static const char* const properties[] = {"position", "quaternion", "scale", "weights"};
        text("property", properties[t.property]);
        static const char* const curves[] = {"linear", "step", "cubicspline"};
        text("interpolation", curves[t.interpolation]);
        if (t.property == Track::Weights) {
            Prop names; names.type = Prop::Texts; names.texts = t.targets;
            r.fields.emplace_back("targets", std::move(names));
        }
        r.fields.emplace_back("times", vector_out(t.times.data(), t.times.size()));
        r.fields.emplace_back("values", vector_out(t.values.data(), t.values.size()));
        out.records.push_back(std::move(r));
    }
    return out;
}

void set_animations(int64_t handle, Object& o, const Prop& v, const char* fn) {
    const std::vector<Record>& records = records_in(v, "animations", "a map with \"clip\", or an array of such maps", fn);
    if (records.size() > kMostAnimations)
        fail(fn, "a node plays at most " + std::to_string(kMostAnimations) + " animations");
    std::vector<Animation> animations;
    for (size_t at = 0; at < records.size(); at++) {
        const std::string said = "animation " + std::to_string(at) + ": ";
        Animation a;
        bool has_clip = false;
        for (const auto& field : records[at].fields) {
            const std::string& name = field.first;
            const Prop& value = field.second;
            if (name == "clip") {
                if (value.type != Prop::Number || value.number != std::floor(value.number) || std::fabs(value.number) > 9e15)
                    fail(fn, said + "\"clip\" needs the handle of a clip");
                const Object* clip = find((int64_t)value.number);
                if (!clip) fail(fn, said + "no object with handle " + plain_number(value.number));
                if (clip->kind != Kind::Clip)
                    fail(fn, said + "\"clip\" needs the handle of a clip, " + plain_number(value.number) + " is a " +
                             quoted(kind_name(clip->kind)));
                a.clip = (int64_t)value.number;
                has_clip = true;
            } else if (name == "loop") {
                if (value.type != Prop::Boolean) fail(fn, said + "\"loop\" needs TRUE or FALSE");
                a.loop = value.flag;
            } else if (name == "weight" || name == "fadein" || name == "fadeout") {
                const double d = finite_in(value, said + quoted(name), fn);
                if (d < 0) fail(fn, said + quoted(name) + " needs a number of 0 or more");
                (name == "weight" ? a.weight : name == "fadein" ? a.fadein : a.fadeout) = d;
            } else if (name == "start") {
                a.start = finite_in(value, said + quoted(name), fn);
            } else if (name == "speed") {
                a.speed = finite_in(value, said + quoted(name), fn);
            } else if (name == "offset") {
                a.offset = finite_in(value, said + quoted(name), fn);
            } else if (name == "end") {
                a.end = finite_in(value, said + quoted(name), fn);
                a.has_end = true;
            } else {
                fail(fn, said + "an animation has no member " + quoted(name));
            }
        }
        if (!has_clip) fail(fn, said + "an animation needs a \"clip\"");
        animations.push_back(a);
    }
    o.animations = std::move(animations);
    if (!o.animations.empty() && std::find(g_players.begin(), g_players.end(), handle) == g_players.end())
        g_players.push_back(handle);
    g_structure++;
}

Prop animations_out(const Object& o) {
    Prop out;
    out.type = Prop::Records;
    for (const Animation& a : o.animations) {
        Record r;
        r.fields.emplace_back("clip", handle_out(a.clip));
        r.fields.emplace_back("weight", number_out(a.weight));
        r.fields.emplace_back("start", number_out(a.start));
        r.fields.emplace_back("speed", number_out(a.speed));
        r.fields.emplace_back("offset", number_out(a.offset));
        Prop loop; loop.type = Prop::Boolean; loop.flag = a.loop;
        r.fields.emplace_back("loop", std::move(loop));
        r.fields.emplace_back("fadein", number_out(a.fadein));
        r.fields.emplace_back("fadeout", number_out(a.fadeout));
        if (a.has_end) r.fields.emplace_back("end", number_out(a.end));
        out.records.push_back(std::move(r));
    }
    return out;
}

// Takes the bones of a mesh and binds it: for each bone the matrix that
// carries the mesh into the bone as both stand now.
void set_bones(int64_t handle, Object& o, const Prop& v, const char* fn) {
    array_in(v, "bones", fn);
    if (v.vector.size() > kMostBones) fail(fn, "a mesh has at most " + std::to_string(kMostBones) + " bones");
    std::vector<int64_t> bones;
    std::vector<double> bind(v.vector.size() * 16);
    double mesh_world[16];
    world_matrix(handle, mesh_world);
    for (size_t at = 0; at < v.vector.size(); at++) {
        const double d = v.vector[at];
        if (!std::isfinite(d) || d != std::floor(d) || std::fabs(d) > 9e15) fail(fn, "\"bones\" needs the handles of nodes");
        const Object* bone = find((int64_t)d);
        if (!bone) fail(fn, "\"bones\": no object with handle " + plain_number(d));
        if (!is_node(bone->kind))
            fail(fn, "\"bones\" needs the handles of nodes, " + plain_number(d) + " is a " + quoted(kind_name(bone->kind)));
        double bone_world[16], inverse[16];
        world_matrix((int64_t)d, bone_world);
        if (!mat4_invert(inverse, bone_world))
            fail(fn, "\"bones\": the transform of the bone " + plain_number(d) + " cannot be inverted (a scale of 0)");
        mat4_multiply(&bind[at * 16], inverse, mesh_world);
        for (size_t i = 0; i < 16; i++)
            if (!std::isfinite(bind[at * 16 + i])) fail(fn, "\"bones\": the place of the bone " + plain_number(d) + " or of the mesh is not finite");
        bones.push_back((int64_t)d);
    }
    o.bones = std::move(bones);
    o.bindmatrices = std::move(bind);
}

}  // namespace

void note_edit() {
    g_edits++;
    g_structure++;
}

void set(int64_t handle, const std::string& p, const Prop& v, const char* fn) {
    Object& o = object_at(handle, fn);
    About about(handle);
    if (checked_access(o, p, fn) == Access::ReadOnly)
        fail(fn, "property " + quoted(p) + " is read only");
    g_edits++;

    if (o.kind == Kind::Clip) {
        if (p == "name") {
            if (v.type != Prop::Text) fail(fn, quoted(p) + " needs a string");
            if (v.text.size() > kMostNameBytes) fail(fn, "a name has at most " + std::to_string(kMostNameBytes) + " bytes");
            o.name = v.text;
        } else {
            set_tracks(o, v, fn);
        }
        return;
    }
    if (p == "animations")   { set_animations(handle, o, v, fn); return; }
    if (p == "bones")        { set_bones(handle, o, v, fn); return; }
    if (p == "bindmatrices") {
        array_in(v, p, fn);
        if (v.vector.size() != o.bones.size() * 16)
            fail(fn, quoted(p) + " needs 16 numbers for each of the " + std::to_string(o.bones.size()) + " bones, got " +
                     std::to_string(v.vector.size()));
        for (double d : v.vector)
            if (!std::isfinite(d)) fail(fn, quoted(p) + " needs finite numbers");
        o.bindmatrices = v.vector;
        return;
    }
    if (p == "position") { vector_in(v, 3, o.position, p, fn); return; }
    if (p == "rotation") {
        double deg[3];
        vector_in(v, 3, deg, p, fn);
        euler_to_quat(deg, o.quaternion);
        return;
    }
    if (p == "quaternion") {
        double q[4];
        vector_in(v, 4, q, p, fn);
        double len = std::sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
        if (len == 0) fail(fn, quoted(p) + " has length 0");
        if (!std::isfinite(len)) fail(fn, quoted(p) + " needs 4 finite numbers");
        // One that has length 1 already keeps its digits, so a saved tree reads back the same.
        const bool unit = std::fabs(len - 1.0) <= 1e-15;
        for (int i = 0; i < 4; i++) o.quaternion[i] = unit ? q[i] : q[i] / len;
        return;
    }
    if (p == "scale") {
        if (v.type == Prop::Number) { o.scale[0] = o.scale[1] = o.scale[2] = v.number; return; }
        if (v.type != Prop::Vector || v.vector.size() != 3)
            fail(fn, quoted(p) + " needs 3 numbers or one number");
        for (int i = 0; i < 3; i++) o.scale[i] = v.vector[i];
        return;
    }
    if (p == "lookat") {
        double target[3];
        vector_in(v, 3, target, p, fn);
        look_at(handle, o, target);
        return;
    }
    if (p == "visible") {
        if (v.type == Prop::Boolean) o.visible = v.flag;
        else if (v.type == Prop::Number) o.visible = v.number != 0;
        else fail(fn, quoted(p) + " needs TRUE or FALSE");
        return;
    }
    if (p == "name") {
        if (v.type != Prop::Text) fail(fn, quoted(p) + " needs a string");
        if (v.text.find('/') != std::string::npos) fail(fn, "a name cannot contain /");
        if (!v.text.empty() && v.text[0] == '#') fail(fn, "a name cannot start with #");
        if (v.text.size() > kMostNameBytes) fail(fn, "a name has at most " + std::to_string(kMostNameBytes) + " bytes");
        o.name = v.text;
        g_structure++;
        return;
    }
    if (p == "background") {
        if (v.type == Prop::Text) {
            if (v.text != "environment") fail(fn, quoted(p) + " needs 3 numbers or \"environment\"");
            o.background_environment = true;
            return;
        }
        if (v.type != Prop::Vector || v.vector.size() != 3) fail(fn, quoted(p) + " needs 3 numbers or \"environment\"");
        vector_in(v, 3, o.background, p, fn);
        o.background_environment = false;
        return;
    }
    if (p == "environment") { set_environment(o, p, v, fn); return; }
    if (p == "environmentrotation") {
        const double n = number_in(v, p, fn);
        if (!std::isfinite(n)) fail(fn, quoted(p) + " needs a number");
        o.environmentrotation = n;
        return;
    }
    if (p == "view") {
        if (v.type != Prop::Text) fail(fn, quoted(p) + " needs a string");
        o.view = view_from_name(v.text, fn);
        return;
    }
    if ((o.kind == Kind::Lines || o.kind == Kind::Points) && set_marks(o, p, v, fn)) return;
    if (o.kind == Kind::Sprite && set_sprite(o, p, v, fn)) return;
    if (p == "color")      { vector_in(v, 3, o.color, p, fn); return; }
    if (o.kind == Kind::Label) {
        if (p == "text") {
            if (v.type != Prop::Text) fail(fn, quoted(p) + " needs a string");
            std::vector<uint32_t> letters;
            if (!characters_of(v.text, letters)) fail(fn, quoted(p) + " is not valid UTF-8");
            if (letters.size() > kMostLabelCharacters)
                fail(fn, quoted(p) + " has more than " + std::to_string(kMostLabelCharacters) + " characters");
            o.text = v.text;
            return;
        }
        if (p == "font") {
            if (v.type != Prop::Text) fail(fn, quoted(p) + " needs the path of a font file");
            o.font = v.text;
            return;
        }
        if (p == "align") {
            if (v.type != Prop::Text || (v.text != "left" && v.text != "center" && v.text != "right"))
                fail(fn, quoted(p) + " needs \"left\", \"center\" or \"right\"");
            o.align = v.text == "center" ? 1 : v.text == "right" ? 2 : 0;
            return;
        }
        if (p == "billboard") { o.billboard = bool_in(v, p, fn); return; }
        if (p == "resolution") {
            const double n = number_in(v, p, fn);
            if (!(n >= 8 && n <= 256) || n != std::floor(n)) fail(fn, quoted(p) + " needs a whole number from 8 to 256");
            o.resolution = (int)n;
            return;
        }
    }
    if (o.kind == Kind::Emitter) {
        if (p == "map") {
            if (v.type != Prop::Text) fail(fn, quoted(p) + " of an emitter needs the path of a picture");
            o.maps[0].path = v.text;
            return;
        }
        if (p == "blending") {
            if (v.type != Prop::Text || (v.text != "normal" && v.text != "additive"))
                fail(fn, quoted(p) + " needs \"normal\" or \"additive\"");
            o.additive = v.text == "additive";
            return;
        }
        if (p == "burst" || p == "seed") {
            const double most = p == "burst" ? 200000.0 : 2147483647.0;
            const double n = number_in(v, p, fn);
            if (!(n >= 0 && n <= most) || n != std::floor(n))
                fail(fn, quoted(p) + " needs a whole number from 0 to " + plain_number(most));
            (p == "burst" ? o.burst : o.seed) = n;
            return;
        }
        if (p == "start") {
            const double n = number_in(v, p, fn);
            if (!std::isfinite(n)) fail(fn, quoted(p) + " needs a number");
            o.start = n;
            return;
        }
        if (p == "floor") {
            const double n = number_in(v, p, fn);
            if (!std::isfinite(n)) fail(fn, quoted(p) + " needs a number");
            o.floor_height = n;
            return;
        }
        if (p == "landing") { o.landing = bool_in(v, p, fn); return; }
    }
    if (slot_of(p) >= 0) { set_map(o, slot_of(p), p, v, fn); return; }
    if (o.kind == Kind::Texture) { set_texture(o, p, v, fn); return; }
    if (p == "transparent")   { o.transparent = bool_in(v, p, fn); return; }
    if (p == "blending") {
        if (v.type != Prop::Text || (v.text != "normal" && v.text != "additive" && v.text != "multiply"))
            fail(fn, quoted(p) + " needs \"normal\", \"additive\" or \"multiply\"");
        o.blend = v.text == "additive" ? 1 : v.text == "multiply" ? 2 : 0;
        return;
    }
    if (p == "side") {
        if (v.type != Prop::Text || (v.text != "front" && v.text != "back" && v.text != "both"))
            fail(fn, quoted(p) + " needs \"front\", \"back\" or \"both\"");
        o.side = v.text == "back" ? 1 : v.text == "both" ? 2 : 0;
        return;
    }
    if (p == "steps") {
        const double n = number_in(v, p, fn);
        if (!(n >= 1 && n <= 4) || n != std::floor(n)) fail(fn, quoted(p) + " needs a whole number from 1 to 4");
        o.steps = (int)n;
        return;
    }
    if (p == "shadecolor") {
        if (v.type != Prop::Vector || (v.vector.size() != 3 && !v.vector.empty()))
            fail(fn, quoted(p) + " needs 3 numbers, or an empty array for half of \"color\"");
        o.shadecolor = v.vector;
        return;
    }
    if (p == "highlightband") { o.highlightband = bool_in(v, p, fn); return; }
    if (p == "frustumculled") { o.frustumculled = bool_in(v, p, fn); return; }
    if (p == "castshadow")    { o.castshadow = bool_in(v, p, fn); return; }
    if (p == "receiveshadow") { o.receiveshadow = bool_in(v, p, fn); return; }
    if (p == "instances" || p == "instancecolors" || p == "instanceemissive") { set_instances(o, p, v, fn); return; }
    if (p == "sortfaces") { o.sortfaces = bool_in(v, p, fn); return; }
    if (p == "shadowsize") {
        const double n = number_in(v, p, fn);
        if (!(n >= 64 && n <= 4096) || n != std::floor(n)) fail(fn, quoted(p) + " needs a whole number from 64 to 4096");
        o.shadowsize = n;
        return;
    }
    if (p == "cascades") {
        const double n = number_in(v, p, fn);
        if (!(n >= 1 && n <= 4) || n != std::floor(n)) fail(fn, quoted(p) + " needs a whole number from 1 to 4");
        o.cascades = n;
        return;
    }
    if (p == "tonemap") {
        if (v.type != Prop::Text || (v.text != "" && v.text != "reinhard" && v.text != "aces"))
            fail(fn, quoted(p) + " needs \"\", \"reinhard\" or \"aces\"");
        o.tonemap = v.text == "reinhard" ? 1 : v.text == "aces" ? 2 : 0;
        return;
    }
    if (p == "antialias") {
        if (v.type != Prop::Text || (v.text != "" && v.text != "fxaa" && v.text != "msaa"))
            fail(fn, quoted(p) + " needs \"\", \"fxaa\" or \"msaa\"");
        o.antialias = v.text == "fxaa" ? 1 : v.text == "msaa" ? 2 : 0;
        return;
    }
    if (p == "samples") {
        const double n = number_in(v, p, fn);
        if (n != 2 && n != 4 && n != 8) fail(fn, quoted(p) + " needs 2, 4 or 8");
        o.samples = (int)n;
        return;
    }
    if (p == "posterize") {
        const double n = number_in(v, p, fn);
        if (!(n == 0 || (n >= 2 && n <= 256)) || n != std::floor(n))
            fail(fn, quoted(p) + " needs 0 or a whole number from 2 to 256");
        o.posterize = n;
        return;
    }
    if (p == "speedseed") {
        const double n = number_in(v, p, fn);
        if (!std::isfinite(n) || std::fabs(n) > 1e9) fail(fn, quoted(p) + " needs a number from -1000000000 to 1000000000");
        o.speedseed = n;
        return;
    }
    if (p == "speedcenter") {
        double at[2];
        vector_in(v, 2, at, p, fn);
        if (!std::isfinite(at[0]) || !std::isfinite(at[1])) fail(fn, quoted(p) + " needs 2 finite numbers");
        o.speedcenter[0] = at[0];
        o.speedcenter[1] = at[1];
        return;
    }
    if (p == "fog") {
        if (v.type != Prop::Text || (v.text != "" && v.text != "linear" && v.text != "exp2"))
            fail(fn, quoted(p) + " needs \"\", \"linear\" or \"exp2\"");
        o.fog = v.text == "linear" ? 1 : v.text == "exp2" ? 2 : 0;
        return;
    }
    if (p == "morph")   { set_morph(o, v, fn); return; }
    if (p == "morphs")  { keep_morphs(o, v, fn); return; }
    if (p == "weights") { set_weights(o, v, fn); return; }
    if (p == "surface") {
        if (v.type != Prop::Text) fail(fn, quoted(p) + " needs a string");
        if (v.text.size() > kMostSurfaceBytes) fail(fn, quoted(p) + " has at most " + std::to_string(kMostSurfaceBytes) + " characters");
        if (v.text.find('\0') != std::string::npos) fail(fn, quoted(p) + " has a character 0");
        o.surface = v.text;
        return;
    }
    if (p == "values") { set_values(o, v, fn); return; }

    if (p == "geometry")   { use(o.geometry, handle_in(v, p, is_geometry, "geometry", fn)); return; }
    if (p == "material")   { use(o.material, handle_in(v, p, is_material, "material", fn)); return; }

    if (is_geometry(o.kind)) { set_geometry(o, p, v, fn); return; }
    if (double* triple = triple_of(o, p)) { vector_in(v, 3, triple, p, fn); return; }
    Ranged ranged;
    if (ranged_of(p, ranged)) { set_ranged(o, ranged, p, v, fn); return; }

    double n = number_in(v, p, fn);
    if      (p == "fov")    o.fov = n;
    else if (p == "aspect") o.aspect = n;
    else if (p == "near")   o.near_plane = n;
    else if (p == "far")    o.far_plane = n;
    else if (p == "left")   o.left = n;
    else if (p == "right")  o.right = n;
    else if (p == "bottom") o.bottom = n;
    else if (p == "top")    o.top = n;
    else if (p == "normalscale") o.normalscale = n;
    else if (p == "fognear") o.fognear = n;
    else if (p == "fogfar")  o.fogfar = n;
}

Prop get(int64_t handle, const std::string& p, const char* fn) {
    Object& o = object_at(handle, fn);
    About about(handle);
    if (checked_access(o, p, fn) == Access::WriteOnly)
        fail(fn, "property " + quoted(p) + " is write only");

    if (p == "kind") { Prop r; r.type = Prop::Text; r.text = kind_name(o.kind); return r; }
    if (o.kind == Kind::Clip) {
        if (p == "name") return text_out(o.name);
        if (p == "duration") return number_out(o.clip_duration);
        return tracks_out(o);
    }
    if (p == "animations") return animations_out(o);
    if (p == "bones") { Prop r; r.type = Prop::Handles; r.handles = o.bones; return r; }
    if (p == "bindmatrices") return vector_out(o.bindmatrices.data(), o.bindmatrices.size());
    if (p == "position")   return vector_out(o.position, 3);
    if (p == "quaternion") return vector_out(o.quaternion, 4);
    if (p == "scale")      return vector_out(o.scale, 3);
    if (p == "rotation") {
        double deg[3];
        quat_to_euler(o.quaternion, deg);
        return vector_out(deg, 3);
    }
    if (p == "visible") { Prop r; r.type = Prop::Boolean; r.flag = o.visible; return r; }
    if (p == "name")    { Prop r; r.type = Prop::Text; r.text = o.name; return r; }
    if (p == "parent")  return handle_out(o.parent);
    if (p == "children") { Prop r; r.type = Prop::Handles; r.handles = o.children; return r; }
    if (p == "matrix")      { double m[16]; local_matrix(o, m); return vector_out(m, 16); }
    if (p == "worldmatrix") { double m[16]; world_matrix(handle, m); return vector_out(m, 16); }
    if (p == "projection")  { double m[16]; projection_matrix(o, m, fn); return vector_out(m, 16); }
    if (p == "background") return o.background_environment ? text_out("environment") : vector_out(o.background, 3);
    if (p == "environment")
        return o.environment.texture != 0 ? handle_out(o.environment.texture) : text_out(o.environment.path);
    if (p == "environmentintensity") return number_out(o.environmentintensity);
    if (p == "environmentrotation") return number_out(o.environmentrotation);
    if (p == "view") { Prop r; r.type = Prop::Text; r.text = view_name(o.view); return r; }
    if (o.kind == Kind::Lines || o.kind == Kind::Points) {
        Prop marks;
        if (get_marks(o, p, marks)) return marks;
    }
    if (o.kind == Kind::Sprite) {
        if (p == "anchor") return vector_out(o.anchor, 2);
        if (p == "blending") return text_out(o.additive ? "additive" : "normal");
        if (p == "depthtest") return bool_out(o.depthtest);
        if (p == "worldsize") return bool_out(o.world_units);
    }
    if (p == "color")      return vector_out(o.color, 3);
    if (o.kind == Kind::Label) {
        if (p == "text") return text_out(o.text);
        if (p == "font") return text_out(o.font);
        if (p == "align") return text_out(o.align == 1 ? "center" : o.align == 2 ? "right" : "left");
        if (p == "billboard") return bool_out(o.billboard);
        if (p == "resolution") return handle_out(o.resolution);
    }
    if (slot_of(p) >= 0) {
        const MapSlot& m = o.maps[slot_of(p)];
        return m.texture != 0 ? handle_out(m.texture) : text_out(m.path);
    }
    if (o.kind == Kind::Texture) return get_texture(o, p);
    if (p == "transparent")   return bool_out(o.transparent);
    if (p == "side") return text_out(o.side == 1 ? "back" : o.side == 2 ? "both" : "front");
    if (p == "steps") return number_out(o.steps);
    if (p == "shadecolor") return vector_out(o.shadecolor.data(), o.shadecolor.size());
    if (p == "highlightband") return bool_out(o.highlightband);
    if (p == "frustumculled") return bool_out(o.frustumculled);
    if (p == "castshadow")    return bool_out(o.castshadow);
    if (p == "receiveshadow") return bool_out(o.receiveshadow);
    if (p == "instances")      return vector_out(o.instances.data(), o.instances.size());
    if (p == "instancecolors") return vector_out(o.instancecolors.data(), o.instancecolors.size());
    if (p == "instanceemissive") return vector_out(o.instanceemissive.data(), o.instanceemissive.size());
    if (p == "sortfaces") return bool_out(o.sortfaces);
    if (p == "shadowsize")    return number_out(o.shadowsize);
    if (p == "cascades")      return number_out(o.cascades);
    if (p == "blending" && o.kind != Kind::Emitter)
        return text_out(o.blend == 1 ? "additive" : o.blend == 2 ? "multiply" : "normal");
    if (p == "blending") return text_out(o.additive ? "additive" : "normal");
    if (p == "burst") return number_out(o.burst);
    if (p == "seed")  return number_out(o.seed);
    if (p == "start") return number_out(o.start);
    if (p == "floor") return number_out(o.floor_height);
    if (p == "landing") return bool_out(o.landing);
    if (p == "tonemap") return text_out(o.tonemap == 1 ? "reinhard" : o.tonemap == 2 ? "aces" : "");
    if (p == "antialias") return text_out(o.antialias == 1 ? "fxaa" : o.antialias == 2 ? "msaa" : "");
    if (p == "samples") return number_out(o.samples);
    if (p == "posterize") return number_out(o.posterize);
    if (p == "speedseed") return number_out(o.speedseed);
    if (p == "speedcenter") return vector_out(o.speedcenter, 2);
    if (p == "fog") return text_out(o.fog == 1 ? "linear" : o.fog == 2 ? "exp2" : "");
    if (p == "normalscale") return number_out(o.normalscale);
    if (p == "fognear") return number_out(o.fognear);
    if (p == "fogfar")  return number_out(o.fogfar);
    if (p == "path") { Prop r; r.type = Prop::Text; r.text = path_of(handle); return r; }
    if (p == "morph")   { Prop r; r.type = Prop::Morphs; r.morphs = o.morphs; return r; }
    if (p == "morphs") {
        Prop r;
        r.type = Prop::Texts;
        for (const Morph& m : o.morphs) r.texts.push_back(m.name);
        return r;
    }
    if (p == "weights") { Prop r; r.type = Prop::Weights; r.weights = o.weights; return r; }
    if (p == "surface") return text_out(o.surface);
    if (p == "values") return values_out(o);
    if (is_geometry(o.kind)) return get_geometry(o, p);
    if (double* triple = triple_of(o, p)) return vector_out(triple, 3);
    Ranged ranged;
    if (ranged_of(p, ranged)) return number_out(o.*ranged.field);
    if (p == "geometry")   return handle_out(o.geometry);
    if (p == "material")   return handle_out(o.material);
    if (p == "fov")    return number_out(o.fov);
    if (p == "aspect") return number_out(o.aspect);
    if (p == "near")   return number_out(o.near_plane);
    if (p == "far")    return number_out(o.far_plane);
    if (p == "left")   return number_out(o.left);
    if (p == "right")  return number_out(o.right);
    if (p == "bottom") return number_out(o.bottom);
    return number_out(o.top);
}

void add(int64_t parent, int64_t child, const char* fn) {
    Object& p = object_at(parent, fn);
    Object& c = object_at(child, fn);
    if (!is_node(p.kind))
        fail(fn, "the parent must be a node, " + std::to_string(parent) + " is a " + quoted(kind_name(p.kind)));
    if (!is_node(c.kind))
        fail(fn, "the child must be a node, " + std::to_string(child) + " is a " + quoted(kind_name(c.kind)));
    if (c.kind == Kind::Scene) fail(fn, "a \"scene\" cannot be a child");
    for (int64_t up = parent; up != 0; up = find(up)->parent)
        if (up == child)
            fail(fn, "a node cannot be added to itself or to one of its descendants");
    detach(child, c);
    c.parent = parent;
    p.children.push_back(child);
    note_edit();
}

void remove(int64_t parent, int64_t child, const char* fn) {
    object_at(parent, fn);
    Object& c = object_at(child, fn);
    if (c.parent != parent)
        fail(fn, std::to_string(child) + " is not a child of " + std::to_string(parent));
    detach(child, c);
    note_edit();
}

void free_object(int64_t handle, const char* fn) {
    Object& o = object_at(handle, fn);
    if (is_node(o.kind)) {
        detach(handle, o);
        for (int64_t kid : o.children)
            if (Object* k = find(kid)) k->parent = 0;
        use(o.geometry, 0);
        use(o.material, 0);
    } else if (o.users > 0) {
        for (size_t i = 0; i < g_objects.size(); i++) {
            Object* user = g_objects[i].get();
            if (!user) continue;
            if (o.kind == Kind::Texture) {
                for (const MapSlot& m : user->maps)
                    if (m.texture == handle)
                        fail(fn, "texture " + std::to_string(handle) + " is still used by " +
                                 (user->kind == Kind::Sprite ? "sprite " : "material ") + std::to_string(i + 1));
                if (user->environment.texture == handle)
                    fail(fn, "texture " + std::to_string(handle) + " is still used by scene " + std::to_string(i + 1));
                continue;
            }
            if (user && user->kind == Kind::Mesh && (user->geometry == handle || user->material == handle))
                fail(fn, std::string(is_geometry(o.kind) ? "geometry " : "material ") +
                         std::to_string(handle) + " is still used by mesh " + std::to_string(i + 1));
        }
    }
    for (MapSlot& m : o.maps) use(m.texture, 0);
    use(o.environment.texture, 0);
    g_shape_vertices -= shape_vertices(o);
    g_objects[(size_t)handle - 1].reset();
    note_edit();
}

int64_t clone_tree(int64_t root, bool own_materials, const char* fn) {
    const Object& top = object_at(root, fn);
    if (!is_node(top.kind))
        fail(fn, "the argument must be a node, " + std::to_string(root) + " is a \"" + kind_name(top.kind) + "\"");
    struct Pair { int64_t source, parent; };
    std::vector<Pair> todo{{root, 0}};
    int64_t result = 0;
    std::vector<std::pair<int64_t, int64_t>> copies;  // source and copy
    std::unordered_map<int64_t, int64_t> paints;      // material and its copy
    for (size_t i = 0; i < todo.size(); i++) {
        const Pair now = todo[i];
        const Object* source = find(now.source);
        if (!source) continue;
        auto copy = std::make_unique<Object>(*source);
        copy->parent = now.parent;
        copy->children.clear();
        copy->users = 0;
        copy->reached = false;
        copy->posed_position = copy->posed_quaternion = copy->posed_scale = copy->posed_weights = false;
        copy->pose_weights.clear();
        copy->skinned.reset();
        copy->skinned_base.reset();
        copy->pick_boxes.reset();
        if (own_materials && find(copy->material)) {
            int64_t& own = paints[copy->material];
            if (own == 0) {
                auto paint = std::make_unique<Object>(*find(copy->material));
                paint->users = 0;
                for (const MapSlot& m : paint->maps)
                    if (Object* shared = find(m.texture)) shared->users++;
                g_objects.push_back(std::move(paint));
                own = (int64_t)g_objects.size();
            }
            copy->material = own;
        }
        if (Object* shared = find(copy->geometry)) shared->users++;
        if (Object* shared = find(copy->material)) shared->users++;
        if (Object* shared = find(copy->environment.texture)) shared->users++;
        for (const MapSlot& m : copy->maps)
            if (Object* shared = find(m.texture)) shared->users++;
        const std::vector<int64_t> kids = source->children;
        g_objects.push_back(std::move(copy));
        const int64_t made = (int64_t)g_objects.size();
        if (now.parent != 0) find(now.parent)->children.push_back(made);
        else result = made;
        copies.emplace_back(now.source, made);
        if (!find(made)->animations.empty()) g_players.push_back(made);
        for (int64_t kid : kids) todo.push_back({kid, made});
    }
    // A bone inside the copied tree is replaced by its copy.
    std::sort(copies.begin(), copies.end());
    for (const auto& pair : copies) {
        Object* copy = find(pair.second);
        for (int64_t& bone : copy->bones) {
            auto found = std::lower_bound(copies.begin(), copies.end(), std::make_pair(bone, (int64_t)0));
            if (found != copies.end() && found->first == bone) bone = found->second;
        }
    }
    note_edit();
    return result;
}

void instance_matrix(const double* nine, double m[16]) {
    double q[4], r[3][3];
    euler_to_quat(nine + 3, q);
    quat_to_rows(q, r);
    for (int col = 0; col < 3; col++) {
        for (int row = 0; row < 3; row++) m[col*4 + row] = r[row][col] * nine[6 + col];
        m[col*4 + 3] = 0;
    }
    m[12] = nine[0]; m[13] = nine[1]; m[14] = nine[2]; m[15] = 1;
}

bool instance_box(const Object& mesh, int64_t geometry_handle, const Object& geometry, double lo[3], double hi[3],
                  int64_t mesh_handle) {
    const Shape& shape = shape_of(geometry);
    if (!shape.has_bounds || mesh.instances.empty()) return false;
    double base_lo[3], base_hi[3];
    // The box around a skin moves with the bones, so it is not kept.
    const bool skinned = mesh_handle != 0 && skin_bounds(mesh_handle, mesh, geometry, base_lo, base_hi);
    const uint64_t stamp = weights_stamp(mesh);
    if (skinned || mesh.box_instances != mesh.places_revision || mesh.box_geometry != geometry_handle ||
        mesh.box_shape != geometry.revision || mesh.box_weights != stamp) {
        double centre[3], half[3];
        if (!skinned && !mixed_bounds(mesh, geometry, base_lo, base_hi))
            for (int axis = 0; axis < 3; axis++) { base_lo[axis] = shape.lo[axis]; base_hi[axis] = shape.hi[axis]; }
        for (int axis = 0; axis < 3; axis++) {
            centre[axis] = (base_lo[axis] + base_hi[axis]) * 0.5;
            half[axis] = (base_hi[axis] - base_lo[axis]) * 0.5;
        }
        mesh.box_weights = stamp;
        for (size_t i = 0; i + 9 <= mesh.instances.size(); i += 9) {
            double m[16];
            instance_matrix(&mesh.instances[i], m);
            for (int row = 0; row < 3; row++) {
                const double at = m[row] * centre[0] + m[4 + row] * centre[1] + m[8 + row] * centre[2] + m[12 + row];
                const double reach = std::fabs(m[row]) * half[0] + std::fabs(m[4 + row]) * half[1] + std::fabs(m[8 + row]) * half[2];
                mesh.box[row] = i == 0 ? at - reach : std::min(mesh.box[row], at - reach);
                mesh.box[3 + row] = i == 0 ? at + reach : std::max(mesh.box[3 + row], at + reach);
            }
        }
        mesh.box_instances = skinned ? ~(uint64_t)0 : mesh.places_revision;
        mesh.box_geometry = geometry_handle;
        mesh.box_shape = geometry.revision;
    }
    for (int axis = 0; axis < 3; axis++) { lo[axis] = mesh.box[axis]; hi[axis] = mesh.box[3 + axis]; }
    return true;
}

namespace {

std::atomic<bool> g_clock_set{false};
std::atomic<int> g_clock_holds{0};
std::atomic<double> g_clock_held{0};
std::atomic<double> g_clock_value{0};

// A track of a playing clip and the node it reaches.
struct Reach {
    int64_t player;
    size_t animation;
    int64_t clip;
    size_t track;
    int64_t target;
};
std::vector<Reach> g_reaches;
std::vector<int64_t> g_reached;  // the nodes that carry `reached`
uint64_t g_reach_structure = 0, g_pose_edits = 0, g_pose_serial = 0;
double g_pose_time = 0;
bool g_pose_made = false;
// Under a clock that runs with the real one: the time of the clock up to which the last pose is kept.
double g_pose_kept_until = 0;
// The animations that found no room among the played tracks, and the node of the first.
size_t g_left_out = 0;
int64_t g_left_out_first = 0;

// For a parent the first child of each name, made when a path first asks for
// it; the names are those of the children and live as long as they do.
using NameIndex = std::unordered_map<int64_t, std::unordered_map<std::string_view, int64_t>>;
// A parent with fewer children is searched child by child.
const size_t kIndexedChildren = 16;

// The first child of a node that has a name, or 0.
int64_t child_named(int64_t at, const Object& here, std::string_view part, NameIndex* index) {
    if (!index || here.children.size() < kIndexedChildren) {
        for (int64_t kid : here.children) {
            const Object* child = find(kid);
            if (child && child->name == part) return kid;
        }
        return 0;
    }
    auto held = index->find(at);
    if (held == index->end()) {
        held = index->emplace(at, std::unordered_map<std::string_view, int64_t>()).first;
        held->second.reserve(here.children.size());
        for (int64_t kid : here.children)
            if (const Object* child = find(kid)) held->second.emplace(std::string_view(child->name), kid);
    }
    const auto found = held->second.find(part);
    return found == held->second.end() ? 0 : found->second;
}

// The node a path names below a node, or 0. With `index` the children of a
// parent with many are found through it.
int64_t walk_path(int64_t node, const std::string& path, NameIndex* index) {
    const std::string_view all(path);
    int64_t at = node;
    size_t from = 0;
    while (from < all.size()) {
        size_t slash = all.find('/', from);
        if (slash == std::string_view::npos) slash = all.size();
        const std::string_view part = all.substr(from, slash - from);
        from = slash + 1;
        const Object* here = find(at);
        int64_t next = 0;
        if (part.empty() || !here) return 0;
        if (part[0] == '#') {
            int64_t wanted = 0;
            bool digits = part.size() > 1 && part.size() <= 17;
            for (size_t i = 1; digits && i < part.size(); i++) {
                if (part[i] < '0' || part[i] > '9') digits = false;
                else wanted = wanted * 10 + (part[i] - '0');
            }
            const Object* named = digits ? find(wanted) : nullptr;
            if (named && named->parent == at) next = wanted;
        } else {
            next = child_named(at, *here, part, index);
        }
        if (next == 0) return 0;
        at = next;
    }
    return path.empty() || path.back() != '/' ? at : 0;
}

// Finds anew which node each track of each playing clip reaches. The tracks
// of an animation count whether they reach a node or not; the animation that
// would bring them above kMostPlayedTracks and all after it do not play.
void find_reaches() {
    for (int64_t h : g_reached)
        if (const Object* o = find(h)) {
            o->reached = false;
            o->posed_position = o->posed_quaternion = o->posed_scale = o->posed_weights = false;
            o->pose_weights.clear();
        }
    g_reached.clear();
    g_reaches.clear();
    g_left_out = 0;
    g_left_out_first = 0;
    size_t counted = 0;
    std::vector<int64_t> alive;
    NameIndex index;
    for (int64_t player : g_players) {
        const Object* p = find(player);
        if (!p || !is_node(p->kind) || p->animations.empty()) continue;
        alive.push_back(player);
        for (size_t a = 0; a < p->animations.size(); a++) {
            const Object* clip = find(p->animations[a].clip);
            if (!clip || clip->kind != Kind::Clip || clip->tracks.empty()) continue;
            if (g_left_out > 0 || clip->tracks.size() > kMostPlayedTracks - counted) {
                if (g_left_out++ == 0) g_left_out_first = player;
                continue;
            }
            counted += clip->tracks.size();
            for (size_t t = 0; t < clip->tracks.size(); t++) {
                const Track& track = clip->tracks[t];
                const int64_t target = track.node.empty() ? player : walk_path(player, track.node, &index);
                const Object* node = find(target);
                if (!node || (track.property == Track::Weights && node->kind != Kind::Mesh)) continue;
                g_reaches.push_back({player, a, p->animations[a].clip, t, target});
                if (!node->reached) {
                    node->reached = true;
                    g_reached.push_back(target);
                }
            }
        }
    }
    g_players = std::move(alive);
    g_reach_structure = g_structure;
    g_pose_made = false;
}

// The share an animation has at a time of the clock, and the place in its clip.
double share_at(const Animation& a, double duration, double now, double& place) {
    double u = a.offset + (now - a.start) * a.speed;
    if (!std::isfinite(u)) u = 0;
    if (a.loop) u = duration > 0 ? u - std::floor(u / duration) * duration : 0;
    else u = std::min(std::max(u, 0.0), duration);
    place = u;
    double share = a.weight;
    if (a.fadein > 0) share *= std::min(std::max((now - a.start) / a.fadein, 0.0), 1.0);
    if (a.has_end) {
        if (now >= a.end) share = 0;
        else if (a.fadeout > 0) share *= std::min((a.end - now) / a.fadeout, 1.0);
    }
    return share;
}

void slerp(const double a[4], const double b[4], double f, double out[4]) {
    double dot = a[0]*b[0] + a[1]*b[1] + a[2]*b[2] + a[3]*b[3];
    const double side = dot < 0 ? -1.0 : 1.0;
    dot = std::fabs(dot);
    double wa = 1.0 - f, wb = f;
    if (dot < 0.9995) {
        const double angle = std::acos(std::min(dot, 1.0));
        const double sine = std::sin(angle);
        wa = std::sin((1.0 - f) * angle) / sine;
        wb = std::sin(f * angle) / sine;
    }
    double len = 0;
    for (int i = 0; i < 4; i++) {
        out[i] = wa * a[i] + wb * side * b[i];
        len += out[i] * out[i];
    }
    len = std::sqrt(len);
    if (len > 0)
        for (int i = 0; i < 4; i++) out[i] /= len;
}

// The value of a track at a place in its clip.
void sample(const Track& t, double u, std::vector<double>& out) {
    const size_t keys = t.times.size();
    const size_t width = t.property == Track::Quaternion ? 4 : (t.property == Track::Weights ? t.targets.size() : 3);
    const bool curve = t.interpolation == Track::CubicSpline;
    auto value = [&](size_t key) { return &t.values[(curve ? key * 3 + 1 : key) * width]; };
    out.resize(width);
    size_t next = (size_t)(std::upper_bound(t.times.begin(), t.times.end(), u) - t.times.begin());
    if (next == 0 || next == keys || t.interpolation == Track::Step) {
        const double* v = value(next == 0 ? 0 : next - 1);
        for (size_t i = 0; i < width; i++) out[i] = v[i];
        return;
    }
    const size_t from = next - 1;
    const double span = t.times[next] - t.times[from];
    const double f = span > 0 ? (u - t.times[from]) / span : 0;
    const double* a = value(from);
    const double* b = value(next);
    if (!curve) {
        if (t.property == Track::Quaternion) { slerp(a, b, f, out.data()); return; }
        for (size_t i = 0; i < width; i++) out[i] = a[i] + (b[i] - a[i]) * f;
        return;
    }
    const double* leaving = &t.values[(from * 3 + 2) * width];
    const double* coming = &t.values[(next * 3) * width];
    const double f2 = f * f, f3 = f2 * f;
    for (size_t i = 0; i < width; i++)
        out[i] = (2 * f3 - 3 * f2 + 1) * a[i] + (f3 - 2 * f2 + f) * span * leaving[i] +
                 (-2 * f3 + 3 * f2) * b[i] + (f3 - f2) * span * coming[i];
    if (t.property == Track::Quaternion) {
        const double len = std::sqrt(out[0]*out[0] + out[1]*out[1] + out[2]*out[2] + out[3]*out[3]);
        for (size_t i = 0; i < 4; i++) out[i] = len > 0 && std::isfinite(len) ? out[i] / len : a[i];
    }
}

// What the tracks that reach one node add up to.
struct Mixed {
    double share[3] = {0, 0, 0};  // position, quaternion, scale
    double position[3] = {0, 0, 0}, quaternion[4] = {0, 0, 0, 0}, scale[3] = {0, 0, 0};
    double side[4] = {0, 0, 0, 1};  // the first quaternion, which the others are turned towards
    // The weights of a mesh that tracks reach: those the mesh has, in their
    // order, then those the tracks name beyond them, kMostWeights in all.
    struct Weights {
        std::unordered_map<std::string, size_t> place;
        // for each weight, in the order of their places: its name in `place`,
        // the share and the sum of the tracks, and the value the mesh has
        std::vector<const std::string*> names;
        std::vector<double> share, sum, written;
    };
    std::unique_ptr<Weights> weights;
};

// The weights of a mix for a mesh, begun with the weights the mesh has.
Mixed::Weights& weights_of(Mixed& m, const Object& mesh) {
    if (m.weights) return *m.weights;
    m.weights = std::make_unique<Mixed::Weights>();
    Mixed::Weights& w = *m.weights;
    for (const auto& own : mesh.weights) {
        const auto found = w.place.find(own.first);
        if (found != w.place.end()) { w.written[found->second] = own.second; continue; }
        if (w.names.size() >= kMostWeights) continue;
        w.names.push_back(&w.place.emplace(own.first, w.names.size()).first->first);
        w.written.push_back(own.second);
    }
    w.share.assign(w.names.size(), 0.0);
    w.sum.assign(w.names.size(), 0.0);
    return w;
}

// Works out the pose of every reached node at the time of the clock. It is
// kept until the clock or a property changes; under a clock that runs with
// the real one and is not held, for as long as working it out took.
void look_at_clock() {
    if (g_players.empty() && g_reached.empty()) {
        g_reach_structure = g_structure;
        g_left_out = 0;
        return;
    }
    if (g_reach_structure != g_structure) find_reaches();
    const double now = clock_now();
    if (g_pose_made && g_pose_edits == g_edits) {
        if (g_pose_time == now) return;
        const bool runs = g_clock_holds == 0 && !g_clock_set;
        if (runs && now > g_pose_time && now < g_pose_kept_until) return;
    }
    const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
    g_pose_made = true;
    g_pose_time = now;
    g_pose_edits = g_edits;
    g_pose_serial++;

    static std::vector<Mixed> mixes;
    mixes.clear();
    mixes.resize(g_reached.size());
    std::vector<std::pair<int64_t, size_t>> place_of;
    place_of.reserve(g_reached.size());
    for (size_t i = 0; i < g_reached.size(); i++) place_of.emplace_back(g_reached[i], i);
    std::sort(place_of.begin(), place_of.end());

    std::vector<double> v;
    for (const Reach& r : g_reaches) {
        const Object* player = find(r.player);
        const Object* clip = find(r.clip);
        if (!player || !clip || r.animation >= player->animations.size() || r.track >= clip->tracks.size()) continue;
        double u = 0;
        const double share = share_at(player->animations[r.animation], clip->clip_duration, now, u);
        if (!(share > 0)) continue;
        auto found = std::lower_bound(place_of.begin(), place_of.end(), std::make_pair(r.target, (size_t)0));
        if (found == place_of.end() || found->first != r.target) continue;
        Mixed& m = mixes[found->second];
        const Track& t = clip->tracks[r.track];
        sample(t, u, v);
        if (t.property == Track::Position || t.property == Track::Scale) {
            const bool moves = t.property == Track::Position;
            double* sum = moves ? m.position : m.scale;
            for (int i = 0; i < 3; i++) sum[i] += share * v[i];
            m.share[moves ? 0 : 2] += share;
        } else if (t.property == Track::Quaternion) {
            if (m.share[1] == 0)
                for (int i = 0; i < 4; i++) m.side[i] = v[i];
            const double dot = m.side[0]*v[0] + m.side[1]*v[1] + m.side[2]*v[2] + m.side[3]*v[3];
            for (int i = 0; i < 4; i++) m.quaternion[i] += (dot < 0 ? -share : share) * v[i];
            m.share[1] += share;
        } else {
            const Object* mesh = find(r.target);
            if (!mesh) continue;
            Mixed::Weights& w = weights_of(m, *mesh);
            for (size_t i = 0; i < t.targets.size(); i++) {
                auto at = w.place.find(t.targets[i]);
                if (at == w.place.end()) {
                    if (w.names.size() >= kMostWeights) continue;
                    at = w.place.emplace(t.targets[i], w.names.size()).first;
                    w.names.push_back(&at->first);
                    w.share.push_back(0.0);
                    w.sum.push_back(0.0);
                    w.written.push_back(0.0);
                }
                w.share[at->second] += share;
                w.sum[at->second] += share * v[i];
            }
        }
    }

    for (size_t i = 0; i < g_reached.size(); i++) {
        const Object* o = find(g_reached[i]);
        if (!o) continue;
        const Mixed& m = mixes[i];
        o->posed_position = m.share[0] > 0;
        o->posed_quaternion = m.share[1] > 0;
        o->posed_scale = m.share[2] > 0;
        o->posed_weights = m.weights != nullptr;
        for (int i3 = 0; i3 < 3; i3++) {
            const double rest_p = std::max(1.0 - m.share[0], 0.0), rest_s = std::max(1.0 - m.share[2], 0.0);
            o->pose_position[i3] = (m.position[i3] + rest_p * o->position[i3]) / std::max(m.share[0], 1.0);
            o->pose_scale[i3] = (m.scale[i3] + rest_s * o->scale[i3]) / std::max(m.share[2], 1.0);
            // A mix that is not finite leaves the node where it was written.
            if (!std::isfinite(o->pose_position[i3])) o->posed_position = false;
            if (!std::isfinite(o->pose_scale[i3])) o->posed_scale = false;
        }
        if (o->posed_quaternion) {
            const double rest = std::max(1.0 - m.share[1], 0.0);
            const double* own = o->quaternion;
            const double dot = m.side[0]*own[0] + m.side[1]*own[1] + m.side[2]*own[2] + m.side[3]*own[3];
            double q[4], len = 0;
            for (int k = 0; k < 4; k++) {
                q[k] = m.quaternion[k] + (dot < 0 ? -rest : rest) * own[k];
                len += q[k] * q[k];
            }
            len = std::sqrt(len);
            for (int k = 0; k < 4; k++) o->pose_quaternion[k] = len > 1e-12 && std::isfinite(len) ? q[k] / len : m.side[k];
        }
        o->pose_weights.clear();
        if (o->posed_weights) {
            const Mixed::Weights& w = *m.weights;
            o->pose_weights.reserve(w.names.size());
            for (size_t at = 0; at < w.names.size(); at++) {
                const double written = w.written[at];
                const double rest = std::max(1.0 - w.share[at], 0.0);
                const double mixed = w.share[at] > 0 ? (w.sum[at] + rest * written) / std::max(w.share[at], 1.0) : written;
                // A mix that is not finite leaves the weight as it was written.
                o->pose_weights.emplace_back(*w.names[at], std::isfinite(mixed) ? mixed : written);
            }
        }
    }
    mixes.clear();
    const double cost = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    g_pose_kept_until = now + 2 * cost;
}

// Brings the pose of a node up to the clock when a track may reach it.
inline void pose_of(const Object& o) {
    if (o.reached || g_reach_structure != g_structure) look_at_clock();
}

}  // namespace

void local_matrix(const Object& o, double m[16]) {
    pose_of(o);
    const double* position = o.posed_position ? o.pose_position : o.position;
    const double* scale = o.posed_scale ? o.pose_scale : o.scale;
    double r[3][3];
    quat_to_rows(o.posed_quaternion ? o.pose_quaternion : o.quaternion, r);
    for (int col = 0; col < 3; col++) {
        for (int row = 0; row < 3; row++) m[col*4 + row] = r[row][col] * scale[col];
        m[col*4 + 3] = 0;
    }
    m[12] = position[0]; m[13] = position[1]; m[14] = position[2]; m[15] = 1;
}

const std::vector<std::pair<std::string, double>>& shown_weights(const Object& mesh) {
    pose_of(mesh);
    return mesh.posed_weights ? mesh.pose_weights : mesh.weights;
}

uint64_t weights_stamp(const Object& mesh) {
    pose_of(mesh);
    return mesh.posed_weights ? mesh.weights_revision ^ (g_pose_serial << 24) ^ (uint64_t)1 << 63 : mesh.weights_revision;
}

size_t animations_left_out(int64_t& first) {
    if (g_reach_structure != g_structure) look_at_clock();
    first = g_left_out_first;
    return g_left_out;
}

void world_matrix(int64_t handle, double out[16]) {
    std::vector<const Object*> chain;
    for (int64_t h = handle; h != 0;) {
        const Object* o = find(h);
        if (!o) break;
        chain.push_back(o);
        h = o->parent;
    }
    for (int i = 0; i < 16; i++) out[i] = (i % 5 == 0) ? 1 : 0;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        double local[16];
        local_matrix(**it, local);
        mat4_multiply(out, out, local);
    }
}

void projection_matrix(const Object& cam, double m[16], const char* fn, double aspect_for_zero) {
    for (int i = 0; i < 16; i++) m[i] = 0;
    double zn = cam.near_plane, zf = cam.far_plane;
    if (cam.kind == Kind::Perspective) {
        double aspect = cam.aspect;
        if (aspect == 0) aspect = aspect_for_zero;
        if (aspect == 0 && viewport_aspect) aspect = viewport_aspect();
        if (aspect == 0)
            fail(fn, "the camera's \"aspect\" is 0 and there is no GL window to take it from");
        double f = 1.0 / std::tan(cam.fov * kDegToRad * 0.5);
        m[0]  = f / aspect;
        m[5]  = f;
        m[10] = (zf + zn) / (zn - zf);
        m[11] = -1.0;
        m[14] = (2.0 * zf * zn) / (zn - zf);
    } else {
        double w = cam.right - cam.left, h = cam.top - cam.bottom, d = zf - zn;
        m[0]  = 2.0 / w;
        m[5]  = 2.0 / h;
        m[10] = -2.0 / d;
        m[12] = -(cam.right + cam.left) / w;
        m[13] = -(cam.top + cam.bottom) / h;
        m[14] = -(zf + zn) / d;
        m[15] = 1.0;
    }
}

void camera_matrices(const Object& camera, int64_t camera_handle, double aspect_for_zero,
                     double projection[16], double view[16], const char* fn) {
    projection_matrix(camera, projection, fn, aspect_for_zero);
    double camera_world[16];
    world_matrix(camera_handle, camera_world);
    for (int i = 0; i < 16; i++)
        if (!std::isfinite(projection[i]) || !std::isfinite(camera_world[i]))
            fail(fn, "the camera's place or projection is not finite");
    if (!mat4_invert(view, camera_world)) fail(fn, "the camera's transform cannot be inverted (a scale of 0)");
}

void mat4_multiply(double out[16], const double a[16], const double b[16]) {
    double tmp[16];
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += a[k*4 + r] * b[c*4 + k];
            tmp[c*4 + r] = s;
        }
    for (int i = 0; i < 16; i++) out[i] = tmp[i];
}

bool mat4_invert(double out[16], const double m[16]) {
    double inv[16];
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    double det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (det == 0) return false;
    for (int i = 0; i < 16; i++) out[i] = inv[i] / det;
    return true;
}

const char* view_name(View v) {
    switch (v) {
        case View::Materials: return "";
        case View::Normals:   return "normals";
        case View::Uv:        return "uv";
        case View::Wireframe: return "wireframe";
        case View::Overdraw:  return "overdraw";
    }
    return "";
}

View view_from_name(const std::string& name, const char* fn) {
    static const View views[] = {View::Materials, View::Normals, View::Uv, View::Wireframe, View::Overdraw};
    for (View v : views)
        if (name == view_name(v)) return v;
    fail(fn, "unknown view " + quoted(name));
}

bool marks_bounds(const Object& node, double lo[3], double hi[3], double& factor) {
    if (node.positions.size() < 3) return false;
    if (node.marks_measured != node.revision) {
        for (int axis = 0; axis < 3; axis++) {
            double least = node.positions[axis], most = least;
            for (size_t i = axis; i < node.positions.size(); i += 3) {
                least = std::min(least, node.positions[i]);
                most = std::max(most, node.positions[i]);
            }
            node.marks_box[axis] = least;
            node.marks_box[3 + axis] = most;
        }
        node.marks_factor = node.factors.empty() ? 1.0 : 0.0;
        for (double f : node.factors) node.marks_factor = std::max(node.marks_factor, f);
        node.marks_measured = node.revision;
    }
    for (int axis = 0; axis < 3; axis++) { lo[axis] = node.marks_box[axis]; hi[axis] = node.marks_box[3 + axis]; }
    factor = node.marks_factor;
    return true;
}

bool world_bounds(int64_t handle, double lo[3], double hi[3]) {
    struct Visit { int64_t handle; double world[16]; };
    std::vector<Visit> pending;
    {
        Visit first;
        first.handle = handle;
        world_matrix(handle, first.world);
        pending.push_back(first);
    }
    bool any = false;
    while (!pending.empty()) {
        Visit at = pending.back();
        pending.pop_back();
        const Object* node = find(at.handle);
        if (!node || !is_node(node->kind) || !node->visible) continue;
        const Object* geometry = node->kind == Kind::Mesh ? find(node->geometry) : nullptr;
        const Shape* shape = geometry && find(node->material) ? &shape_of(*geometry) : nullptr;
        if (shape && shape->has_bounds) {
            double base_lo[3], base_hi[3];
            if (!skin_bounds(at.handle, *node, *geometry, base_lo, base_hi) && !mixed_bounds(*node, *geometry, base_lo, base_hi))
                for (int axis = 0; axis < 3; axis++) { base_lo[axis] = shape->lo[axis]; base_hi[axis] = shape->hi[axis]; }
            const size_t copies = node->instances.empty() ? 1 : node->instances.size() / 9;
            for (size_t copy = 0; copy < copies; copy++) {
                double placed[16];
                if (node->instances.empty()) {
                    std::memcpy(placed, at.world, sizeof(placed));
                } else {
                    double own[16];
                    instance_matrix(&node->instances[copy * 9], own);
                    mat4_multiply(placed, at.world, own);
                }
                for (int corner = 0; corner < 8; corner++) {
                    double p[3];
                    for (int axis = 0; axis < 3; axis++) p[axis] = (corner >> axis & 1) ? base_hi[axis] : base_lo[axis];
                    double w[3];
                    for (int row = 0; row < 3; row++)
                        w[row] = placed[row] * p[0] + placed[4 + row] * p[1] + placed[8 + row] * p[2] + placed[12 + row];
                    if (!std::isfinite(w[0]) || !std::isfinite(w[1]) || !std::isfinite(w[2])) continue;
                    for (int row = 0; row < 3; row++) {
                        lo[row] = any ? std::min(lo[row], w[row]) : w[row];
                        hi[row] = any ? std::max(hi[row], w[row]) : w[row];
                    }
                    any = true;
                }
            }
        }
        double marks_lo[3], marks_hi[3], factor;
        if (node->kind == Kind::Sprite && std::isfinite(at.world[12]) && std::isfinite(at.world[13]) && std::isfinite(at.world[14])) {
            for (int row = 0; row < 3; row++) {
                lo[row] = any ? std::min(lo[row], at.world[12 + row]) : at.world[12 + row];
                hi[row] = any ? std::max(hi[row], at.world[12 + row]) : at.world[12 + row];
            }
            any = true;
        }
        if ((node->kind == Kind::Lines || node->kind == Kind::Points) && marks_bounds(*node, marks_lo, marks_hi, factor)) {
            for (int corner = 0; corner < 8; corner++) {
                double p[3], w[3];
                for (int axis = 0; axis < 3; axis++) p[axis] = (corner >> axis & 1) ? marks_hi[axis] : marks_lo[axis];
                for (int row = 0; row < 3; row++)
                    w[row] = at.world[row] * p[0] + at.world[4 + row] * p[1] + at.world[8 + row] * p[2] + at.world[12 + row];
                if (!std::isfinite(w[0]) || !std::isfinite(w[1]) || !std::isfinite(w[2])) continue;
                for (int row = 0; row < 3; row++) {
                    lo[row] = any ? std::min(lo[row], w[row]) : w[row];
                    hi[row] = any ? std::max(hi[row], w[row]) : w[row];
                }
                any = true;
            }
        }
        for (int64_t kid : node->children) {
            const Object* child = find(kid);
            if (!child) continue;
            Visit next;
            next.handle = kid;
            double local[16];
            local_matrix(*child, local);
            mat4_multiply(next.world, at.world, local);
            pending.push_back(next);
        }
    }
    return any;
}

double clock_now() {
    // A hold stores its time before it counts, so a reader on another thread that sees the count sees the time.
    if (g_clock_holds.load() > 0) return g_clock_held.load();
    if (g_clock_set) return g_clock_value;
    // Set once, at the first call from any thread.
    static const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
}

void clock_set(double seconds) {
    g_clock_value.store(seconds);
    g_clock_set.store(true);
}

ClockHold::ClockHold() {
    if (g_clock_holds.load() == 0) g_clock_held.store(clock_now());
    g_clock_holds++;
}

ClockHold::~ClockHold() { g_clock_holds--; }

std::string path_of(int64_t handle) {
    std::vector<std::string> parts;
    for (int64_t h = handle; h != 0;) {
        const Object* o = find(h);
        if (!o || o->parent == 0) break;
        parts.push_back(o->name.empty() ? "#" + std::to_string(h) : o->name);
        h = o->parent;
    }
    std::string out;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (!out.empty()) out += "/";
        out += *it;
    }
    return out;
}

std::string label_of(int64_t handle) {
    const Object* o = find(handle);
    if (!o) return "";
    std::string out = std::string(kind_name(o->kind)) + " " + std::to_string(handle);
    if (is_node(o->kind)) {
        std::string where = path_of(handle);
        if (where.empty()) where = o->name;
        if (!where.empty()) out += " " + quoted(where);
    }
    return out;
}

int64_t find_path(int64_t node, const std::string& path, const char* fn) {
    const Object& start = object_at(node, fn);
    if (!is_node(start.kind))
        fail(fn, "the first argument must be a node, " + std::to_string(node) + " is a " + quoted(kind_name(start.kind)));
    return walk_path(node, path, nullptr);
}

const Shape& shape_of(const Object& geometry) {
    if (!geometry.shape) geometry.shape = build_shape(geometry);
    return *geometry.shape;
}

bool morph_weights(const Object& mesh, const Object& geometry, std::vector<double>& out,
                   std::vector<std::string>* unknown) {
    out.clear();
    const std::vector<std::pair<std::string, double>>& shown = shown_weights(mesh);
    if (shown.empty()) return false;
    out.assign(geometry.morphs.size(), 0.0);
    bool any = false;
    for (const auto& w : shown) {
        size_t at = 0;
        while (at < geometry.morphs.size() && geometry.morphs[at].name != w.first) at++;
        if (at == geometry.morphs.size()) {
            if (unknown) unknown->push_back(w.first);
            continue;
        }
        out[at] = fits_float(w.second) ? w.second : 0.0;
    }
    for (double w : out) any = any || w != 0;
    return any;
}

bool mixed_bounds(const Object& mesh, const Object& geometry, double lo[3], double hi[3]) {
    if (geometry.morphs.empty()) return false;
    std::vector<double> weights;
    if (!morph_weights(mesh, geometry, weights)) return false;
    const Shape& shape = shape_of(geometry);
    if (!shape.has_bounds) return false;
    // No vertex moves further along an axis than the least and the largest move of each target times its weight.
    for (int axis = 0; axis < 3; axis++) {
        lo[axis] = shape.lo[axis];
        hi[axis] = shape.hi[axis];
        for (size_t t = 0; t < weights.size(); t++) {
            const double a = weights[t] * geometry.morphs[t].lo[axis], b = weights[t] * geometry.morphs[t].hi[axis];
            lo[axis] += std::min(a, b);
            hi[axis] += std::max(a, b);
        }
    }
    return true;
}

namespace {

// The largest place in the bones a vertex of the geometry uses with a share above 0, or -1.
int most_joint(const Object& geometry) {
    if (geometry.most_joint_revision == geometry.revision) return geometry.most_joint;
    int most = -1;
    const size_t n = std::min(geometry.joints.size(), geometry.jointweights.size());
    for (size_t i = 0; i < n; i++)
        if (geometry.jointweights[i] > 0) most = std::max(most, (int)geometry.joints[i]);
    geometry.most_joint = most;
    geometry.most_joint_revision = geometry.revision;
    return most;
}

bool has_skin(const Object& geometry) {
    const size_t vertices = geometry.positions.size() / 3;
    return geometry.kind == Kind::Geometry && vertices > 0 && geometry.joints.size() == vertices * 4 &&
           geometry.jointweights.size() == vertices * 4;
}

// For each bone the box around the vertices it moves, in the space of the
// geometry: 6 numbers, the least above the largest for a bone that moves none.
const std::vector<double>& bone_boxes(const Object& mesh, const Object& geometry) {
    if (mesh.bone_boxes_geometry == mesh.geometry && mesh.bone_boxes_shape == geometry.revision &&
        mesh.bone_boxes.size() == mesh.bones.size() * 6)
        return mesh.bone_boxes;
    std::vector<double>& boxes = mesh.bone_boxes;
    boxes.assign(mesh.bones.size() * 6, 0.0);
    for (size_t b = 0; b < mesh.bones.size(); b++)
        for (int axis = 0; axis < 3; axis++) { boxes[b * 6 + axis] = HUGE_VAL; boxes[b * 6 + 3 + axis] = -HUGE_VAL; }
    const size_t vertices = geometry.positions.size() / 3;
    for (size_t v = 0; v < vertices; v++)
        for (size_t k = 0; k < 4; k++) {
            if (!(geometry.jointweights[v * 4 + k] > 0)) continue;
            const size_t b = (size_t)geometry.joints[v * 4 + k];
            if (b >= mesh.bones.size()) continue;
            for (int axis = 0; axis < 3; axis++) {
                const double p = geometry.positions[v * 3 + axis];
                if (!std::isfinite(p)) continue;
                boxes[b * 6 + axis] = std::min(boxes[b * 6 + axis], p);
                boxes[b * 6 + 3 + axis] = std::max(boxes[b * 6 + 3 + axis], p);
            }
        }
    mesh.bone_boxes_geometry = mesh.geometry;
    mesh.bone_boxes_shape = geometry.revision;
    return boxes;
}

}  // namespace

bool skin_matrices(int64_t mesh_handle, const Object& mesh, const Object& geometry, std::vector<double>& out,
                   std::string* why) {
    out.clear();
    if (why) why->clear();
    if (mesh.bones.empty() || mesh.kind != Kind::Mesh) return false;
    auto refuse = [&](const std::string& what) {
        if (why) *why = what;
        out.clear();
        return false;
    };
    if (!has_skin(geometry)) return refuse("its geometry has no \"joints\" and \"jointweights\"");
    const int most = most_joint(geometry);
    if (most >= (int)mesh.bones.size())
        return refuse("a joint names the place " + std::to_string(most) + ", the mesh has " +
                      std::to_string(mesh.bones.size()) + " bones");
    if (mesh.bindmatrices.size() != mesh.bones.size() * 16) return refuse("its \"bindmatrices\" do not fit its bones");
    double mesh_world[16], back[16];
    world_matrix(mesh_handle, mesh_world);
    if (!mat4_invert(back, mesh_world)) return refuse("the transform of the mesh cannot be inverted");
    out.resize(mesh.bones.size() * 16);
    for (size_t b = 0; b < mesh.bones.size(); b++) {
        const Object* bone = find(mesh.bones[b]);
        if (!bone || !is_node(bone->kind)) return refuse("the bone at place " + std::to_string(b) + " was freed");
        double bone_world[16], carried[16];
        world_matrix(mesh.bones[b], bone_world);
        mat4_multiply(carried, bone_world, &mesh.bindmatrices[b * 16]);
        mat4_multiply(&out[b * 16], back, carried);
        for (size_t i = 0; i < 16; i++) {
            if (!std::isfinite(out[b * 16 + i])) return refuse("the matrix of the bone at place " + std::to_string(b) + " is not finite");
            if (!fits_float(out[b * 16 + i]))
                return refuse("the matrix of the bone at place " + std::to_string(b) + " is not finite as a 32 bit number");
        }
    }
    return true;
}

bool skin_bounds(int64_t mesh_handle, const Object& mesh, const Object& geometry, double lo[3], double hi[3]) {
    if (mesh.bones.empty()) return false;
    std::vector<double> matrices;
    if (!skin_matrices(mesh_handle, mesh, geometry, matrices)) return false;
    const Shape& shape = shape_of(geometry);
    if (!shape.has_bounds) return false;
    // The mix of morph targets moves a vertex before its bones do: each box grows by as much as the mix can.
    double less[3] = {0, 0, 0}, more[3] = {0, 0, 0}, mixed_lo[3], mixed_hi[3];
    if (mixed_bounds(mesh, geometry, mixed_lo, mixed_hi))
        for (int axis = 0; axis < 3; axis++) {
            less[axis] = std::min(mixed_lo[axis] - shape.lo[axis], 0.0);
            more[axis] = std::max(mixed_hi[axis] - shape.hi[axis], 0.0);
        }
    const std::vector<double>& boxes = bone_boxes(mesh, geometry);
    bool any = false;
    for (size_t b = 0; b < mesh.bones.size(); b++) {
        const double* box = &boxes[b * 6];
        if (box[0] > box[3]) continue;
        const double* m = &matrices[b * 16];
        for (int corner = 0; corner < 8; corner++) {
            double p[3];
            for (int axis = 0; axis < 3; axis++)
                p[axis] = (corner >> axis & 1) ? box[3 + axis] + more[axis] : box[axis] + less[axis];
            for (int row = 0; row < 3; row++) {
                const double w = m[row] * p[0] + m[4 + row] * p[1] + m[8 + row] * p[2] + m[12 + row];
                lo[row] = any ? std::min(lo[row], w) : w;
                hi[row] = any ? std::max(hi[row], w) : w;
            }
            any = true;
        }
    }
    return any;
}

namespace {

// The shape with every vertex where its bones have it.
std::shared_ptr<const Shape> skinned_shape(const Shape& base, const Object& geometry, const std::vector<double>& matrices) {
    auto made = std::make_shared<Shape>(base);
    made->pick_tree.reset();
    const size_t vertices = std::min(base.positions.size() / 3, geometry.joints.size() / 4);
    const bool turns = base.normals.size() == base.positions.size();
    for (size_t v = 0; v < vertices; v++) {
        double rows[3][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
        for (size_t k = 0; k < 4; k++) {
            const double w = geometry.jointweights[v * 4 + k];
            if (!(w > 0)) continue;
            const double* m = &matrices[(size_t)geometry.joints[v * 4 + k] * 16];
            for (int row = 0; row < 3; row++)
                for (int col = 0; col < 4; col++) rows[row][col] += w * m[col * 4 + row];
        }
        const double p[3] = {base.positions[v * 3], base.positions[v * 3 + 1], base.positions[v * 3 + 2]};
        for (int row = 0; row < 3; row++)
            made->positions[v * 3 + row] = rows[row][0] * p[0] + rows[row][1] * p[1] + rows[row][2] * p[2] + rows[row][3];
        if (!turns) continue;
        const double n[3] = {base.normals[v * 3], base.normals[v * 3 + 1], base.normals[v * 3 + 2]};
        double c0[3], c1[3], c2[3];
        cross3(c0, rows[1], rows[2]);
        cross3(c1, rows[2], rows[0]);
        cross3(c2, rows[0], rows[1]);
        double turned[3] = {c0[0] * n[0] + c0[1] * n[1] + c0[2] * n[2], c1[0] * n[0] + c1[1] * n[1] + c1[2] * n[2],
                            c2[0] * n[0] + c2[1] * n[1] + c2[2] * n[2]};
        const double len = length3(turned);
        for (int axis = 0; axis < 3; axis++)
            made->normals[v * 3 + axis] = (float)(len > 0 && std::isfinite(len) ? turned[axis] / len : n[axis]);
    }
    measure_shape(*made);
    return made;
}

}  // namespace

std::shared_ptr<const Shape> mesh_shape(const Object& mesh, const Object& geometry, int64_t mesh_handle) {
    if (mesh_handle != 0 && !mesh.bones.empty()) {
        std::vector<double> matrices;
        if (skin_matrices(mesh_handle, mesh, geometry, matrices)) {
            const std::shared_ptr<const Shape> base = mesh_shape(mesh, geometry);
            if (mesh.skinned && mesh.skinned_base == base && mesh.skinned_matrices == matrices) return mesh.skinned;
            mesh.skinned = skinned_shape(*base, geometry, matrices);
            mesh.skinned_base = base;
            mesh.skinned_matrices = std::move(matrices);
            return mesh.skinned;
        }
    }
    std::vector<double> weights;
    if (geometry.morphs.empty() || !morph_weights(mesh, geometry, weights)) {
        shape_of(geometry);
        return geometry.shape;
    }
    const uint64_t stamp = weights_stamp(mesh);
    if (mesh.mixed && mesh.mixed_geometry == mesh.geometry && mesh.mixed_shape == geometry.revision &&
        mesh.mixed_weights == stamp)
        return mesh.mixed;
    auto made = std::make_shared<Shape>(shape_of(geometry));
    made->pick_tree.reset();
    for (size_t t = 0; t < weights.size(); t++) {
        const double w = weights[t];
        const Morph& m = geometry.morphs[t];
        if (w == 0) continue;
        if (m.positions.size() == made->positions.size())
            for (size_t i = 0; i < m.positions.size(); i++) made->positions[i] += w * m.positions[i];
        if (m.normals.size() == made->normals.size())
            for (size_t i = 0; i < m.normals.size(); i++) made->normals[i] += (float)(w * m.normals[i]);
    }
    // A mix that left a place or a normal that is not finite is given up for the shape at rest.
    bool sound = true;
    for (size_t i = 0; sound && i < made->positions.size(); i++) sound = std::isfinite(made->positions[i]);
    for (size_t i = 0; sound && i < made->normals.size(); i++) sound = std::isfinite(made->normals[i]);
    if (!sound) {
        *made = shape_of(geometry);
        made->pick_tree.reset();
    }
    measure_shape(*made);
    mesh.mixed = made;
    mesh.mixed_geometry = mesh.geometry;
    mesh.mixed_shape = geometry.revision;
    mesh.mixed_weights = stamp;
    return made;
}

std::shared_ptr<const HeldPicture> hold_picture(std::string bytes, const std::string& name,
                                                const std::string& declared, const std::string& label) {
    auto p = std::make_shared<HeldPicture>();
    auto begins = [&](const std::string& mark) { return bytes.compare(0, mark.size(), mark) == 0; };
    p->mime = begins("\x89PNG\r\n\x1a\n") ? "image/png"
              : begins("\xFF\xD8\xFF")    ? "image/jpeg"
              : begins("\xABKTX 20\xBB")  ? "image/ktx2"
              : !declared.empty()         ? declared
                                          : "application/octet-stream";
    p->bytes = std::move(bytes);
    p->name = name;
    p->label = label;
    jdb_crypto::Sha256 sum;
    uint8_t digest[32];
    jdb_crypto::sha256_init(sum);
    jdb_crypto::sha256_update(sum, (const uint8_t*)p->bytes.data(), p->bytes.size());
    jdb_crypto::sha256_final(sum, digest);
    // No path begins with a zero byte.
    p->key = std::string(1, '\0') + std::string((const char*)digest, sizeof digest);
    return p;
}

Lookup lookup_of(const Object& material, int slot) {
    Lookup l;
    const MapSlot& m = material.maps[slot];
    if (const Object* t = m.texture != 0 ? find(m.texture) : nullptr) {
        l.file = t->file;
        l.held = t->held;
        if (t->picture_camera != 0 || t->picture_mirror != 0) l.drawn = m.texture;
        l.wraps = t->wraps; l.wrapt = t->wrapt;
        l.nearest = t->nearest; l.mipmaps = t->mipmaps;
        for (int i = 0; i < 2; i++) { l.repeat[i] = t->repeat[i]; l.offset[i] = t->offset[i]; }
    } else {
        l.file = m.path;
    }
    return l;
}

Surroundings surroundings_of(const Object& scene) {
    Surroundings s;
    if (const Object* t = scene.environment.texture != 0 ? find(scene.environment.texture) : nullptr) {
        s.file = t->file;
        s.held = t->held;
        s.files = t->files;
    } else {
        s.file = scene.environment.path;
    }
    return s;
}

std::vector<std::string> own_properties(Kind k) {
    switch (k) {
        case Kind::Scene:        return {"background", "view", "fog", "fogcolor", "fognear", "fogfar", "fogdensity",
                                         "environment", "environmentintensity", "environmentrotation"};
        case Kind::Texture:      return {"file", "wraps", "wrapt", "filter", "mipmaps", "repeat", "offset"};
        case Kind::Perspective:  return {"fov", "aspect", "near", "far", "exposure", "tonemap", "gamma", "vignette", "bloom", "bloomthreshold",
                           "bloomradius", "aperture", "focus", "antialias", "samples",
                           "posterize", "halftone", "halftonesize", "halftoneangle", "halftonecolor", "halftonerange",
                           "speedlines", "speedcenter", "speedradius", "speedcolor", "speedseed", "speedrate",
                           "grain", "grainsize", "grainspeed", "occlusion", "occlusionradius"};
        case Kind::Orthographic: return {"left", "right", "bottom", "top", "near", "far", "exposure", "tonemap", "gamma", "vignette", "bloom", "bloomthreshold",
                           "bloomradius", "aperture", "focus", "antialias", "samples",
                           "posterize", "halftone", "halftonesize", "halftoneangle", "halftonecolor", "halftonerange",
                           "speedlines", "speedcenter", "speedradius", "speedcolor", "speedseed", "speedrate",
                           "grain", "grainsize", "grainspeed", "occlusion", "occlusionradius"};
        case Kind::Box:          return {"width", "height", "depth", "vertices", "triangles", "bounds"};
        case Kind::Sphere:       return {"radius", "widthsegments", "heightsegments", "vertices", "triangles", "bounds"};
        case Kind::Plane:        return {"width", "height", "widthsegments", "heightsegments", "vertices", "triangles", "bounds"};
        case Kind::Cylinder:     return {"radiustop", "radiusbottom", "height", "radialsegments", "heightsegments", "open",
                                         "vertices", "triangles", "bounds"};
        case Kind::Torus:        return {"radius", "tube", "radialsegments", "tubularsegments", "vertices", "triangles", "bounds"};
        case Kind::Disc:         return {"radius", "radialsegments", "vertices", "triangles", "bounds"};
        case Kind::Geometry:     return {"vertices", "triangles", "bounds"};
        case Kind::Clip:         return {"name", "duration"};
        case Kind::Ambient:      return {"color", "intensity"};
        case Kind::Hemisphere:   return {"color", "groundcolor", "intensity"};
        case Kind::Emitter:      return {"rate", "burst", "start", "duration", "life", "lifespread", "radius",
                           "velocity", "spread", "speedspread", "gravity", "size", "sizeend", "color",
                           "colorend", "intensity", "opacity", "opacityend", "map", "blending", "seed",
                           "drag", "wander", "wanderspeed", "spin", "spinspread", "flutter", "landing", "floor"};
        case Kind::Sprite:       return {"map", "size", "aspect", "worldsize", "anchor", "color", "intensity", "opacity", "blending",
                                         "depthtest", "frustumculled"};
        case Kind::Label:        return {"text", "font", "size", "color", "opacity", "align", "billboard", "resolution"};
        case Kind::Lines:        return {"mode", "width", "worldwidth", "color", "intensity", "opacity", "blending", "cap",
                                         "dash", "gap", "dashoffset", "worlddash", "depthtest", "frustumculled", "vertices"};
        case Kind::Points:       return {"size", "worldsize", "shape", "soft", "color", "intensity", "opacity", "blending",
                                         "depthtest", "frustumculled", "vertices"};
        case Kind::Directional:  return {"color", "intensity", "target", "castshadow", "shadowsize", "shadowbias", "shadowsoft", "shadowbox",
                                         "shadowfar", "cascades", "cascadesplit", "lightangle"};
        case Kind::Point:        return {"color", "intensity", "distance", "decay", "mindistance", "castshadow", "shadowsize", "shadowbias", "shadowsoft",
                                         "shadowfar", "lightsize"};
        case Kind::Spot:         return {"color", "intensity", "distance", "decay", "mindistance", "target", "angle", "penumbra",
                                         "castshadow", "shadowsize", "shadowbias", "shadowsoft", "shadowfar", "lightsize"};
        case Kind::Lambert:      return {"color", "map", "emissive", "emissiveintensity", "emissivemap", "normalmap", "normalscale", "opacity", "transparent", "blending", "alphatest", "side",
                                         "translucency", "translucentcolor", "triplanar"};
        case Kind::Phong:        return {"color", "map", "emissive", "emissiveintensity", "specular", "shininess", "emissivemap", "normalmap", "normalscale",
                                         "opacity", "transparent", "blending", "alphatest", "side", "translucency", "translucentcolor", "triplanar"};
        case Kind::Standard:     return {"color", "map", "emissive", "emissiveintensity", "metalness", "roughness", "emissivemap", "normalmap",
                                         "normalscale", "roughnessmap", "metalnessmap", "opacity", "transparent", "blending", "alphatest", "side",
                                         "translucency", "translucentcolor", "triplanar"};
        case Kind::Basic:        return {"color", "map", "opacity", "transparent", "blending", "alphatest", "side"};
        case Kind::Toon:         return {"color", "map", "emissive", "emissiveintensity", "shadecolor", "steps", "edge", "rim",
                                         "rimcolor", "highlight", "highlightcolor", "highlightsize", "highlightband",
                                         "emissivemap", "normalmap", "normalscale", "opacity", "transparent", "blending",
                                         "alphatest", "side", "translucency", "translucentcolor", "triplanar"};
        case Kind::Shader: {
            std::vector<std::string> names = own_properties(Kind::Standard);
            names.insert(names.begin(), {"surface", "values"});
            return names;
        }
        case Kind::Normal:       return {"side"};
        default:                 return {};
    }
}

}  // namespace scene
#endif
