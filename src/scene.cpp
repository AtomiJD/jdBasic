#ifdef OPENGL
#include "vm.h"
#include "errors.h"
#include "scene.h"
#include "scene_core.h"
#include "scene_file.h"
#include "scene_model.h"
#include "scene_gl.h"
#include "scene_pick.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

// The VM side of SCENE.*: turns Values into scene::Prop and back. The graph
// lives in scene_core.cpp, the drawing in scene_gl.cpp.

namespace {

bool is_number(const Value& v) {
    switch (v.type) {
        case ValueType::BYTE: case ValueType::INT16: case ValueType::INT32: case ValueType::INT64:
        case ValueType::FLOAT16: case ValueType::FLOAT32: case ValueType::FLOAT64:
            return true;
        default:
            return false;
    }
}

scene::Prop prop_of(const Value& v) {
    scene::Prop p;
    if (is_number(v)) {
        p.type = scene::Prop::Number;
        p.number = v.to_double();
    } else if (v.type == ValueType::BOOLEAN) {
        p.type = scene::Prop::Boolean;
        p.flag = v.to_bool();
    } else if (v.type == ValueType::STRING) {
        p.type = scene::Prop::Text;
        p.text = v.as_string() ? v.as_string()->data : "";
    } else if (v.type == ValueType::TENSOR && v.as_tensor()) {
        p.type = scene::Prop::Vector;
        p.vector = v.as_tensor()->data;
    } else if (v.type == ValueType::ARRAY && v.as_array()) {
        p.type = scene::Prop::Vector;
        for (auto& e : v.as_array()->elements) {
            if (!is_number(e)) { p.type = scene::Prop::Other; p.vector.clear(); break; }
            p.vector.push_back(e.to_double());
        }
    }
    return p;
}

// "instances" and "instancecolors" are also given as an array of arrays.
scene::Prop prop_for(const std::string& name, const Value& v, const char* fn) {
    const bool listed = (name == "instances" || name == "instancecolors") && v.type == ValueType::ARRAY &&
                        v.as_array() && !v.as_array()->elements.empty() && !is_number(v.as_array()->elements[0]);
    if (!listed) return prop_of(v);
    const size_t each = name == "instances" ? 9 : 3;
    scene::Prop out;
    out.type = scene::Prop::Vector;
    for (auto& e : v.as_array()->elements) {
        const scene::Prop inner = prop_of(e);
        if (inner.type != scene::Prop::Vector || inner.vector.size() != each)
            throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": \"" + name + "\" needs " + std::to_string(each) +
                                                  " numbers for each instance");
        out.vector.insert(out.vector.end(), inner.vector.begin(), inner.vector.end());
    }
    return out;
}

Value value_of(const scene::Prop& p) {
    switch (p.type) {
        case scene::Prop::Number:  return Value::make_f64(p.number);
        case scene::Prop::Boolean: return Value::make_bool(p.flag);
        case scene::Prop::Text:    return Value::make_string(p.text);
        case scene::Prop::Handle:  return Value::make_i64(p.handle);
        case scene::Prop::Vector: {
            Value arr = Value::make_array();
            for (double d : p.vector) arr.as_array()->elements.push_back(Value::make_f64(d));
            return arr;
        }
        case scene::Prop::Handles: {
            Value arr = Value::make_array();
            for (int64_t h : p.handles) arr.as_array()->elements.push_back(Value::make_i64(h));
            return arr;
        }
        default:
            return Value::make_none();
    }
}

int64_t handle_arg(const Value& v, const char* fn) {
    if (!is_number(v))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": a handle is a number");
    double n = v.to_double();
    if (!std::isfinite(n) || !(std::fabs(n) <= 9e15) || n != std::floor(n))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": a handle is a whole number");
    return (int64_t)n;
}

Value new_map() {
    Value m = Value::make_object();
    m.as_object()->lower_keys = true;
    return m;
}

Value numbers(const double* d, size_t n) {
    Value arr = Value::make_array();
    for (size_t i = 0; i < n; i++) arr.as_array()->elements.push_back(Value::make_f64(d[i]));
    return arr;
}

void put_own_properties(Value& into, int64_t handle, const char* fn) {
    for (const std::string& p : scene::own_properties(scene::find(handle)->kind))
        into.as_object()->set(p, value_of(scene::get(handle, p, fn)));
}

// A geometry or material as SCENE.DUMP shows it, or the number 0 for none.
Value dump_part(int64_t handle, const char* fn) {
    const scene::Object* o = scene::find(handle);
    if (!o) return Value::make_i64(0);
    Value m = new_map();
    m.as_object()->set("handle", Value::make_i64(handle));
    m.as_object()->set("kind", Value::make_string(scene::kind_name(o->kind)));
    put_own_properties(m, handle, fn);
    return m;
}

// One node without its children.
Value dump_node(int64_t handle, const char* fn) {
    const scene::Object& o = *scene::find(handle);
    Value m = new_map();
    ObjectObj* fields = m.as_object();
    fields->set("handle", Value::make_i64(handle));
    fields->set("kind", Value::make_string(scene::kind_name(o.kind)));
    fields->set("name", Value::make_string(o.name));
    fields->set("path", Value::make_string(scene::path_of(handle)));
    fields->set("visible", Value::make_bool(o.visible));
    fields->set("position", numbers(o.position, 3));
    fields->set("rotation", value_of(scene::get(handle, "rotation", fn)));
    fields->set("scale", numbers(o.scale, 3));
    double world[16];
    scene::world_matrix(handle, world);
    fields->set("worldposition", numbers(world + 12, 3));
    double lo[3], hi[3];
    if (scene::world_bounds(handle, lo, hi)) {
        const double box[6] = {lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]};
        fields->set("bounds", numbers(box, 6));
    } else {
        fields->set("bounds", Value::make_array());
    }
    put_own_properties(m, handle, fn);
    if (o.kind == scene::Kind::Mesh) {
        fields->set("geometry", dump_part(o.geometry, fn));
        fields->set("material", dump_part(o.material, fn));
    }
    return m;
}

// What reads the nested maps (printing, JSON, the bridge) recurses, so the
// dump stops at a depth those can take.
const int kDeepestDump = 200;

// The node and everything below it. The tree is walked without recursion:
// a node comes before its children in the list, so going through the list
// backwards finishes every child before its parent.
Value dump_tree(int64_t root, const char* fn) {
    const scene::Object& top = scene::object_at(root, fn);
    if (!scene::is_node(top.kind))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the argument must be a node, " +
                                              std::to_string(root) + " is a \"" + scene::kind_name(top.kind) + "\"");
    struct Entry { int64_t handle; size_t parent; int depth; std::vector<Value> kids; };
    std::vector<Entry> list;
    list.push_back({root, 0, 1, {}});
    for (size_t i = 0; i < list.size(); i++) {
        const scene::Object* o = scene::find(list[i].handle);
        if (list[i].depth >= kDeepestDump && !o->children.empty())
            throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the tree below " + std::to_string(root) +
                                                  " is more than " + std::to_string(kDeepestDump) + " levels deep");
        for (int64_t kid : o->children)
            if (scene::find(kid)) list.push_back({kid, i, list[i].depth + 1, {}});
    }
    Value result;
    for (size_t i = list.size(); i-- > 0;) {
        Value node = dump_node(list[i].handle, fn);
        Value kids = Value::make_array();
        for (auto it = list[i].kids.rbegin(); it != list[i].kids.rend(); ++it)
            kids.as_array()->elements.push_back(*it);
        node.as_object()->set("children", kids);
        if (i == 0) result = node;
        else list[list[i].parent].kids.push_back(node);
    }
    return result;
}

int size_arg(const Value& v, int lowest, int highest, const char* fn, const char* what) {
    double n = is_number(v) ? v.to_double() : 0;
    if (!is_number(v) || !std::isfinite(n) || n < lowest || n > highest || n != std::floor(n))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what + " must be a whole number from " +
                                              std::to_string(lowest) + " to " + std::to_string(highest));
    return (int)n;
}

std::string text_arg(const Value& v, const char* fn, const char* what) {
    if (v.type != ValueType::STRING || !v.as_string())
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what + " must be a string");
    return v.as_string()->data;
}

double number_arg(const Value& v, const char* fn, const char* what) {
    if (!is_number(v) || !std::isfinite(v.to_double()))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what + " must be a finite number");
    return v.to_double();
}

void triple_arg(const Value& v, double out[3], const char* fn, const char* what) {
    const scene::Prop p = prop_of(v);
    if (p.type != scene::Prop::Vector || p.vector.size() != 3 || !std::isfinite(p.vector[0]) ||
        !std::isfinite(p.vector[1]) || !std::isfinite(p.vector[2]))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what + " needs 3 finite numbers");
    for (int i = 0; i < 3; i++) out[i] = p.vector[i];
}

// The far end of a ray: a number above 0, or none.
double far_arg(const std::vector<Value>& args, size_t at, const char* fn) {
    if (args.size() <= at) return std::numeric_limits<double>::infinity();
    if (!is_number(args[at]) || !(args[at].to_double() > 0) || std::isnan(args[at].to_double()))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": far must be a number above 0");
    return args[at].to_double();
}

Value hit_map(bool found, const scene::Hit& h, const scene::Ray& ray, bool with_far) {
    Value m = new_map();
    ObjectObj* fields = m.as_object();
    fields->set("node", Value::make_i64(found ? h.node : 0));
    fields->set("path", Value::make_string(found ? scene::path_of(h.node) : ""));
    fields->set("distance", Value::make_f64(found ? h.distance : -1.0));
    fields->set("point", found ? numbers(h.point, 3) : Value::make_array());
    fields->set("normal", found ? numbers(h.normal, 3) : Value::make_array());
    fields->set("triangle", Value::make_i64(found ? h.triangle : -1));
    fields->set("uv", found ? numbers(h.uv, 2) : Value::make_array());
    fields->set("instance", Value::make_i64(found ? h.instance : -1));
    fields->set("origin", numbers(ray.origin, 3));
    fields->set("direction", numbers(ray.direction, 3));
    if (with_far) fields->set("far", Value::make_f64(ray.reach));
    return m;
}

}  // namespace

void register_scene_builtins(VM& vm) {
    scene::install_backend();

    vm.register_native("SCENE.CREATE", 1, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.CREATE";
        bool is_map = args.size() >= 2 && args[1].type == ValueType::OBJECT;
#ifdef COM
        if (is_map && args[1].is_com()) is_map = false;
#endif
        if (args.size() >= 2 && !is_map)
            throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the properties must be a map");
        int64_t h = scene::create(text_arg(args[0], fn, "the kind"), fn);
        if (args.size() >= 2) {
            try {
                // The other arrays of a "geometry" are measured against its vertices.
                auto& fields = args[1].as_object()->fields;
                for (auto& field : fields)
                    if (field.first == "positions") scene::set(h, field.first, prop_of(field.second), fn);
                for (auto& field : fields)
                    if (field.first != "positions") scene::set(h, field.first, prop_for(field.first, field.second, fn), fn);
            } catch (...) {
                scene::free_object(h, fn);
                throw;
            }
        }
        return Value::make_i64(h);
    });

    vm.register_native("SCENE.SET", 3, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.SET";
        const std::string name = text_arg(args[1], fn, "the property name");
        scene::set(handle_arg(args[0], fn), name, prop_for(name, args[2], fn), fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.GET", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.GET";
        return value_of(scene::get(handle_arg(args[0], fn), text_arg(args[1], fn, "the property name"), fn));
    });

    vm.register_native("SCENE.ADD", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.ADD";
        scene::add(handle_arg(args[0], fn), handle_arg(args[1], fn), fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.REMOVE", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.REMOVE";
        scene::remove(handle_arg(args[0], fn), handle_arg(args[1], fn), fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.FREE", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.FREE";
        scene::free_object(handle_arg(args[0], fn), fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.RENDER", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.RENDER";
        scene::render(handle_arg(args[0], fn), handle_arg(args[1], fn), fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.SNAPSHOT", 5, 6, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.SNAPSHOT";
        int64_t world = handle_arg(args[0], fn), camera = handle_arg(args[1], fn);
        std::string path = text_arg(args[2], fn, "the path");
        int width = size_arg(args[3], 1, 8192, fn, "the width");
        int height = size_arg(args[4], 1, 8192, fn, "the height");
        scene::View view = scene::View::Materials;
        if (args.size() >= 6) view = scene::view_from_name(text_arg(args[5], fn, "the view"), fn);
        scene::snapshot(world, camera, path, width, height, args.size() >= 6 ? &view : nullptr, fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.SHEET", 2, 4, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.SHEET";
        int64_t node = handle_arg(args[0], fn);
        std::string path = text_arg(args[1], fn, "the path");
        int cell = args.size() >= 3 ? size_arg(args[2], 16, 2048, fn, "the cell size") : 256;
        scene::View view = scene::View::Materials;
        if (args.size() >= 4) view = scene::view_from_name(text_arg(args[3], fn, "the view"), fn);
        scene::sheet(node, path, cell, view, fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.COMPARE", 2, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.COMPARE";
        std::string path_a = text_arg(args[0], fn, "the first path");
        std::string path_b = text_arg(args[1], fn, "the second path");
        int tolerance = args.size() >= 3 ? size_arg(args[2], 0, 255, fn, "the tolerance") : 0;
        const scene::Compared c = scene::compare_pictures(path_a, path_b, tolerance, fn);
        Value m = new_map();
        ObjectObj* fields = m.as_object();
        fields->set("same", Value::make_bool(!c.sizes_differ && c.differing == 0));
        fields->set("width", Value::make_i64(c.width));
        fields->set("height", Value::make_i64(c.height));
        fields->set("differing", Value::make_i64(c.differing));
        fields->set("share", Value::make_f64(c.share));
        fields->set("largest", Value::make_i64(c.largest));
        fields->set("sizes_differ", Value::make_bool(c.sizes_differ));
        return m;
    });

    vm.register_native("SCENE.CLONE", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.CLONE";
        return Value::make_i64(scene::clone_tree(handle_arg(args[0], fn), fn));
    });

    vm.register_native("SCENE.SAVE", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.SAVE";
        scene::save(handle_arg(args[0], fn), text_arg(args[1], fn, "the path"), fn);
        return Value::make_none();
    });

    vm.register_native("SCENE.LOAD", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.LOAD";
        return Value::make_i64(scene::load(text_arg(args[0], fn, "the path"), fn));
    });

    vm.register_native("SCENE.MODEL", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.MODEL";
        bool is_map = args[1].type == ValueType::OBJECT;
#ifdef COM
        if (is_map && args[1].is_com()) is_map = false;
#endif
        if (!is_map) throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the options must be a map");
        scene::ModelOptions options;
        for (auto& field : args[1].as_object()->fields) {
            const Value& v = field.second;
            // An array of arrays of numbers is a list of outlines.
            bool nested = v.type == ValueType::ARRAY && v.as_array() && !v.as_array()->elements.empty();
            std::vector<std::vector<double>> lists;
            if (nested) {
                for (auto& e : v.as_array()->elements) {
                    const scene::Prop inner = prop_of(e);
                    if (inner.type != scene::Prop::Vector) { nested = false; break; }
                    lists.push_back(inner.vector);
                }
            }
            if (nested) options.lists.emplace_back(field.first, std::move(lists));
            else options.values.emplace_back(field.first, prop_of(v));
        }
        return Value::make_i64(scene::model(text_arg(args[0], fn, "the operation"), options, fn));
    });

    vm.register_native("SCENE.FIND", 2, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.FIND";
        return Value::make_i64(scene::find_path(handle_arg(args[0], fn), text_arg(args[1], fn, "the path"), fn));
    });

    vm.register_native("SCENE.PICK", 4, 6, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.PICK";
        const int64_t root = handle_arg(args[0], fn), camera = handle_arg(args[1], fn);
        const double x = number_arg(args[2], fn, "x"), y = number_arg(args[3], fn, "y");
        if (args.size() == 5) throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": give both the width and the height, or neither");
        double width = 0, height = 0;
        if (args.size() == 6) {
            width = is_number(args[4]) ? args[4].to_double() : 0;
            height = is_number(args[5]) ? args[5].to_double() : 0;
            if (!(width > 0) || !(height > 0) || !std::isfinite(width) || !std::isfinite(height))
                throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the width and the height must be numbers above 0");
        }
        const scene::Object& top = scene::object_at(root, fn);
        if (!scene::is_node(top.kind))
            throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the first argument must be a node, " +
                                                  std::to_string(root) + " is a \"" + scene::kind_name(top.kind) + "\"");
        const scene::Ray ray = scene::picture_ray(camera, x, y, width, height, fn);
        scene::Hit hit;
        const bool found = scene::nearest_hit(root, ray, hit, fn);
        return hit_map(found, hit, ray, true);
    });

    vm.register_native("SCENE.RAY", 3, 4, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.RAY";
        const int64_t root = handle_arg(args[0], fn);
        double origin[3], direction[3];
        triple_arg(args[1], origin, fn, "the origin");
        triple_arg(args[2], direction, fn, "the direction");
        const scene::Ray ray = scene::world_ray(origin, direction, far_arg(args, 3, fn), fn);
        scene::Hit hit;
        const bool found = scene::nearest_hit(root, ray, hit, fn);
        return hit_map(found, hit, ray, false);
    });

    vm.register_native("SCENE.HITS", 3, 5, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.HITS";
        const int64_t root = handle_arg(args[0], fn);
        double origin[3], direction[3];
        triple_arg(args[1], origin, fn, "the origin");
        triple_arg(args[2], direction, fn, "the direction");
        const double reach = far_arg(args, 3, fn);
        const int limit = args.size() >= 5 ? size_arg(args[4], 1, 1000000, fn, "the limit") : 1000;
        const scene::Ray ray = scene::world_ray(origin, direction, reach, fn);
        Value list = Value::make_array();
        for (const scene::Hit& hit : scene::all_hits(root, ray, (size_t)limit, fn))
            list.as_array()->elements.push_back(hit_map(true, hit, ray, false));
        return list;
    });

    vm.register_native("SCENE.ORBIT", 4, 7, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.ORBIT";
        const int64_t camera = handle_arg(args[0], fn);
        double target[3];
        triple_arg(args[1], target, fn, "the target");
        const double turnx = number_arg(args[2], fn, "turnx"), turny = number_arg(args[3], fn, "turny");
        const double zoom = args.size() >= 5 ? number_arg(args[4], fn, "the zoom") : 1.0;
        if (args.size() == 6) throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": give both panx and pany, or neither");
        const double panx = args.size() >= 7 ? number_arg(args[5], fn, "panx") : 0.0;
        const double pany = args.size() >= 7 ? number_arg(args[6], fn, "pany") : 0.0;
        double moved[3];
        scene::orbit(camera, target, turnx, turny, zoom, panx, pany, moved, fn);
        return numbers(moved, 3);
    });

    vm.register_native("SCENE.DUMP", 1, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.DUMP";
        return dump_tree(handle_arg(args[0], fn), fn);
    });

    vm.register_native("SCENE.LIMIT", 1, 2, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.LIMIT";
        if (text_arg(args[0], fn, "the name") != "texture_bytes")
            throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the limits are \"texture_bytes\"");
        if (args.size() > 1) {
            const double v = is_number(args[1]) ? args[1].to_double() : -1;
            if (!(v >= 65536.0 && v <= 17179869184.0) || v != std::floor(v))
                throw jdError(ErrCode::RUNTIME_ERROR,
                              std::string(fn) + ": texture_bytes is a whole number from 65536 to 17179869184");
            scene::set_texture_limit((int64_t)v);
        }
        return Value::make_i64(scene::texture_limit());
    });

    vm.register_native("SCENE.STATS", 0, 0, [](const std::vector<Value>&) -> Value {
        const scene::Stats& s = scene::stats();
        Value m = new_map();
        ObjectObj* fields = m.as_object();
        fields->set("draw_calls", Value::make_i64(s.draw_calls));
        fields->set("triangles", Value::make_i64(s.triangles));
        fields->set("skipped", Value::make_i64(s.skipped));
        fields->set("culled", Value::make_i64(s.culled));
        fields->set("lights", Value::make_i64(s.lights));
        fields->set("programs", Value::make_i64(s.programs));
        fields->set("cpu_ms", Value::make_f64(s.cpu_ms));
        fields->set("gpu_ms", Value::make_f64(s.gpu_ms));
        fields->set("texture_bytes", Value::make_i64(s.texture_bytes));
        fields->set("shadow_maps", Value::make_i64(s.shadow_maps));
        fields->set("shadow_calls", Value::make_i64(s.shadow_calls));
        fields->set("lens", Value::make_bool(s.lens));
        fields->set("antialias", Value::make_string(s.antialias));
        fields->set("samples", Value::make_i64(s.samples));
        fields->set("particles", Value::make_i64(s.particles));
        Value warnings = Value::make_array();
        for (const std::string& w : s.warnings) warnings.as_array()->elements.push_back(Value::make_string(w));
        fields->set("warnings", warnings);
        fields->set("warning_count", Value::make_i64(s.warning_count));
        return m;
    });

    vm.register_native("SCENE.TIME", 0, 1, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.TIME";
        if (!args.empty()) {
            if (!is_number(args[0]) || !std::isfinite(args[0].to_double()))
                throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": the time must be a finite number");
            scene::clock_set(args[0].to_double());
        }
        return Value::make_f64(scene::clock_now());
    });
}
#endif
