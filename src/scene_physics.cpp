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
#include <Jolt/Physics/Constraints/ConeConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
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
#include <set>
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
    std::vector<int64_t> joints;
};

// What PHYSICS.STEP tells the program: a body came into a sensor or left it,
// or a joint broke. For a joint, sensor and other are its two bodies.
struct Touch {
    bool enter = true;
    int64_t sensor = 0, other = 0;
    int64_t sensor_node = 0, other_node = 0;
    int64_t step = 0;
    int64_t joint = 0;
    double force = 0;
};

class Touches final : public JPH::ContactListener {
public:
    struct Inside {
        int64_t sensor = 0, other = 0;
        int count = 0;
    };
    std::unordered_map<uint64_t, Inside> inside;
    std::vector<Touch> fresh;
    // Pairs of bodies a joint keeps from colliding, with the count of such joints.
    std::unordered_map<uint64_t, int> apart;

    JPH::ValidateResult OnContactValidate(const JPH::Body& a, const JPH::Body& b, JPH::RVec3Arg, const JPH::CollideShapeResult&) override {
        if (!apart.empty() && apart.count(key_of(a.GetID(), b.GetID()))) return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
        return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
    }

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
    // Bodies that were made since the last flush and are not in the world yet.
    std::vector<JPH::BodyID> waiting;
    std::vector<JPH::BodyID> waiting_awake;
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
bool g_telling = false;

enum class Tie { Point, Fixed, Hinge, Slider, Cone, Distance, Spring };
enum class Drive { Off, Speed, Target };

const char* tie_name(Tie t) {
    switch (t) {
        case Tie::Point: return "point";
        case Tie::Fixed: return "fixed";
        case Tie::Hinge: return "hinge";
        case Tie::Slider: return "slider";
        case Tie::Cone: return "cone";
        case Tie::Distance: return "distance";
        default: return "spring";
    }
}

// A joint between body a and body b; b is 0 for the world. Inside Jolt b is
// the first body and a the second, so angles and ways count a against b.
struct JointRecord {
    JPH::Ref<JPH::TwoBodyConstraint> made;
    Tie kind = Tie::Point;
    int64_t a = 0, b = 0;
    double at_a[3] = {0, 0, 0};       // the anchor in the frame of a
    double at_b[3] = {0, 0, 0};       // the anchor in the frame of b
    double axis_a[3] = {0, 1, 0};     // the axis in the frame of a
    double low = 0, high = 0, length = 0;
    double frequency = 0, damping = 0;
    double speed = 0, target = 0, torque = 0;
    double breakforce = 0;
    Drive drive = Drive::Off;
    bool collide = false;
};

const size_t kMostJoints = 65536;

// The joints by their handles, which come from the count of the bodies.
std::map<int64_t, JointRecord> g_joints;
std::set<int64_t> g_breakable;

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

// A turn as the "rotation" of a node: degrees, applied as Rx * Ry * Rz.
void degrees_of(const double q[4], double deg[3]) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    const double sine = std::max(-1.0, std::min(1.0, 2 * (x * z + y * w)));
    double turn[3];
    turn[1] = std::asin(sine);
    if (std::fabs(sine) < 0.9999999) {
        turn[0] = std::atan2(-2 * (y * z - x * w), 1 - 2 * (x * x + y * y));
        turn[2] = std::atan2(-2 * (x * y - z * w), 1 - 2 * (y * y + z * z));
    } else {
        turn[0] = std::atan2(2 * (y * z + x * w), 1 - 2 * (x * x + z * z));
        turn[2] = 0;
    }
    for (int k = 0; k < 3; k++) {
        deg[k] = turn[k] * 180 / kPi;
        if (deg[k] <= -180 + 1e-9) deg[k] = 180;
        if (std::fabs(deg[k]) < 1e-12) deg[k] = 0;
    }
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
    scene::note_edit();
}

JPH::RVec3 rvec3_of(const double d[3]) { return JPH::RVec3((JPH::Real)d[0], (JPH::Real)d[1], (JPH::Real)d[2]); }
JPH::Quat quat_of(const double q[4]) {
    return JPH::Quat((float)q[0], (float)q[1], (float)q[2], (float)q[3]).Normalized();
}

// ── bodies ──────────────────────────────────────────────

BodyRecord& body_at(const Value& v, const char* fn) {
    const int64_t handle = whole_in(v, "a body handle", fn);
    auto found = g_bodies.find(handle);
    if (found == g_bodies.end())
        fail(fn, std::to_string(handle) + (g_joints.count(handle) ? " is a joint, not a body" : " is not a body"));
    return found->second;
}

// Puts the bodies made since the last flush into the world in one batch.
// They wake in the order they were made.
void flush(World& w) {
    if (w.waiting.empty()) return;
    JPH::BodyInterface& bodies = w.system.GetBodyInterface();
    if (w.waiting.size() == 1) {
        bodies.AddBody(w.waiting[0], JPH::EActivation::DontActivate);
    } else {
        std::vector<JPH::BodyID> batch = w.waiting;
        const JPH::BodyInterface::AddState state = bodies.AddBodiesPrepare(batch.data(), (int)batch.size());
        bodies.AddBodiesFinalize(batch.data(), (int)batch.size(), state, JPH::EActivation::DontActivate);
    }
    if (!w.waiting_awake.empty()) bodies.ActivateBodies(w.waiting_awake.data(), (int)w.waiting_awake.size());
    w.waiting.clear();
    w.waiting_awake.clear();
}

void wake(World& w, int64_t handle) {
    auto found = g_bodies.find(handle);
    if (found == g_bodies.end() || !found->second.alive || found->second.motion != Motion::Dynamic) return;
    w.system.GetBodyInterface().ActivateBody(found->second.id);
}

uint64_t pair_of(const JointRecord& j) {
    auto a = g_bodies.find(j.a);
    auto b = g_bodies.find(j.b);
    if (a == g_bodies.end() || b == g_bodies.end()) return 0;
    return Touches::key_of(a->second.id, b->second.id);
}

// Takes a joint out of the world and forgets its handle.
void drop_joint(World& w, int64_t handle) {
    auto found = g_joints.find(handle);
    if (found == g_joints.end()) return;
    JointRecord& j = found->second;
    w.system.RemoveConstraint(j.made);
    if (!j.collide && j.b != 0) {
        auto pair = w.touches.apart.find(pair_of(j));
        if (pair != w.touches.apart.end() && --pair->second <= 0) w.touches.apart.erase(pair);
    }
    for (int64_t end : {j.a, j.b}) {
        auto body = g_bodies.find(end);
        if (body == g_bodies.end()) continue;
        std::vector<int64_t>& list = body->second.joints;
        list.erase(std::remove(list.begin(), list.end(), handle), list.end());
        wake(w, end);
    }
    g_breakable.erase(handle);
    g_joints.erase(found);
}

void drop_body(World& w, BodyRecord& b) {
    if (!b.alive) return;
    const std::vector<int64_t> joints = b.joints;
    for (int64_t joint : joints) drop_joint(w, joint);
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
    bool sensor = false, has_motion = false, asleep = false;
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
        } else if (name == "asleep") {
            if (v.type != ValueType::BOOLEAN) fail(fn, in_quotes(name) + " must be TRUE or FALSE");
            o.asleep = v.to_bool();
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
    if (o.asleep && o.sensor) fail(fn, "a sensor does not sleep");
    if (o.asleep)
        for (int k = 0; k < 3; k++)
            if (o.velocity[k] != 0 || o.spin[k] != 0) fail(fn, "a body that is made asleep has no \"velocity\" and no \"spin\"");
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
    JPH::Body* created = w.system.GetBodyInterface().CreateBody(settings);
    if (!created) fail(fn, "the world has no room for another body");
    const JPH::BodyID id = created->GetID();
    w.waiting.push_back(id);
    if (!opt.asleep && (opt.motion != Motion::Static || opt.sensor)) w.waiting_awake.push_back(id);

    BodyRecord record;
    record.id = id;
    record.node = node;
    record.motion = opt.motion;
    record.form = opt.form;
    record.alive = true;
    record.sensor = opt.sensor;
    const int64_t handle = ++g_last_handle;
    created->SetUserData((JPH::uint64)handle);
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

double length_of(const double v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// The force with which a joint held its anchors together in the last step.
double force_of(const JointRecord& j, double step) {
    const JPH::TwoBodyConstraint* c = j.made;
    double impulse = 0;
    switch (j.kind) {
        case Tie::Point: impulse = static_cast<const JPH::PointConstraint*>(c)->GetTotalLambdaPosition().Length(); break;
        case Tie::Fixed: impulse = static_cast<const JPH::FixedConstraint*>(c)->GetTotalLambdaPosition().Length(); break;
        case Tie::Hinge: impulse = static_cast<const JPH::HingeConstraint*>(c)->GetTotalLambdaPosition().Length(); break;
        case Tie::Cone: impulse = static_cast<const JPH::ConeConstraint*>(c)->GetTotalLambdaPosition().Length(); break;
        case Tie::Slider: {
            const JPH::SliderConstraint* s = static_cast<const JPH::SliderConstraint*>(c);
            const JPH::Vector<2> across = s->GetTotalLambdaPosition();
            const double part[3] = {across[0], across[1], s->GetTotalLambdaPositionLimits()};
            impulse = length_of(part);
            break;
        }
        default: impulse = std::fabs(static_cast<const JPH::DistanceConstraint*>(c)->GetTotalLambdaPosition()); break;
    }
    const double force = impulse / step;
    return std::isfinite(force) ? force : 0;
}

// Takes the joints out that were held with more than their breaking force.
void break_joints(World& w) {
    std::vector<Touch> broken;
    for (int64_t handle : g_breakable) {
        const JointRecord& j = g_joints.at(handle);
        if (!j.made->IsActive()) continue;
        const double force = force_of(j, w.step);
        if (!(force > j.breakforce)) continue;
        Touch t;
        t.joint = handle;
        t.sensor = j.a;
        t.other = j.b;
        t.force = force;
        t.step = w.steps;
        auto a = g_bodies.find(j.a);
        auto b = g_bodies.find(j.b);
        t.sensor_node = a == g_bodies.end() ? 0 : a->second.node;
        t.other_node = b == g_bodies.end() ? 0 : b->second.node;
        broken.push_back(t);
    }
    for (const Touch& t : broken) {
        drop_joint(w, t.joint);
        w.told.push_back(t);
    }
}

int64_t advance(World& w, int64_t n, const char* fn) {
    flush(w);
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
        // The touches of a step that went wrong are told with that step, as the touches of any other step are.
        if (error != JPH::EPhysicsUpdateError::None) fail(fn, "too many bodies touch each other at once");
        if (!g_breakable.empty()) break_joints(w);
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

// ── joints ──────────────────────────────────────────────

void rotate(const double q[4], const double v[3], double out[3]) {
    const double t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
    out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
    out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

// Where a body is and how it is turned; the world (handle 0) is at the origin.
void frame_of(World& w, int64_t handle, double p[3], double q[4]) {
    p[0] = p[1] = p[2] = 0;
    q[0] = q[1] = q[2] = 0;
    q[3] = 1;
    auto found = g_bodies.find(handle);
    if (found == g_bodies.end()) return;
    JPH::RVec3 at;
    JPH::Quat turn;
    w.system.GetBodyInterface().GetPositionAndRotation(found->second.id, at, turn);
    p[0] = (double)at.GetX();
    p[1] = (double)at.GetY();
    p[2] = (double)at.GetZ();
    q[0] = turn.GetX();
    q[1] = turn.GetY();
    q[2] = turn.GetZ();
    q[3] = turn.GetW();
}

void to_world(World& w, int64_t handle, const double local[3], double out[3]) {
    double p[3], q[4];
    frame_of(w, handle, p, q);
    rotate(q, local, out);
    for (int k = 0; k < 3; k++) out[k] += p[k];
}

void to_local(World& w, int64_t handle, const double place[3], double out[3]) {
    double p[3], q[4];
    frame_of(w, handle, p, q);
    const double back[4] = {-q[0], -q[1], -q[2], q[3]};
    const double from[3] = {place[0] - p[0], place[1] - p[1], place[2] - p[2]};
    rotate(back, from, out);
}

bool tie_has(Tie kind, const std::string& name) {
    if (name == "breakforce") return true;
    if (name == "min") return kind == Tie::Hinge || kind == Tie::Slider || kind == Tie::Distance;
    if (name == "max") return kind == Tie::Hinge || kind == Tie::Slider || kind == Tie::Distance || kind == Tie::Cone;
    if (name == "length") return kind == Tie::Spring;
    if (name == "frequency" || name == "damping") return kind == Tie::Hinge || kind == Tie::Distance || kind == Tie::Spring;
    if (name == "speed" || name == "target" || name == "torque" || name == "motor" || name == "angle") return kind == Tie::Hinge;
    if (name == "axis") return kind == Tie::Hinge || kind == Tie::Slider || kind == Tie::Cone;
    if (name == "offset") return kind == Tie::Slider;
    if (name == "distance") return kind == Tie::Distance || kind == Tie::Spring;
    return false;
}

[[noreturn]] void fail_range(const char* fn, Tie kind, const std::string& name, const char* range) {
    fail(fn, in_quotes(name) + " of a " + tie_name(kind) + " joint is " + range);
}

// A number of a joint, as an option and as a written property.
double joint_number(Tie kind, const std::string& name, const Value& v, const char* fn) {
    if (!tie_has(kind, name)) fail(fn, std::string("a ") + tie_name(kind) + " joint has no " + in_quotes(name));
    const double d = number_in(v, name, fn);
    if (name == "min") {
        if (kind == Tie::Hinge && (d < -180 || d > 0)) fail_range(fn, kind, name, "from -180 to 0 degrees");
        if (kind == Tie::Slider && (d < -kLargestSize || d > 0)) fail_range(fn, kind, name, "from -100000 to 0");
        if (kind == Tie::Distance && (d < 0 || d > kLargestSize)) fail_range(fn, kind, name, "from 0 to 100000");
    } else if (name == "max") {
        if ((kind == Tie::Hinge || kind == Tie::Cone) && (d < 0 || d > 180)) fail_range(fn, kind, name, "from 0 to 180 degrees");
        if ((kind == Tie::Slider || kind == Tie::Distance) && (d < 0 || d > kLargestSize)) fail_range(fn, kind, name, "from 0 to 100000");
    } else if (name == "length") {
        if (d < 0 || d > kLargestSize) fail_range(fn, kind, name, "from 0 to 100000");
    } else if (name == "frequency") {
        if (d < 0 || d > 1000) fail_range(fn, kind, name, "from 0 to 1000");
        if (kind == Tie::Spring && !(d > 0)) fail_range(fn, kind, name, "above 0");
    } else if (name == "damping") {
        if (d < 0 || d > 100) fail_range(fn, kind, name, "from 0 to 100");
    } else if (name == "speed") {
        if (std::fabs(d) > 1e6) fail_range(fn, kind, name, "at most 1000000 degrees per second");
    } else if (name == "target") {
        if (d < -180 || d > 180) fail_range(fn, kind, name, "from -180 to 180 degrees");
    } else if (name == "torque") {
        if (!(d > 0) || d > 1e12) fail_range(fn, kind, name, "above 0");
    } else if (name == "breakforce") {
        if (d < 0 || d > 1e15) fail_range(fn, kind, name, "0 or more");
    }
    return d;
}

void set_limits(JointRecord& j) {
    JPH::TwoBodyConstraint* c = j.made;
    const float low = (float)j.low, high = (float)j.high;
    if (j.kind == Tie::Hinge)
        static_cast<JPH::HingeConstraint*>(c)->SetLimits(j.low <= -180 ? -JPH::JPH_PI : (float)(j.low * kPi / 180),
                                                         j.high >= 180 ? JPH::JPH_PI : (float)(j.high * kPi / 180));
    else if (j.kind == Tie::Slider) static_cast<JPH::SliderConstraint*>(c)->SetLimits(low, high);
    else if (j.kind == Tie::Distance) static_cast<JPH::DistanceConstraint*>(c)->SetDistance(low, high);
    else if (j.kind == Tie::Spring) static_cast<JPH::DistanceConstraint*>(c)->SetDistance((float)j.length, (float)j.length);
    else if (j.kind == Tie::Cone) static_cast<JPH::ConeConstraint*>(c)->SetHalfConeAngle((float)(j.high * kPi / 180));
}

// How hard the two bodies of a hinge are to turn against each other around
// its axis, the axis running through the anchor and not through their centres.
double hinge_inertia(World& w, const JointRecord& j) {
    double p[3], q[4], along[3], through[3];
    frame_of(w, j.a, p, q);
    rotate(q, j.axis_a, along);
    to_world(w, j.a, j.at_a, through);
    const JPH::Vec3 n = vec3_of(along).NormalizedOr(JPH::Vec3::sAxisY());
    double yielding = 0;
    for (int64_t end : {j.a, j.b}) {
        auto found = g_bodies.find(end);
        if (found == g_bodies.end() || found->second.motion != Motion::Dynamic) continue;
        const JPH::Body* body = w.system.GetBodyLockInterfaceNoLock().TryGetBody(found->second.id);
        if (!body) continue;
        const float around_centre = n.Dot(body->GetInverseInertia().Multiply3x3(n));
        const float inverse_mass = body->GetMotionPropertiesUnchecked()->GetInverseMassUnchecked();
        if (!(around_centre > 0) || !(inverse_mass > 0)) continue;
        const JPH::RVec3 centre = body->GetCenterOfMassPosition();
        const JPH::Vec3 arm((float)((double)centre.GetX() - through[0]), (float)((double)centre.GetY() - through[1]),
                            (float)((double)centre.GetZ() - through[2]));
        const double off_axis = (arm - n * arm.Dot(n)).LengthSq();
        yielding += 1.0 / (1.0 / around_centre + off_axis / inverse_mass);
    }
    return yielding > 0 ? 1.0 / yielding : 0;
}

void set_spring(World& w, JointRecord& j) {
    const JPH::SpringSettings spring(JPH::ESpringMode::FrequencyAndDamping, (float)j.frequency, (float)j.damping);
    if (j.kind == Tie::Hinge) {
        // The motor's spring as a stiffness, so that the frequency holds for a body that hangs off the axis too.
        const double inertia = hinge_inertia(w, j);
        const double pace = 2 * kPi * j.frequency;
        static_cast<JPH::HingeConstraint*>(j.made.GetPtr())->GetMotorSettings().mSpringSettings =
            JPH::SpringSettings(JPH::ESpringMode::StiffnessAndDamping, (float)std::min(inertia * pace * pace, 1e30),
                                (float)std::min(2 * j.damping * inertia * pace, 1e30));
    } else if (j.kind == Tie::Distance || j.kind == Tie::Spring)
        static_cast<JPH::DistanceConstraint*>(j.made.GetPtr())->SetLimitsSpringSettings(spring);
}

void set_motor(JointRecord& j) {
    if (j.kind != Tie::Hinge) return;
    JPH::HingeConstraint* hinge = static_cast<JPH::HingeConstraint*>(j.made.GetPtr());
    hinge->GetMotorSettings().SetTorqueLimit(j.torque > 0 ? (float)j.torque : FLT_MAX);
    hinge->SetTargetAngularVelocity((float)(j.speed * kPi / 180));
    hinge->SetTargetAngle((float)(j.target * kPi / 180));
    hinge->SetMotorState(j.drive == Drive::Speed ? JPH::EMotorState::Velocity
                         : j.drive == Drive::Target ? JPH::EMotorState::Position : JPH::EMotorState::Off);
}

// A body a joint can hold: not a figure and not a zone.
BodyRecord& joint_end(const Value& v, const char* fn) {
    BodyRecord& b = body_at(v, fn);
    if (b.motion == Motion::Figure) fail(fn, "a figure cannot carry a joint");
    if (b.sensor) fail(fn, "a sensor cannot carry a joint");
    return b;
}

int64_t make_joint(const std::vector<Value>& args, const char* fn) {
    World& w = world();
    const int64_t a = whole_in(args[0], "a body handle", fn);
    BodyRecord& first = joint_end(args[0], fn);
    const Value* map = nullptr;
    int64_t b = 0;
    if (args.size() == 2 && is_map(args[1])) {
        map = &args[1];
    } else {
        b = whole_in(args[1], "a body handle", fn);
        if (args.size() >= 3) map = &args[2];
    }
    BodyRecord* second = b != 0 ? &joint_end(args[1], fn) : nullptr;
    if (a == b) fail(fn, "a joint needs two different bodies");
    if (first.motion != Motion::Dynamic && (!second || second->motion != Motion::Dynamic))
        fail(fn, "one of the two bodies must be dynamic");
    if (g_joints.size() >= kMostJoints) fail(fn, "there are at most " + std::to_string(kMostJoints) + " joints");

    JointRecord j;
    j.a = a;
    j.b = b;
    bool has_anchor = false, has_anchorb = false, has_low = false, has_high = false, has_length = false;
    bool has_frequency = false, has_damping = false, has_speed = false, has_target = false;
    double anchor[3], anchorb[3], axis[3] = {0, 1, 0};
    if (map) {
        if (!is_map(*map)) fail(fn, "the options must be a map");
        const ObjectObj* fields = map->as_object();
        for (auto& field : fields->fields) {
            if (field.first != "kind") continue;
            const std::string s = text_in(field.second, field.first, fn);
            if (s == "point") j.kind = Tie::Point;
            else if (s == "fixed") j.kind = Tie::Fixed;
            else if (s == "hinge") j.kind = Tie::Hinge;
            else if (s == "slider") j.kind = Tie::Slider;
            else if (s == "cone") j.kind = Tie::Cone;
            else if (s == "distance") j.kind = Tie::Distance;
            else if (s == "spring") j.kind = Tie::Spring;
            else fail(fn, "there is no kind " + in_quotes(s) + "; there are point, fixed, hinge, slider, cone, distance and spring");
        }
        for (auto& field : fields->fields) {
            const std::string& name = field.first;
            const Value& v = field.second;
            if (name == "kind") continue;
            if (name == "anchor") {
                vector_in(v, anchor, name, fn);
                has_anchor = true;
            } else if (name == "anchorb") {
                if (j.kind != Tie::Distance && j.kind != Tie::Spring)
                    fail(fn, std::string("a ") + tie_name(j.kind) + " joint has one \"anchor\" and no \"anchorb\"");
                vector_in(v, anchorb, name, fn);
                has_anchorb = true;
            } else if (name == "axis") {
                if (!tie_has(j.kind, name)) fail(fn, std::string("a ") + tie_name(j.kind) + " joint has no \"axis\"");
                vector_in(v, axis, name, fn);
            } else if (name == "collide") {
                if (v.type != ValueType::BOOLEAN) fail(fn, in_quotes(name) + " must be TRUE or FALSE");
                j.collide = v.to_bool();
            } else if (name == "min") {
                j.low = joint_number(j.kind, name, v, fn);
                has_low = true;
            } else if (name == "max") {
                j.high = joint_number(j.kind, name, v, fn);
                has_high = true;
            } else if (name == "length") {
                j.length = joint_number(j.kind, name, v, fn);
                has_length = true;
            } else if (name == "frequency") {
                j.frequency = joint_number(j.kind, name, v, fn);
                has_frequency = true;
            } else if (name == "damping") {
                j.damping = joint_number(j.kind, name, v, fn);
                has_damping = true;
            } else if (name == "speed") {
                j.speed = joint_number(j.kind, name, v, fn);
                has_speed = true;
            } else if (name == "target") {
                j.target = joint_number(j.kind, name, v, fn);
                has_target = true;
            } else if (name == "torque") {
                j.torque = joint_number(j.kind, name, v, fn);
            } else if (name == "breakforce") {
                j.breakforce = joint_number(j.kind, name, v, fn);
            } else {
                fail(fn, "there is no option " + in_quotes(name));
            }
        }
    }
    if (has_speed && has_target) fail(fn, "a motor has a \"speed\" or a \"target\", not both");
    const double axis_length = length_of(axis);
    if (!(axis_length > 1e-9)) fail(fn, "\"axis\" has no length");
    for (int k = 0; k < 3; k++) axis[k] /= axis_length;

    const bool two_anchors = j.kind == Tie::Distance || j.kind == Tie::Spring;
    double origin[3], turn[4];
    if (!has_anchor) {
        frame_of(w, a, origin, turn);
        for (int k = 0; k < 3; k++) anchor[k] = origin[k];
    }
    if (!two_anchors) {
        for (int k = 0; k < 3; k++) anchorb[k] = anchor[k];
    } else if (!has_anchorb) {
        if (b == 0) fail(fn, std::string("a ") + tie_name(j.kind) + " joint to the world needs \"anchorb\"");
        frame_of(w, b, origin, turn);
        for (int k = 0; k < 3; k++) anchorb[k] = origin[k];
    }
    for (int k = 0; k < 3; k++)
        if (std::fabs(anchor[k]) > kFarthest || std::fabs(anchorb[k]) > kFarthest) fail(fn, "an anchor lies within 1000000 of the origin");
    const double between[3] = {anchorb[0] - anchor[0], anchorb[1] - anchor[1], anchorb[2] - anchor[2]};
    const double apart_now = length_of(between);
    if (two_anchors && apart_now > kLargestSize) fail(fn, "the anchors are at most 100000 apart");

    if (j.kind == Tie::Hinge) {
        if (!has_low) j.low = -180;
        if (!has_high) j.high = 180;
        if (!has_frequency) j.frequency = 2;
        if (!has_damping) j.damping = 1;
        j.drive = has_speed ? Drive::Speed : has_target ? Drive::Target : Drive::Off;
    } else if (j.kind == Tie::Slider) {
        if (!has_low) j.low = -kLargestSize;
        if (!has_high) j.high = kLargestSize;
    } else if (j.kind == Tie::Distance) {
        if (!has_low) j.low = apart_now;
        if (!has_high) j.high = apart_now;
    } else if (j.kind == Tie::Cone) {
        if (!has_high) j.high = 45;
    } else if (j.kind == Tie::Spring) {
        if (!has_length) j.length = apart_now;
        if (!has_frequency) j.frequency = 2;
        if (!has_damping) j.damping = 0.1;
    }
    if (j.low > j.high) fail(fn, "\"min\" is above \"max\"");

    const JPH::BodyLockInterface& locks = w.system.GetBodyLockInterfaceNoLock();
    JPH::Body* body_a = locks.TryGetBody(first.id);
    JPH::Body* body_b = second ? locks.TryGetBody(second->id) : &JPH::Body::sFixedToWorld;
    if (!body_a || !body_b) fail(fn, "a body of the joint is gone");
    const JPH::RVec3 at_a = rvec3_of(anchor), at_b = rvec3_of(anchorb);
    const JPH::Vec3 along = vec3_of(axis).Normalized();
    const JPH::Vec3 across = along.GetNormalizedPerpendicular();
    if (j.kind == Tie::Point) {
        JPH::PointConstraintSettings s;
        s.mPoint1 = s.mPoint2 = at_a;
        j.made = s.Create(*body_b, *body_a);
    } else if (j.kind == Tie::Fixed) {
        JPH::FixedConstraintSettings s;
        s.mPoint1 = s.mPoint2 = at_a;
        j.made = s.Create(*body_b, *body_a);
    } else if (j.kind == Tie::Hinge) {
        JPH::HingeConstraintSettings s;
        s.mPoint1 = s.mPoint2 = at_a;
        s.mHingeAxis1 = s.mHingeAxis2 = along;
        s.mNormalAxis1 = s.mNormalAxis2 = across;
        j.made = s.Create(*body_b, *body_a);
    } else if (j.kind == Tie::Slider) {
        JPH::SliderConstraintSettings s;
        s.mPoint1 = s.mPoint2 = at_a;
        s.mSliderAxis1 = s.mSliderAxis2 = along;
        s.mNormalAxis1 = s.mNormalAxis2 = across;
        j.made = s.Create(*body_b, *body_a);
    } else if (j.kind == Tie::Cone) {
        JPH::ConeConstraintSettings s;
        s.mPoint1 = s.mPoint2 = at_a;
        s.mTwistAxis1 = s.mTwistAxis2 = along;
        j.made = s.Create(*body_b, *body_a);
    } else {
        JPH::DistanceConstraintSettings s;
        s.mPoint1 = at_b;
        s.mPoint2 = at_a;
        j.made = s.Create(*body_b, *body_a);
    }
    if (!j.made) fail(fn, "the joint cannot be made");
    to_local(w, a, anchor, j.at_a);
    to_local(w, b, anchorb, j.at_b);
    frame_of(w, a, origin, turn);
    const double back[4] = {-turn[0], -turn[1], -turn[2], turn[3]};
    rotate(back, axis, j.axis_a);
    set_limits(j);
    set_spring(w, j);
    set_motor(j);

    w.system.AddConstraint(j.made);
    const int64_t handle = ++g_last_handle;
    if (!j.collide && b != 0) w.touches.apart[pair_of(j)]++;
    first.joints.push_back(handle);
    if (second) second->joints.push_back(handle);
    if (j.breakforce > 0) g_breakable.insert(handle);
    g_joints[handle] = j;
    return handle;
}

Value read_joint(World& w, const JointRecord& j, const std::string& name, const char* fn) {
    if (name == "kind") return Value::make_string(tie_name(j.kind));
    if (name == "a") return Value::make_i64(j.a);
    if (name == "b") return Value::make_i64(j.b);
    if (name == "collide") return Value::make_bool(j.collide);
    if (name == "force") return Value::make_f64(force_of(j, w.step));
    double at[3], other[3];
    to_world(w, j.a, j.at_a, at);
    to_world(w, j.b, j.at_b, other);
    if (name == "anchor") return numbers(at, 3);
    if (name == "anchorb") return numbers(other, 3);
    if (!tie_has(j.kind, name)) {
        static const char* const known[] = {"min", "max", "length", "frequency", "damping", "speed", "target", "torque",
                                            "motor", "angle", "axis", "offset", "distance"};
        for (const char* k : known)
            if (name == k) fail(fn, std::string("a ") + tie_name(j.kind) + " joint has no " + in_quotes(name));
        fail(fn, "a joint has no property " + in_quotes(name));
    }
    if (name == "axis") {
        double p[3], q[4], out[3];
        frame_of(w, j.a, p, q);
        rotate(q, j.axis_a, out);
        return numbers(out, 3);
    }
    if (name == "angle") return Value::make_f64(static_cast<const JPH::HingeConstraint*>(j.made.GetPtr())->GetCurrentAngle() * 180 / kPi);
    if (name == "offset") return Value::make_f64(static_cast<const JPH::SliderConstraint*>(j.made.GetPtr())->GetCurrentPosition());
    if (name == "distance") {
        const double between[3] = {other[0] - at[0], other[1] - at[1], other[2] - at[2]};
        return Value::make_f64(length_of(between));
    }
    if (name == "motor") return Value::make_string(j.drive == Drive::Speed ? "speed" : j.drive == Drive::Target ? "target" : "off");
    if (name == "min") return Value::make_f64(j.low);
    if (name == "max") return Value::make_f64(j.high);
    if (name == "length") return Value::make_f64(j.length);
    if (name == "frequency") return Value::make_f64(j.frequency);
    if (name == "damping") return Value::make_f64(j.damping);
    if (name == "speed") return Value::make_f64(j.speed);
    if (name == "target") return Value::make_f64(j.target);
    if (name == "torque") return Value::make_f64(j.torque);
    return Value::make_f64(j.breakforce);
}

void write_joint(World& w, int64_t handle, JointRecord& j, const std::string& name, const Value& v, const char* fn) {
    if (name == "kind" || name == "a" || name == "b" || name == "collide" || name == "force" || name == "anchor" || name == "anchorb" ||
        name == "axis" || name == "angle" || name == "offset" || name == "distance")
        fail(fn, in_quotes(name) + " of a joint cannot be written");
    if (name == "motor") {
        if (j.kind != Tie::Hinge) fail(fn, std::string("a ") + tie_name(j.kind) + " joint has no motor");
        if (text_in(v, name, fn) != "off") fail(fn, "\"motor\" is written as \"off\"; writing \"speed\" or \"target\" starts a motor");
        j.drive = Drive::Off;
    } else if (name == "min" || name == "max" || name == "length" || name == "frequency" || name == "damping" || name == "speed" ||
               name == "target" || name == "torque" || name == "breakforce") {
        const double d = joint_number(j.kind, name, v, fn);
        if ((name == "min" && d > j.high) || (name == "max" && d < j.low)) fail(fn, "\"min\" is above \"max\"");
        if (name == "min") j.low = d;
        else if (name == "max") j.high = d;
        else if (name == "length") j.length = d;
        else if (name == "frequency") j.frequency = d;
        else if (name == "damping") j.damping = d;
        else if (name == "torque") j.torque = d;
        else if (name == "breakforce") j.breakforce = d;
        else if (name == "speed") {
            j.speed = d;
            j.drive = Drive::Speed;
        } else {
            j.target = d;
            j.drive = Drive::Target;
        }
        if (name == "breakforce") {
            if (d > 0) g_breakable.insert(handle);
            else g_breakable.erase(handle);
        }
    } else {
        fail(fn, "a joint has no property " + in_quotes(name));
    }
    set_limits(j);
    set_spring(w, j);
    set_motor(j);
    wake(w, j.a);
    wake(w, j.b);
}

// The world with every body that was made in it.
World& settled() {
    World& w = world();
    flush(w);
    return w;
}

}  // namespace

void register_physics_builtins(VM& vm) {
    VM* self = &vm;
    vm.register_native("PHYSICS.WORLD", 0, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.WORLD";
        World& w = settled();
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
                } else if (field.first == "time" || field.first == "steps" || field.first == "bodies" || field.first == "joints" ||
                           field.first == "active") {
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
        fields->set("joints", Value::make_i64((int64_t)g_joints.size()));
        fields->set("active", Value::make_i64((int64_t)w.system.GetNumActiveBodies(JPH::EBodyType::RigidBody)));
        return m;
    });

    vm.register_native("PHYSICS.BODY", 1, 2, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(make_body(args[0], args.size() >= 2 ? &args[1] : nullptr, "PHYSICS.BODY"));
    });

    vm.register_native("PHYSICS.JOINT", 2, 3, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(make_joint(args, "PHYSICS.JOINT"));
    });

    vm.register_native("PHYSICS.FIGURE", 1, 2, [](const std::vector<Value>& args) -> Value {
        settled();
        return Value::make_i64(make_figure(args[0], args.size() >= 2 ? &args[1] : nullptr, "PHYSICS.FIGURE"));
    });

    vm.register_native("PHYSICS.STEP", 0, 1, [self](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.STEP";
        if (g_telling) fail(fn, "a handler of an event cannot step the world");
        World& w = settled();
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
            if (t.joint != 0) {
                fields->set("joint", Value::make_i64(t.joint));
                fields->set("a", Value::make_i64(t.sensor));
                fields->set("b", Value::make_i64(t.other));
                fields->set("anode", Value::make_i64(t.sensor_node));
                fields->set("bnode", Value::make_i64(t.other_node));
                fields->set("force", Value::make_f64(t.force));
                fields->set("step", Value::make_i64(t.step));
                self->event_raise("PHYSICS.BREAK", {m});
                continue;
            }
            fields->set("sensor", Value::make_i64(t.sensor));
            fields->set("other", Value::make_i64(t.other));
            fields->set("sensornode", Value::make_i64(t.sensor_node));
            fields->set("othernode", Value::make_i64(t.other_node));
            fields->set("step", Value::make_i64(t.step));
            self->event_raise(t.enter ? "PHYSICS.ENTER" : "PHYSICS.LEAVE", {m});
        }
        return Value::make_i64(made);
    });

    vm.register_native("PHYSICS.TOUCHING", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.TOUCHING";
        World& w = settled();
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

    // One row for each body, as "instances" of a mesh takes it.
    vm.register_native("PHYSICS.PLACES", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.PLACES";
        settled();
        const Value& list = args[0];
        const bool numeric = list.type == ValueType::TENSOR && list.as_tensor();
        if (!numeric && list.type != ValueType::ARRAY) fail(fn, "\"bodies\" must be an array of body handles");
        const size_t count = numeric ? list.as_tensor()->data.size() : list.as_array()->elements.size();
        Value rows = Value::make_array();
        rows.as_array()->elements.reserve(count);
        std::string at = std::string(fn) + ": bodies[";
        const size_t stem = at.size();
        for (size_t i = 0; i < count; i++) {
            at.resize(stem);
            at += std::to_string(i);
            at += ']';
            const BodyRecord& b = numeric ? body_at(Value::make_f64(list.as_tensor()->data[i]), at.c_str())
                                          : body_at(list.as_array()->elements[i], at.c_str());
            if (!scene::find(b.node)) fail(at.c_str(), "the node of the body was freed");
            const Pose pose = world_pose(b.node);
            double row[9];
            for (int k = 0; k < 3; k++) {
                row[k] = pose.position[k];
                row[6 + k] = pose.scale[k];
            }
            degrees_of(pose.q, row + 3);
            rows.as_array()->elements.push_back(numbers(row, 9));
        }
        return rows;
    });

    vm.register_native("PHYSICS.GET", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.GET";
        World& w = settled();
        auto joint = g_joints.find(whole_in(args[0], "a body handle", fn));
        if (joint != g_joints.end()) return read_joint(w, joint->second, text_in(args[1], "the property", fn), fn);
        const BodyRecord& b = body_at(args[0], fn);
        return read(w, b, text_in(args[1], "the property", fn), fn);
    });

    vm.register_native("PHYSICS.SET", 3, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.SET";
        World& w = settled();
        auto joint = g_joints.find(whole_in(args[0], "a body handle", fn));
        if (joint != g_joints.end()) {
            write_joint(w, joint->first, joint->second, text_in(args[1], "the property", fn), args[2], fn);
            return Value::make_none();
        }
        BodyRecord& b = body_at(args[0], fn);
        write(w, b, text_in(args[1], "the property", fn), args[2], fn);
        return Value::make_none();
    });

    vm.register_native("PHYSICS.PUSH", 2, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.PUSH";
        World& w = settled();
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
        World& w = settled();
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
        World& w = settled();
        const int64_t joint = whole_in(args[0], "a body handle", fn);
        if (g_joints.count(joint)) {
            drop_joint(w, joint);
            return Value::make_none();
        }
        drop_body(w, body_at(args[0], fn));
        g_bodies.erase(whole_in(args[0], "a body handle", fn));
        return Value::make_none();
    });

    vm.register_native("PHYSICS.RAY", 2, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "PHYSICS.RAY";
        World& w = settled();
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
        if (g_telling) fail("PHYSICS.CLEAR", "a handler of an event cannot clear the world");
        world();
        g_joints.clear();
        g_breakable.clear();
        g_bodies.clear();
        g_world.reset();
        world();
        return Value::make_none();
    });
}
#endif
