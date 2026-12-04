#ifdef OPENGL
#include "vm.h"
#include "errors.h"
#include "scene.h"
#include "scene_core.h"
#include "scene_gl.h"

#include <cmath>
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
    if (!(std::fabs(n) <= 9e15) || n != std::floor(n))
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": a handle is a whole number");
    return (int64_t)n;
}

std::string text_arg(const Value& v, const char* fn, const char* what) {
    if (v.type != ValueType::STRING || !v.as_string())
        throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what + " must be a string");
    return v.as_string()->data;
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
                for (auto& field : args[1].as_object()->fields)
                    scene::set(h, field.first, prop_of(field.second), fn);
            } catch (...) {
                scene::free_object(h, fn);
                throw;
            }
        }
        return Value::make_i64(h);
    });

    vm.register_native("SCENE.SET", 3, 3, [](const std::vector<Value>& args) -> Value {
        const char* fn = "SCENE.SET";
        scene::set(handle_arg(args[0], fn), text_arg(args[1], fn, "the property name"), prop_of(args[2]), fn);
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
}
#endif
