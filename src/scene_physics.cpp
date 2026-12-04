#if defined(OPENGL) && defined(JOLT)
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include "vm.h"
#include "errors.h"
#include "scene_core.h"
#include "scene_physics.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <map>
#include <unordered_map>
#include <vector>

// PHYSICS.*: one Jolt world whose bodies move the nodes of SCENE. A dynamic
// body leads its node, a static or kinematic body follows it.

namespace {

const size_t kMostBodies = 16384;
const double kLargestSize = 100000;
const double kSmallestSize = 0.0001;
const double kFarthest = 1000000;
const double kPi = 3.14159265358979323846;

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

std::string in_quotes(const std::string& s) { return "\"" + s + "\""; }

namespace Layers {
const JPH::ObjectLayer kStill = 0;
const JPH::ObjectLayer kMoving = 1;
const JPH::ObjectLayer kZone = 2;
const JPH::ObjectLayer kFigure = 3;
}  // namespace Layers

class BroadLayers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer((JPH::BroadPhaseLayer::Type)(layer == Layers::kStill ? 0 : 1));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return (JPH::BroadPhaseLayer::Type)layer == 0 ? "still" : "moving";
    }
#endif
};

// A body that never moves meets only bodies that do. A zone meets moving
// bodies and figures, a figure's body meets only zones.
class ObjectVsBroad final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
        return a == Layers::kMoving || (JPH::BroadPhaseLayer::Type)b == 1;
    }
};

class ObjectVsObject final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a > b) std::swap(a, b);
        if (b == Layers::kMoving) return true;
        if (b == Layers::kZone) return a == Layers::kMoving;
        return a == Layers::kZone;
    }
};

enum class Motion { Dynamic, Static, Kinematic, Figure };
enum class Form { Box, Sphere, Capsule, Cylinder, Hull, Mesh };

const char* motion_name(Motion m) {
    switch (m) {
        case Motion::Dynamic: return "dynamic";
        case Motion::Static: return "static";
        case Motion::Figure: return "figure";
        default: return "kinematic";
    }
}
const char* form_name(Form f) {
    switch (f) {
        case Form::Box: return "box";
        case Form::Sphere: return "sphere";
        case Form::Capsule: return "capsule";
        case Form::Hull: return "hull";
        case Form::Mesh: return "mesh";
        default: return "cylinder";
    }
}

struct BodyRecord {
    JPH::BodyID id;
    int64_t node = 0;
    Motion motion = Motion::Dynamic;
    Form form = Form::Box;
    bool alive = false;
    bool sensor = false;
};

// What a sensor notices: the bodies that came into it and left it.
struct Touch {
    bool enter = true;
    int64_t sensor = 0, other = 0;
    int64_t sensor_node = 0, other_node = 0;
    int64_t step = 0;
};

class Touches final : public JPH::ContactListener {
public:
    struct Inside {
        int64_t sensor = 0, other = 0;
        int count = 0;
    };
    std::unordered_map<uint64_t, Inside> inside;
    std::vector<Touch> fresh;

    static uint64_t key_of(const JPH::BodyID& a, const JPH::BodyID& b) {
        const uint64_t low = std::min(a.GetIndexAndSequenceNumber(), b.GetIndexAndSequenceNumber());
        const uint64_t high = std::max(a.GetIndexAndSequenceNumber(), b.GetIndexAndSequenceNumber());
        return (high << 32) | low;
    }

    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold&, JPH::ContactSettings&) override {
        if (a.IsSensor() == b.IsSensor()) return;
        const JPH::Body& sensor = a.IsSensor() ? a : b;
        const JPH::Body& other = a.IsSensor() ? b : a;
        if (other.IsStatic()) return;
        Inside& pair = inside[key_of(a.GetID(), b.GetID())];
        if (pair.count++ == 0) {
            pair.sensor = (int64_t)sensor.GetUserData();
            pair.other = (int64_t)other.GetUserData();
            Touch t;
            t.sensor = pair.sensor;
            t.other = pair.other;
            fresh.push_back(t);
        }
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override {
        auto found = inside.find(key_of(pair.GetBody1ID(), pair.GetBody2ID()));
        if (found == inside.end()) return;
        if (--found->second.count > 0) return;
        Touch t;
        t.enter = false;
        t.sensor = found->second.sensor;
        t.other = found->second.other;
        fresh.push_back(t);
        inside.erase(found);
    }
};

// A ray sees through sensors and through the one body it is told to skip.
class RayFilter final : public JPH::BodyFilter {
public:
    JPH::BodyID skipped;
    bool ShouldCollide(const JPH::BodyID& id) const override { return id != skipped; }
    bool ShouldCollideLocked(const JPH::Body& body) const override { return !body.IsSensor(); }
};

struct Figure {
    JPH::Ref<JPH::CharacterVirtual> body;
    double walk[3] = {0, 0, 0};
    double moved[3] = {0, 0, 0};
    double gravity = 1;
    double stairs = 0.4;
};

struct World {
    JPH::TempAllocatorMalloc temp;
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    BroadLayers broad_layers;
    ObjectVsBroad object_vs_broad;
    ObjectVsObject object_vs_object;
    JPH::PhysicsSystem system;
    Touches touches;
    std::vector<Touch> told;
    std::map<int64_t, Figure> figures;
    std::unordered_map<int64_t, int64_t> of_node;
    double gravity[3] = {0, -9.81, 0};
    double step = 1.0 / 60.0;
    double time = 0;
    int64_t steps = 0;
    int64_t alive = 0;

    World() {
        system.Init((JPH::uint)kMostBodies, 0, 65536, 32768, broad_layers, object_vs_broad, object_vs_object);
        system.SetGravity(JPH::Vec3(0, -9.81f, 0));
        system.SetContactListener(&touches);
        time = scene::clock_now();
    }
};

// The bodies by their handles. Handles count on over PHYSICS.CLEAR.
std::map<int64_t, BodyRecord> g_bodies;
int64_t g_last_handle = 0;
std::unique_ptr<World> g_world;
VM* g_vm = nullptr;
bool g_telling = false;

void trace_nothing(const char*, ...) {}

World& world() {
    static bool ready = false;
    if (!ready) {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = trace_nothing;
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        ready = true;
    }
    if (!g_world) g_world = std::make_unique<World>();
    return *g_world;
}

// ── values ──────────────────────────────────────────────

bool is_number(const Value& v) {
    switch (v.type) {
        case ValueType::BYTE: case ValueType::INT16: case ValueType::INT32: case ValueType::INT64:
        case ValueType::FLOAT16: case ValueType::FLOAT32: case ValueType::FLOAT64:
            return true;
        default:
            return false;
    }
}

double number_in(const Value& v, const std::string& name, const char* fn) {
    if (!is_number(v) || !std::isfinite(v.to_double())) fail(fn, in_quotes(name) + " must be a finite number");
    return v.to_double();
}

void vector_in(const Value& v, double out[3], const std::string& name, const char* fn) {
    std::vector<double> d;
    bool ok = true;
    if (v.type == ValueType::TENSOR && v.as_tensor()) {
        d = v.as_tensor()->data;
    } else if (v.type == ValueType::ARRAY && v.as_array()) {
        for (auto& e : v.as_array()->elements) {
            if (!is_number(e)) { ok = false; break; }
            d.push_back(e.to_double());
        }
    } else {
        ok = false;
    }
    if (!ok || d.size() != 3) fail(fn, in_quotes(name) + " must be three numbers");
    for (int k = 0; k < 3; k++) {
        if (!std::isfinite(d[k]) || std::fabs(d[k]) > 1e9) fail(fn, in_quotes(name) + " must be three finite numbers");
        out[k] = d[k];
    }
}

std::string text_in(const Value& v, const std::string& name, const char* fn) {
    if (v.type != ValueType::STRING) fail(fn, in_quotes(name) + " must be a text");
    return v.as_string() ? v.as_string()->data : "";
}

int64_t whole_in(const Value& v, const char* what, const char* fn) {
    if (!is_number(v)) fail(fn, std::string(what) + " is a number");
    const double n = v.to_double();
    if (!std::isfinite(n) || !(std::fabs(n) <= 9e15) || n != std::floor(n)) fail(fn, std::string(what) + " is a whole number");
    return (int64_t)n;
}

bool is_map(const Value& v) {
    bool yes = v.type == ValueType::OBJECT && v.as_object();
#ifdef COM
    if (yes && v.is_com()) yes = false;
#endif
    return yes;
}

Value numbers(const double* d, size_t n) {
    Value arr = Value::make_array();
    for (size_t i = 0; i < n; i++) arr.as_array()->elements.push_back(Value::make_f64(d[i]));
    return arr;
}

Value numbers(JPH::Vec3Arg v, double factor = 1) {
    const double d[3] = {v.GetX() * factor, v.GetY() * factor, v.GetZ() * factor};
    return numbers(d, 3);
}

JPH::Vec3 vec3_of(const double d[3], double factor = 1) {
    return JPH::Vec3((float)(d[0] * factor), (float)(d[1] * factor), (float)(d[2] * factor));
}

// ── where a node is ─────────────────────────────────────

struct Pose {
    double position[3] = {0, 0, 0};
    double q[4] = {0, 0, 0, 1};      // x, y, z, w
    double scale[3] = {1, 1, 1};
};

void quat_of_axes(const double x[3], const double y[3], const double z[3], double q[4]) {
    const double m00 = x[0], m10 = x[1], m20 = x[2];
    const double m01 = y[0], m11 = y[1], m21 = y[2];
    const double m02 = z[0], m12 = z[1], m22 = z[2];
    const double trace = m00 + m11 + m22;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1) * 2;
        q[3] = s / 4;
        q[0] = (m21 - m12) / s;
        q[1] = (m02 - m20) / s;
        q[2] = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const double s = std::sqrt(1 + m00 - m11 - m22) * 2;
        q[3] = (m21 - m12) / s;
        q[0] = s / 4;
        q[1] = (m01 + m10) / s;
        q[2] = (m02 + m20) / s;
    } else if (m11 > m22) {
        const double s = std::sqrt(1 + m11 - m00 - m22) * 2;
        q[3] = (m02 - m20) / s;
        q[0] = (m01 + m10) / s;
        q[1] = s / 4;
        q[2] = (m12 + m21) / s;
    } else {
        const double s = std::sqrt(1 + m22 - m00 - m11) * 2;
        q[3] = (m10 - m01) / s;
        q[0] = (m02 + m20) / s;
        q[1] = (m12 + m21) / s;
        q[2] = s / 4;
    }
    const double len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len > 0 && std::isfinite(len)) {
        for (int k = 0; k < 4; k++) q[k] /= len;
    } else {
        q[0] = q[1] = q[2] = 0;
        q[3] = 1;
    }
}

// Place, turn and scale out of a matrix. The turn is the matrix's axes made
// square to each other, so an uneven scale above a turn is left out of it.
Pose pose_of_matrix(const double m[16]) {
    Pose p;
    for (int k = 0; k < 3; k++) p.position[k] = m[12 + k];
    double axis[3][3];
    for (int c = 0; c < 3; c++) {
        p.scale[c] = std::sqrt(m[4 * c] * m[4 * c] + m[4 * c + 1] * m[4 * c + 1] + m[4 * c + 2] * m[4 * c + 2]);
        for (int k = 0; k < 3; k++) axis[c][k] = p.scale[c] > 0 ? m[4 * c + k] / p.scale[c] : (c == k ? 1.0 : 0.0);
    }
    double* x = axis[0];
    double* y = axis[1];
    const double along = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
    for (int k = 0; k < 3; k++) y[k] -= along * x[k];
    const double ylen = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
    if (ylen > 1e-12) {
        for (int k = 0; k < 3; k++) y[k] /= ylen;
    } else {
        const double other[3] = {std::fabs(x[0]) < 0.9 ? 1.0 : 0.0, std::fabs(x[0]) < 0.9 ? 0.0 : 1.0, 0.0};
        y[0] = x[1] * other[2] - x[2] * other[1];
        y[1] = x[2] * other[0] - x[0] * other[2];
        y[2] = x[0] * other[1] - x[1] * other[0];
        const double l = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
        for (int k = 0; k < 3; k++) y[k] /= l;
    }
    const double z[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
    quat_of_axes(x, y, z, p.q);
    return p;
}

Pose world_pose(int64_t node) {
    double m[16];
    scene::world_matrix(node, m);
    return pose_of_matrix(m);
}

// A place Jolt can hold in its floats.
Pose place_of(int64_t node, const char* fn) {
    const Pose pose = world_pose(node);
    for (int k = 0; k < 3; k++)
        if (!std::isfinite(pose.position[k]) || std::fabs(pose.position[k]) > kFarthest || !std::isfinite(pose.scale[k]))
            fail(fn, "node " + std::to_string(node) + " is not within 1000000 of the origin");
    return pose;
}

void quat_multiply(const double a[4], const double b[4], double out[4]) {
    out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

// Writes the node so that it shows at a place and turn in the world.
void put_node(int64_t node, const double position[3], const double q[4], bool turned = true) {
    scene::Object* o = scene::find(node);
    if (!o) return;
    double local_p[3] = {position[0], position[1], position[2]};
    double local_q[4] = {q[0], q[1], q[2], q[3]};
    if (o->parent && scene::find(o->parent)) {
        double pm[16], inv[16];
        scene::world_matrix(o->parent, pm);
        if (scene::mat4_invert(inv, pm)) {
            for (int k = 0; k < 3; k++)
                local_p[k] = inv[k] * position[0] + inv[4 + k] * position[1] + inv[8 + k] * position[2] + inv[12 + k];
            const Pose above = pose_of_matrix(pm);
            const double back[4] = {-above.q[0], -above.q[1], -above.q[2], above.q[3]};
            quat_multiply(back, q, local_q);
        }
    }
    for (int k = 0; k < 3; k++) o->position[k] = local_p[k];
    if (turned)
        for (int k = 0; k < 4; k++) o->quaternion[k] = local_q[k];
}

JPH::RVec3 rvec3_of(const double d[3]) { return JPH::RVec3((JPH::Real)d[0], (JPH::Real)d[1], (JPH::Real)d[2]); }
JPH::Quat quat_of(const double q[4]) {
    return JPH::Quat((float)q[0], (float)q[1], (float)q[2], (float)q[3]).Normalized();
}

// ── bodies ──────────────────────────────────────────────

BodyRecord& body_at(const Value& v, const char* fn) {
    const int64_t handle = whole_in(v, "a body handle", fn);
    auto found = g_bodies.find(handle);
    if (found == g_bodies.end()) fail(fn, std::to_string(handle) + " is not a body");
    return found->second;
}

void drop_body(World& w, BodyRecord& b) {
    if (!b.alive) return;
    if (b.motion == Motion::Figure) {
        w.figures.erase(b.node);
    } else {
        JPH::BodyInterface& bodies = w.system.GetBodyInterface();
        bodies.RemoveBody(b.id);
        bodies.DestroyBody(b.id);
    }
    w.of_node.erase(b.node);
    b.alive = false;
    w.alive--;
}

struct BodyOptions {
    bool has_size = false, has_radius = false, has_height = false, has_mass = false;
    double size[3] = {1, 1, 1};
    double radius = 0.5, height = 1, mass = 0;
    Form form = Form::Box;
    Motion motion = Motion::Dynamic;
    bool sensor = false, has_motion = false;
    double friction = 0.5, bounce = 0, damping = 0, gravity = 1;
    double velocity[3] = {0, 0, 0}, spin[3] = {0, 0, 0};
};

double size_in(const Value& v, const std::string& name, const char* fn) {
    const double d = number_in(v, name, fn);
    if (!(d > 0) || d > kLargestSize) fail(fn, in_quotes(name) + " must be above 0 and at most 100000");
    if (d < kSmallestSize) fail(fn, in_quotes(name) + " must be at least 0.0001");
    return d;
}

double friction_in(const Value& v, const char* fn) {
    const double d = number_in(v, "friction", fn);
    if (d < 0 || d > 1e6) fail(fn, "\"friction\" must be 0 or more");
    return d;
}
double share_in(const Value& v, const std::string& name, const char* fn) {
    const double d = number_in(v, name, fn);
    if (d < 0 || d > 1) fail(fn, in_quotes(name) + " must be between 0 and 1");
    return d;
}
double mass_in(const Value& v, const char* fn) {
    const double d = number_in(v, "mass", fn);
    if (!(d > 0) || d > 1e12) fail(fn, "\"mass\" must be above 0");
    if (d < 1e-9) fail(fn, "\"mass\" must be at least 0.000000001");
    return d;
}
double factor_in(const Value& v, const char* fn) {
    const double d = number_in(v, "gravity", fn);
    if (std::fabs(d) > 1e6) fail(fn, "\"gravity\" is too large");
    return d;
}

BodyOptions options_in(const Value* map, const char* fn) {
    BodyOptions o;
    if (!map) return o;
    if (!is_map(*map)) fail(fn, "the options must be a map");
    for (auto& field : map->as_object()->fields) {
        const std::string& name = field.first;
        const Value& v = field.second;
        if (name == "shape") {
            const std::string s = text_in(v, name, fn);
            if (s == "box") o.form = Form::Box;
            else if (s == "sphere") o.form = Form::Sphere;
            else if (s == "capsule") o.form = Form::Capsule;
            else if (s == "cylinder") o.form = Form::Cylinder;
            else if (s == "hull") o.form = Form::Hull;
            else if (s == "mesh") o.form = Form::Mesh;
            else fail(fn, "there is no shape " + in_quotes(s) + "; there are box, sphere, capsule, cylinder, hull and mesh");
        } else if (name == "motion") {
            const std::string s = text_in(v, name, fn);
            if (s == "dynamic") o.motion = Motion::Dynamic;
            else if (s == "static") o.motion = Motion::Static;
            else if (s == "kinematic") o.motion = Motion::Kinematic;
            o.has_motion = true;
            if (s != "dynamic" && s != "static" && s != "kinematic")
                fail(fn, "there is no motion " + in_quotes(s) + "; there are dynamic, static and kinematic");
        } else if (name == "size") {
            vector_in(v, o.size, name, fn);
            for (double d : o.size)
                if (!(d >= kSmallestSize) || d > kLargestSize) fail(fn, "\"size\" must be three numbers from 0.0001 to 100000");
            o.has_size = true;
        } else if (name == "radius") {
            o.radius = size_in(v, name, fn);
            o.has_radius = true;
        } else if (name == "height") {
            o.height = size_in(v, name, fn);
            o.has_height = true;
        } else if (name == "mass") {
            o.mass = mass_in(v, fn);
            o.has_mass = true;
        } else if (name == "friction") {
            o.friction = friction_in(v, fn);
        } else if (name == "bounce") {
            o.bounce = share_in(v, name, fn);
        } else if (name == "damping") {
            o.damping = share_in(v, name, fn);
        } else if (name == "gravity") {
            o.gravity = factor_in(v, fn);
        } else if (name == "sensor") {
            if (v.type != ValueType::BOOLEAN) fail(fn, in_quotes(name) + " must be TRUE or FALSE");
            o.sensor = v.to_bool();
        } else if (name == "velocity") {
            vector_in(v, o.velocity, name, fn);
        } else if (name == "spin") {
            vector_in(v, o.spin, name, fn);
        } else {
            fail(fn, "there is no option " + in_quotes(name));
        }
    }
    if (o.form == Form::Box && (o.has_radius || o.has_height)) fail(fn, "a box has \"size\", not \"radius\" or \"height\"");
    if (o.form != Form::Box && o.has_size) fail(fn, std::string("a ") + form_name(o.form) + " has no \"size\"");
    if (o.form == Form::Sphere && o.has_height) fail(fn, "a sphere has no \"height\"");
    if ((o.form == Form::Hull || o.form == Form::Mesh) && (o.has_radius || o.has_height))
        fail(fn, std::string("a ") + form_name(o.form) + " takes its size from the geometry");
    if (o.sensor && !o.has_motion) o.motion = Motion::Static;
    if (o.sensor && o.motion == Motion::Dynamic) fail(fn, "a sensor is static or kinematic");
    if (o.form == Form::Mesh && o.motion == Motion::Dynamic)
        fail(fn, "a mesh shape is static or kinematic; a dynamic body takes a hull");
    return o;
}

const size_t kMostHullVertices = 1000000;
const size_t kMostMeshTriangles = 1000000;

// The vertices of a geometry as a convex hull, or its triangles as they are,
// in the scale the node has in its world.
JPH::ShapeSettings::ShapeResult geometry_shape(const scene::Object& node, Form form, const Pose& pose, const char* fn) {
    const scene::Object* g = node.kind == scene::Kind::Mesh ? scene::find(node.geometry) : nullptr;
    if (!g) fail(fn, std::string("a ") + form_name(form) + " needs a mesh with a geometry");
    const scene::Shape& shape = scene::shape_of(*g);
    const size_t n_vertices = shape.positions.size() / 3;
    if (n_vertices < 3 || shape.indices.size() < 3) fail(fn, "the geometry has no triangle");
    auto place = [&](size_t i) {
        double p[3];
        for (int k = 0; k < 3; k++) {
            p[k] = shape.positions[3 * i + k] * pose.scale[k];
            if (!std::isfinite(p[k]) || std::fabs(p[k]) > kLargestSize) fail(fn, "the node is too large for a body");
        }
        return JPH::Vec3((float)p[0], (float)p[1], (float)p[2]);
    };
    if (form == Form::Hull) {
        if (n_vertices > kMostHullVertices)
            fail(fn, "a hull takes a geometry of at most " + std::to_string(kMostHullVertices) + " vertices");
        JPH::Array<JPH::Vec3> points;
        points.reserve(n_vertices);
        for (size_t i = 0; i < n_vertices; i++) points.push_back(place(i));
        return JPH::ConvexHullShapeSettings(points).Create();
    }
    if (shape.indices.size() / 3 > kMostMeshTriangles)
        fail(fn, "a mesh shape takes a geometry of at most " + std::to_string(kMostMeshTriangles) + " triangles");
    JPH::VertexList vertices;
    vertices.reserve(n_vertices);
    for (size_t i = 0; i < n_vertices; i++) {
        const JPH::Vec3 p = place(i);
        vertices.push_back(JPH::Float3(p.GetX(), p.GetY(), p.GetZ()));
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(shape.indices.size() / 3);
    for (size_t t = 0; t + 2 < shape.indices.size(); t += 3) {
        const uint32_t a = shape.indices[t], b = shape.indices[t + 1], c = shape.indices[t + 2];
        if (a >= n_vertices || b >= n_vertices || c >= n_vertices) fail(fn, "the geometry names a vertex it does not have");
        triangles.push_back(JPH::IndexedTriangle(a, b, c, 0));
    }
    return JPH::MeshShapeSettings(std::move(vertices), std::move(triangles)).Create();
}

int64_t make_body(const Value& node_value, const Value* map, const char* fn) {
    const int64_t node = whole_in(node_value, "a node handle", fn);
    const scene::Object* o = scene::find(node);
    if (!o || !scene::is_node(o->kind) || scene::is_camera(o->kind) || scene::is_light(o->kind) || o->kind == scene::Kind::Scene)
        fail(fn, "a body needs a mesh or a group");
    BodyOptions opt = options_in(map, fn);
    World& w = world();
    if (w.of_node.count(node)) fail(fn, "the node has a body already");
    if ((size_t)w.alive >= kMostBodies) fail(fn, "there are at most " + std::to_string(kMostBodies) + " bodies");

    const Pose pose = place_of(node, fn);
    double offset[3] = {0, 0, 0};
    const bool from_geometry = opt.form == Form::Hull || opt.form == Form::Mesh;
    const bool given = from_geometry ? true : opt.form == Form::Box ? opt.has_size
                     : (opt.form == Form::Sphere ? opt.has_radius : (opt.has_radius && opt.has_height));
    if (!given) {
        const scene::Object* g = o->kind == scene::Kind::Mesh ? scene::find(o->geometry) : nullptr;
        if (!g) fail(fn, "a node without a geometry needs the sizes of its shape");
        const scene::Shape& shape = scene::shape_of(*g);
        if (!shape.has_bounds) fail(fn, "the geometry has no vertex, so the shape needs its sizes");
        double side[3];
        for (int k = 0; k < 3; k++) {
            side[k] = (shape.hi[k] - shape.lo[k]) * pose.scale[k];
            if (!std::isfinite(side[k]) || side[k] > kLargestSize) fail(fn, "the node is too large for a body");
            side[k] = std::max(side[k], 0.001);
            if (opt.form != Form::Box && (opt.has_radius || opt.has_height)) continue;
            offset[k] = (shape.hi[k] + shape.lo[k]) / 2 * pose.scale[k];
            if (!std::isfinite(offset[k]) || std::fabs(offset[k]) > kLargestSize) fail(fn, "the geometry is too far from its node for a body");
        }
        if (opt.form == Form::Box) {
            for (int k = 0; k < 3; k++) opt.size[k] = side[k];
        } else if (opt.form == Form::Sphere) {
            opt.radius = std::max({side[0], side[1], side[2]}) / 2;
        } else {
            if (!opt.has_radius) opt.radius = std::max(side[0], side[2]) / 2;
            if (!opt.has_height) opt.height = side[1];
        }
    }
    if (opt.form == Form::Capsule) {
        if (opt.has_height && opt.height < 2 * opt.radius) fail(fn, "the \"height\" of a capsule is at least twice its \"radius\"");
        opt.height = std::max(opt.height, 2 * opt.radius);
    }

    JPH::ShapeSettings::ShapeResult made;
    if (from_geometry) {
        made = geometry_shape(*o, opt.form, pose, fn);
    } else if (opt.form == Form::Box) {
        const JPH::Vec3 half((float)(opt.size[0] / 2), (float)(opt.size[1] / 2), (float)(opt.size[2] / 2));
        const float least = std::min({half.GetX(), half.GetY(), half.GetZ()});
        made = JPH::BoxShapeSettings(half, std::min(JPH::cDefaultConvexRadius, least * 0.5f)).Create();
    } else if (opt.form == Form::Sphere) {
        made = JPH::SphereShapeSettings((float)opt.radius).Create();
    } else if (opt.form == Form::Capsule) {
        const float straight = (float)(opt.height / 2 - opt.radius);
        if (straight > 1e-6f) made = JPH::CapsuleShapeSettings(straight, (float)opt.radius).Create();
        else made = JPH::SphereShapeSettings((float)opt.radius).Create();
    } else {
        const float half = (float)(opt.height / 2), r = (float)opt.radius;
        made = JPH::CylinderShapeSettings(half, r, std::min(JPH::cDefaultConvexRadius, std::min(half, r) * 0.5f)).Create();
    }
    if (made.HasError()) fail(fn, std::string("the shape cannot be made: ") + made.GetError().c_str());
    JPH::ShapeRefC shape = made.Get();
    if (offset[0] != 0 || offset[1] != 0 || offset[2] != 0) {
        made = JPH::RotatedTranslatedShapeSettings(vec3_of(offset), JPH::Quat::sIdentity(), shape).Create();
        if (made.HasError()) fail(fn, std::string("the shape cannot be made: ") + made.GetError().c_str());
        shape = made.Get();
    }

    if (opt.motion == Motion::Dynamic && !opt.sensor && !(shape->GetMassProperties().mMass > 1e-12f))
        fail(fn, "the shape has no volume, so it cannot be a dynamic body");

    // A sensor is kinematic and awake inside Jolt whatever its motion, so that
    // it also notices bodies that sleep.
    const JPH::EMotionType type = opt.sensor ? JPH::EMotionType::Kinematic
                                : opt.motion == Motion::Dynamic ? JPH::EMotionType::Dynamic
                                : (opt.motion == Motion::Static ? JPH::EMotionType::Static : JPH::EMotionType::Kinematic);
    JPH::BodyCreationSettings settings(shape, rvec3_of(pose.position), quat_of(pose.q), type,
                                       opt.sensor ? Layers::kZone : opt.motion == Motion::Static ? Layers::kStill : Layers::kMoving);
    if (opt.sensor) {
        settings.mIsSensor = true;
        settings.mCollideKinematicVsNonDynamic = true;
        settings.mAllowSleeping = false;
    }
    settings.mFriction = (float)opt.friction;
    settings.mRestitution = (float)opt.bounce;
    settings.mLinearDamping = (float)opt.damping;
    settings.mAngularDamping = (float)opt.damping;
    settings.mGravityFactor = (float)opt.gravity;
    if (opt.motion != Motion::Static) {
        settings.mLinearVelocity = vec3_of(opt.velocity);
        settings.mAngularVelocity = vec3_of(opt.spin, kPi / 180);
    }
    if (opt.has_mass && opt.motion == Motion::Dynamic) {
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = (float)opt.mass;
    }
    JPH::BodyInterface& bodies = w.system.GetBodyInterface();
    const JPH::BodyID id = bodies.CreateAndAddBody(settings, opt.motion == Motion::Static && !opt.sensor ? JPH::EActivation::DontActivate
                                                                                       : JPH::EActivation::Activate);
    if (id.IsInvalid()) fail(fn, "the world has no room for another body");

    BodyRecord record;
    record.id = id;
    record.node = node;
    record.motion = opt.motion;
    record.form = opt.form;
    record.alive = true;
    record.sensor = opt.sensor;
    const int64_t handle = ++g_last_handle;
    bodies.SetUserData(id, (JPH::uint64)handle);
    g_bodies[handle] = record;
    w.of_node[node] = handle;
    w.alive++;
    return handle;
}

int64_t make_figure(const Value& node_value, const Value* map, const char* fn) {
    const int64_t node = whole_in(node_value, "a node handle", fn);
    const scene::Object* o = scene::find(node);
    if (!o || !scene::is_node(o->kind) || scene::is_camera(o->kind) || scene::is_light(o->kind) || o->kind == scene::Kind::Scene)
        fail(fn, "a figure needs a mesh or a group");
    double radius = 0.3, height = 1.8, slope = 50, mass = 70, strength = 100;
    Figure figure;
    if (map) {
        if (!is_map(*map)) fail(fn, "the options must be a map");
        for (auto& field : map->as_object()->fields) {
            const std::string& name = field.first;
            const Value& v = field.second;
            if (name == "radius") {
                radius = number_in(v, name, fn);
                if (radius < 0.01 || radius > kLargestSize) fail(fn, "\"radius\" must be between 0.01 and 100000");
            } else if (name == "height") {
                height = number_in(v, name, fn);
                if (height < 0.02 || height > kLargestSize) fail(fn, "\"height\" must be between 0.02 and 100000");
            } else if (name == "slope") {
                slope = number_in(v, name, fn);
                if (slope < 1 || slope > 89) fail(fn, "\"slope\" must be between 1 and 89 degrees");
            } else if (name == "stairs") {
                figure.stairs = number_in(v, name, fn);
                if (figure.stairs < 0 || figure.stairs > kLargestSize) fail(fn, "\"stairs\" must be 0 or more");
            } else if (name == "mass") {
                mass = mass_in(v, fn);
            } else if (name == "strength") {
                strength = number_in(v, name, fn);
                if (strength < 0 || strength > 1e12) fail(fn, "\"strength\" must be 0 or more");
            } else if (name == "gravity") {
                figure.gravity = factor_in(v, fn);
            } else if (name == "walk") {
                vector_in(v, figure.walk, name, fn);
            } else {
                fail(fn, "a figure has no option " + in_quotes(name));
            }
        }
    }
    if (height < 2 * radius) fail(fn, "\"height\" must be at least twice the \"radius\"");
    if (figure.stairs > height) fail(fn, "\"stairs\" cannot be higher than the figure");
    World& w = world();
    if (w.of_node.count(node)) fail(fn, "the node has a body already");
    if ((size_t)w.alive >= kMostBodies) fail(fn, "there are at most " + std::to_string(kMostBodies) + " bodies");

    const double straight = height / 2 - radius;
    JPH::RefConst<JPH::Shape> upright;
    if (straight > 1e-4) upright = new JPH::CapsuleShape((float)straight, (float)radius);
    else upright = new JPH::SphereShape((float)radius);
    JPH::RefConst<JPH::Shape> shape = new JPH::RotatedTranslatedShape(JPH::Vec3(0, (float)(height / 2), 0), JPH::Quat::sIdentity(), upright);

    JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
    settings->mShape = shape;
    settings->mInnerBodyShape = shape;
    settings->mInnerBodyLayer = Layers::kFigure;
    settings->mMaxSlopeAngle = (float)(slope * kPi / 180);
    settings->mMass = (float)mass;
    settings->mMaxStrength = (float)strength;
    settings->mBackFaceMode = JPH::EBackFaceMode::IgnoreBackFaces;
    settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -(float)radius);

    const Pose pose = place_of(node, fn);
    const int64_t handle = ++g_last_handle;
    figure.body = new JPH::CharacterVirtual(settings, rvec3_of(pose.position), JPH::Quat::sIdentity(), (JPH::uint64)handle, &w.system);
    if (figure.body->GetInnerBodyID().IsInvalid()) fail(fn, "the world has no room for another body");

    BodyRecord record;
    record.id = figure.body->GetInnerBodyID();
    record.node = node;
    record.motion = Motion::Figure;
    record.form = Form::Capsule;
    record.alive = true;
    g_bodies[handle] = record;
    w.figures[node] = figure;
    w.of_node[node] = handle;
    w.alive++;
    return handle;
}

// One step of a figure: over the ground it takes the ground's velocity and
// its walk, in the air it keeps its fall.
void walk_figure(World& w, Figure& f) {
    JPH::CharacterVirtual& c = *f.body;
    c.UpdateGroundVelocity();
    const JPH::Vec3 ground = c.GetGroundVelocity();
    const JPH::Vec3 now = c.GetLinearVelocity();
    const JPH::Vec3 walk((float)f.walk[0], 0, (float)f.walk[2]);
    const JPH::Vec3 gravity = vec3_of(w.gravity, f.gravity);
    const bool standing = c.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && now.GetY() - ground.GetY() < 0.1f;
    JPH::Vec3 next = standing ? ground + walk : JPH::Vec3(walk.GetX(), now.GetY(), walk.GetZ());
    next += gravity * (float)w.step;
    c.SetLinearVelocity(next);
    const JPH::RVec3 before = c.GetPosition();
    JPH::CharacterVirtual::ExtendedUpdateSettings update;
    update.mWalkStairsStepUp = JPH::Vec3(0, (float)f.stairs, 0);
    c.ExtendedUpdate((float)w.step, gravity, update, w.system.GetDefaultBroadPhaseLayerFilter(Layers::kMoving),
                     w.system.GetDefaultLayerFilter(Layers::kMoving), {}, {}, w.temp);
    const JPH::RVec3 after = c.GetPosition();
    for (int k = 0; k < 3; k++) f.moved[k] = ((double)after[k] - (double)before[k]) / w.step;
}

Value read_figure(World& w, const BodyRecord& b, const std::string& name, const char* fn) {
    const Figure& f = w.figures.at(b.node);
    const JPH::CharacterVirtual& c = *f.body;
    if (name == "position") {
        const JPH::RVec3 p = c.GetPosition();
        const double d[3] = {(double)p.GetX(), (double)p.GetY(), (double)p.GetZ()};
        return numbers(d, 3);
    }
    if (name == "velocity") return numbers(f.moved, 3);
    if (name == "walk") return numbers(f.walk, 3);
    if (name == "ground") {
        const JPH::CharacterBase::EGroundState state = c.GetGroundState();
        return Value::make_string(state == JPH::CharacterBase::EGroundState::OnGround ? "ground"
                                : state == JPH::CharacterBase::EGroundState::OnSteepGround ? "steep" : "air");
    }
    if (name == "standson") {
        const JPH::BodyID under = c.GetGroundBodyID();
        if (under.IsInvalid() || !c.IsSupported()) return Value::make_i64(0);
        const int64_t handle = (int64_t)w.system.GetBodyInterface().GetUserData(under);
        return Value::make_i64(g_bodies.count(handle) ? handle : 0);
    }
    if (name == "active") return Value::make_bool(true);
    if (name == "motion") return Value::make_string(motion_name(b.motion));
    if (name == "shape") return Value::make_string(form_name(b.form));
    if (name == "node") return Value::make_i64(b.node);
    if (name == "sensor") return Value::make_bool(false);
    if (name == "mass") return Value::make_f64(c.GetMass());
    if (name == "gravity") return Value::make_f64(f.gravity);
    fail(fn, "a figure has no property " + in_quotes(name));
}

void write_figure(World& w, BodyRecord& b, const std::string& name, const Value& v, const char* fn) {
    Figure& f = w.figures.at(b.node);
    if (name == "walk") {
        vector_in(v, f.walk, name, fn);
    } else if (name == "velocity") {
        double d[3];
        vector_in(v, d, name, fn);
        f.body->SetLinearVelocity(vec3_of(d));
        for (int k = 0; k < 3; k++) f.moved[k] = d[k];
    } else if (name == "gravity") {
        f.gravity = factor_in(v, fn);
    } else if (name == "mass") {
        f.body->SetMass((float)mass_in(v, fn));
    } else if (name == "position" || name == "motion" || name == "shape" || name == "node" || name == "sensor" || name == "ground" ||
               name == "standson" || name == "active") {
        fail(fn, in_quotes(name) + " cannot be written");
    } else {
        fail(fn, "a figure has no property " + in_quotes(name));
    }
}

int64_t advance(World& w, int64_t n, const char* fn) {
    JPH::BodyInterface& bodies = w.system.GetBodyInterface();
    for (auto entry = g_bodies.begin(); entry != g_bodies.end();) {
        BodyRecord& b = entry->second;
        if (!scene::find(b.node)) {
            drop_body(w, b);
            entry = g_bodies.erase(entry);
            continue;
        }
        ++entry;
        if (n == 0 || b.motion == Motion::Dynamic || b.motion == Motion::Figure) continue;
        const Pose pose = place_of(b.node, fn);
        if (b.motion == Motion::Static || b.sensor)
            bodies.SetPositionAndRotationWhenChanged(b.id, rvec3_of(pose.position), quat_of(pose.q), JPH::EActivation::DontActivate);
        else
            bodies.MoveKinematic(b.id, rvec3_of(pose.position), quat_of(pose.q), (float)(w.step * (double)n));
    }
    for (int64_t i = 0; i < n; i++) {
        for (auto& entry : g_bodies)
            if (entry.second.motion == Motion::Figure) walk_figure(w, w.figures.at(entry.second.node));
        const JPH::EPhysicsUpdateError error = w.system.Update((float)w.step, 1, &w.temp, &w.jobs);
        w.steps++;
        if (error != JPH::EPhysicsUpdateError::None) fail(fn, "too many bodies touch each other at once");
        std::vector<Touch>& fresh = w.touches.fresh;
        std::sort(fresh.begin(), fresh.end(), [](const Touch& a, const Touch& b) {
            if (a.sensor != b.sensor) return a.sensor < b.sensor;
            if (a.other != b.other) return a.other < b.other;
            return !a.enter && b.enter;
        });
        for (Touch& t : fresh) {
            auto sensor = g_bodies.find(t.sensor);
            auto other = g_bodies.find(t.other);
            t.sensor_node = sensor == g_bodies.end() ? 0 : sensor->second.node;
            t.other_node = other == g_bodies.end() ? 0 : other->second.node;
            t.step = w.steps;
            w.told.push_back(t);
        }
        fresh.clear();
    }
    if (n == 0) return 0;
    for (auto& entry : g_bodies) {
        const BodyRecord& b = entry.second;
        if (b.motion == Motion::Figure) {
            const JPH::RVec3 feet = w.figures.at(b.node).body->GetPosition();
            const double at[3] = {(double)feet.GetX(), (double)feet.GetY(), (double)feet.GetZ()};
            const double none[4] = {0, 0, 0, 1};
            put_node(b.node, at, none, false);
            continue;
        }
        if (b.motion != Motion::Dynamic) continue;
        JPH::RVec3 p;
        JPH::Quat q;
        bodies.GetPositionAndRotation(b.id, p, q);
        const double position[3] = {(double)p.GetX(), (double)p.GetY(), (double)p.GetZ()};
        const double turn[4] = {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
        put_node(b.node, position, turn);
    }
    return n;
}

JPH::Body* jolt_body(World& w, const BodyRecord& b) {
    return w.system.GetBodyLockInterfaceNoLock().TryGetBody(b.id);
}

Value read(World& w, const BodyRecord& b, const std::string& name, const char* fn) {
    if (b.motion == Motion::Figure) return read_figure(w, b, name, fn);
    JPH::BodyInterface& bodies = w.system.GetBodyInterface();
    if (name == "position") {
        const JPH::RVec3 p = bodies.GetPosition(b.id);
        const double d[3] = {(double)p.GetX(), (double)p.GetY(), (double)p.GetZ()};
        return numbers(d, 3);
    }
    if (name == "velocity") return numbers(bodies.GetLinearVelocity(b.id));
    if (name == "spin") return numbers(bodies.GetAngularVelocity(b.id), 180 / kPi);
    if (name == "friction") return Value::make_f64(bodies.GetFriction(b.id));
    if (name == "bounce") return Value::make_f64(bodies.GetRestitution(b.id));
    if (name == "active") return Value::make_bool(b.motion != Motion::Static && bodies.IsActive(b.id));
    if (name == "motion") return Value::make_string(motion_name(b.motion));
    if (name == "shape") return Value::make_string(form_name(b.form));
    if (name == "node") return Value::make_i64(b.node);
    if (name == "sensor") return Value::make_bool(b.sensor);
    const JPH::Body* body = jolt_body(w, b);
    const JPH::MotionProperties* moving = body && b.motion != Motion::Static ? body->GetMotionPropertiesUnchecked() : nullptr;
    if (name == "mass") {
        if (b.motion != Motion::Dynamic || !moving) return Value::make_f64(0);
        const float inverse = moving->GetInverseMassUnchecked();
        return Value::make_f64(inverse > 0 ? 1.0 / inverse : 0.0);
    }
    if (name == "damping") return Value::make_f64(moving ? moving->GetLinearDamping() : 0.0);
    if (name == "gravity") return Value::make_f64(moving ? moving->GetGravityFactor() : 0.0);
    fail(fn, "a body has no property " + in_quotes(name));
}

void write(World& w, BodyRecord& b, const std::string& name, const Value& v, const char* fn) {
    if (b.motion == Motion::Figure) {
        write_figure(w, b, name, v, fn);
        return;
    }
    JPH::BodyInterface& bodies = w.system.GetBodyInterface();
    if (name == "position" || name == "motion" || name == "shape" || name == "node" || name == "sensor")
        fail(fn, in_quotes(name) + " cannot be written");
    const bool moves = b.motion != Motion::Static;
    JPH::Body* body = jolt_body(w, b);
    JPH::MotionProperties* moving = body && moves ? body->GetMotionPropertiesUnchecked() : nullptr;
    if (name == "velocity" || name == "spin") {
        double d[3];
        vector_in(v, d, name, fn);
        if (!moves) fail(fn, "a static body has no " + in_quotes(name));
        if (name == "velocity") bodies.SetLinearVelocity(b.id, vec3_of(d));
        else bodies.SetAngularVelocity(b.id, vec3_of(d, kPi / 180));
        bodies.ActivateBody(b.id);
    } else if (name == "friction") {
        bodies.SetFriction(b.id, (float)friction_in(v, fn));
    } else if (name == "bounce") {
        bodies.SetRestitution(b.id, (float)share_in(v, name, fn));
    } else if (name == "damping") {
        const double d = share_in(v, name, fn);
        if (!moving) fail(fn, "a static body has no \"damping\"");
        moving->SetLinearDamping((float)d);
        moving->SetAngularDamping((float)d);
    } else if (name == "gravity") {
        const double d = factor_in(v, fn);
        if (!moving) fail(fn, "a static body has no \"gravity\"");
        moving->SetGravityFactor((float)d);
    } else if (name == "mass") {
        const double d = mass_in(v, fn);
        if (b.motion != Motion::Dynamic || !moving) fail(fn, "only a dynamic body has a \"mass\" to write");
        moving->ScaleToMass((float)d);
    } else if (name == "active") {
        if (v.type != ValueType::BOOLEAN) fail(fn, "\"active\" must be TRUE or FALSE");
        if (!moves) fail(fn, "a static body cannot be woken");
        if (v.to_bool()) bodies.ActivateBody(b.id);
        else bodies.DeactivateBody(b.id);
    } else {
        fail(fn, "a body has no property " + in_quotes(name));
    }
}

}  // namespace

void register_physics_builtins(VM& vm) {
    if (!g_vm) g_vm = &vm;
    vm.register_native("PHYSICS.WORLD", 0, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.WORLD";
        World& w = world();
        if (!args.empty()) {
            if (!is_map(args[0])) fail(fn, "the options must be a map");
            double gravity[3] = {w.gravity[0], w.gravity[1], w.gravity[2]};
            double step = w.step;
            for (auto& field : args[0].as_object()->fields) {
                if (field.first == "gravity") {
                    vector_in(field.second, gravity, field.first, fn);
                } else if (field.first == "step") {
                    step = number_in(field.second, field.first, fn);
                    if (step < 0.001 || step > 0.1) fail(fn, "\"step\" must be between 1/1000 and 1/10 second");
                } else if (field.first == "time" || field.first == "steps" || field.first == "bodies" || field.first == "active") {
                    fail(fn, in_quotes(field.first) + " cannot be written");
                } else {
                    fail(fn, "there is no option " + in_quotes(field.first));
                }
            }
            for (int k = 0; k < 3; k++) w.gravity[k] = gravity[k];
            w.step = step;
            w.system.SetGravity(vec3_of(gravity));
        }
        Value m = Value::make_object();
        m.as_object()->lower_keys = true;
        ObjectObj* fields = m.as_object();
        fields->set("gravity", numbers(w.gravity, 3));
        fields->set("step", Value::make_f64(w.step));
        fields->set("time", Value::make_f64(w.time));
        fields->set("steps", Value::make_i64(w.steps));
        fields->set("bodies", Value::make_i64(w.alive));
        fields->set("active", Value::make_i64((int64_t)w.system.GetNumActiveBodies(JPH::EBodyType::RigidBody)));
        return m;
    });

    vm.register_native("PHYSICS.BODY", 1, 2, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(make_body(args[0], args.size() >= 2 ? &args[1] : nullptr, "PHYSICS.BODY"));
    });

    vm.register_native("PHYSICS.FIGURE", 1, 2, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(make_figure(args[0], args.size() >= 2 ? &args[1] : nullptr, "PHYSICS.FIGURE"));
    });

    vm.register_native("PHYSICS.STEP", 0, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.STEP";
        if (g_telling) fail(fn, "a handler of a zone cannot step the world");
        World& w = world();
        int64_t made = 0;
        if (!args.empty()) {
            const int64_t n = whole_in(args[0], "the number of steps", fn);
            if (n < 0 || n > 100000) fail(fn, "the number of steps is between 0 and 100000");
            made = advance(w, n, fn);
            w.time += w.step * (double)made;
        } else {
            const double now = scene::clock_now();
            const double due = std::floor((now - w.time) / w.step + 1e-9);
            if (!(due > 0)) {
                if (now < w.time) w.time = now;
                made = advance(w, 0, fn);
            } else if (due > 240) {
                made = advance(w, 240, fn);
                w.time = now;
            } else {
                made = advance(w, (int64_t)due, fn);
                w.time += w.step * (double)made;
            }
        }
        // The handlers run after the steps, so they may make and free bodies.
        std::vector<Touch> told;
        told.swap(w.told);
        struct Telling {
            Telling() { g_telling = true; }
            ~Telling() { g_telling = false; }
        } telling;
        for (const Touch& t : told) {
            Value m = Value::make_object();
            m.as_object()->lower_keys = true;
            ObjectObj* fields = m.as_object();
            fields->set("sensor", Value::make_i64(t.sensor));
            fields->set("other", Value::make_i64(t.other));
            fields->set("sensornode", Value::make_i64(t.sensor_node));
            fields->set("othernode", Value::make_i64(t.other_node));
            fields->set("step", Value::make_i64(t.step));
            if (g_vm) g_vm->event_raise(t.enter ? "PHYSICS.ENTER" : "PHYSICS.LEAVE", {m});
        }
        return Value::make_i64(made);
    });

    vm.register_native("PHYSICS.TOUCHING", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.TOUCHING";
        World& w = world();
        const BodyRecord& b = body_at(args[0], fn);
        if (!b.sensor) fail(fn, "only a sensor knows what is inside it");
        const int64_t handle = whole_in(args[0], "a body handle", fn);
        std::vector<int64_t> others;
        for (auto& entry : w.touches.inside)
            if (entry.second.sensor == handle && g_bodies.count(entry.second.other)) others.push_back(entry.second.other);
        std::sort(others.begin(), others.end());
        Value arr = Value::make_array();
        for (int64_t other : others) arr.as_array()->elements.push_back(Value::make_i64(other));
        return arr;
    });

    vm.register_native("PHYSICS.GET", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.GET";
        World& w = world();
        const BodyRecord& b = body_at(args[0], fn);
        return read(w, b, text_in(args[1], "the property", fn), fn);
    });

    vm.register_native("PHYSICS.SET", 3, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.SET";
        World& w = world();
        BodyRecord& b = body_at(args[0], fn);
        write(w, b, text_in(args[1], "the property", fn), args[2], fn);
        return Value::make_none();
    });

    vm.register_native("PHYSICS.PUSH", 2, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.PUSH";
        World& w = world();
        const BodyRecord& b = body_at(args[0], fn);
        double impulse[3], point[3];
        vector_in(args[1], impulse, "the impulse", fn);
        if (args.size() >= 3) vector_in(args[2], point, "the point", fn);
        if (b.motion != Motion::Dynamic) fail(fn, "only a dynamic body can be pushed");
        JPH::BodyInterface& bodies = w.system.GetBodyInterface();
        if (args.size() >= 3) bodies.AddImpulse(b.id, vec3_of(impulse), rvec3_of(point));
        else bodies.AddImpulse(b.id, vec3_of(impulse));
        return Value::make_none();
    });

    vm.register_native("PHYSICS.SYNC", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.SYNC";
        World& w = world();
        const BodyRecord& b = body_at(args[0], fn);
        if (!scene::find(b.node)) fail(fn, "the node of the body was freed");
        const Pose pose = place_of(b.node, fn);
        if (b.motion == Motion::Figure) {
            w.figures.at(b.node).body->SetPosition(rvec3_of(pose.position));
            return Value::make_none();
        }
        w.system.GetBodyInterface().SetPositionAndRotation(
            b.id, rvec3_of(pose.position), quat_of(pose.q),
            b.motion == Motion::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
        return Value::make_none();
    });

    vm.register_native("PHYSICS.OF", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.OF";
        const int64_t node = whole_in(args[0], "a node handle", fn);
        const scene::Object* o = scene::find(node);
        if (!o || !scene::is_node(o->kind)) fail(fn, std::to_string(node) + " is not a node");
        World& w = world();
        auto found = w.of_node.find(node);
        return Value::make_i64(found == w.of_node.end() ? 0 : found->second);
    });

    vm.register_native("PHYSICS.FREE", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.FREE";
        World& w = world();
        drop_body(w, body_at(args[0], fn));
        g_bodies.erase(whole_in(args[0], "a body handle", fn));
        return Value::make_none();
    });

    vm.register_native("PHYSICS.RAY", 2, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.RAY";
        World& w = world();
        double from[3], to[3];
        vector_in(args[0], from, "the start", fn);
        vector_in(args[1], to, "the end", fn);
        JPH::BodyID skipped;
        if (args.size() >= 3) {
            const int64_t skip = whole_in(args[2], "a body handle", fn);
            if (skip != 0) skipped = body_at(args[2], fn).id;
        }
        const double along[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
        const double length = std::sqrt(along[0] * along[0] + along[1] * along[1] + along[2] * along[2]);
        if (!(length > 0)) fail(fn, "the start and the end are the same place");
        Value m = Value::make_object();
        m.as_object()->lower_keys = true;
        ObjectObj* fields = m.as_object();
        const JPH::RRayCast ray(rvec3_of(from), vec3_of(along));
        JPH::RayCastResult hit;
        RayFilter filter;
        filter.skipped = skipped;
        const bool found = w.system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, filter);
        const JPH::Body* body = found ? w.system.GetBodyLockInterfaceNoLock().TryGetBody(hit.mBodyID) : nullptr;
        auto record = body ? g_bodies.find((int64_t)body->GetUserData()) : g_bodies.end();
        if (record == g_bodies.end()) {
            fields->set("hit", Value::make_bool(false));
            return m;
        }
        const JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
        const JPH::Vec3 normal = body->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
        const double p[3] = {(double)point.GetX(), (double)point.GetY(), (double)point.GetZ()};
        fields->set("hit", Value::make_bool(true));
        fields->set("body", Value::make_i64(record->first));
        fields->set("node", Value::make_i64(record->second.node));
        fields->set("point", numbers(p, 3));
        fields->set("normal", numbers(normal));
        fields->set("distance", Value::make_f64(length * (double)hit.mFraction));
        fields->set("fraction", Value::make_f64((double)hit.mFraction));
        return m;
    });

    vm.register_native("PHYSICS.CLEAR", 0, 0, [](const std::vector<Value>&) -> Value {
        if (g_telling) fail("PHYSICS.CLEAR", "a handler of a zone cannot clear the world");
        world();
        g_bodies.clear();
        g_world.reset();
        world();
        return Value::make_none();
    });
}
#endif
