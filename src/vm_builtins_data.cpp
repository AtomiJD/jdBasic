// VM builtins: type predicates and conversions, MAP.* and JSON.*.

#include "vm_internal.h"
#include "jdb_shape.h"
#include "jdb_stack.h"
#include <mutex>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>

// The number a conversion function reads from its argument. A string is
// parsed whole, surrounding spaces allowed; any other text is a type mismatch.
static double conversion_arg(const Value& v, const char* fn) {
    if (v.type != ValueType::STRING) return v.to_double();
    const std::string& s = v.as_string()->data;
    double d;
    if (jdb_num::parse_whole(s.c_str(), d)) return d;
    throw jdError(ErrCode::TYPE_MISMATCH,
        std::string(fn) + ": \"" + s + "\" is not a number");
}

// IIF over an array condition picks cell by cell, into nested rows as well,
// by jdb_shape::pick, which the native runtime shares.
static Value iif_pick(const Value& cond, const Value& t, const Value& f) {
    if (cond.type != ValueType::ARRAY) return cond.to_bool() ? t : f;
    auto branch = [](const Value& v) -> jdb_shape::Branch<VmShape> {
        if (v.type == ValueType::ARRAY) return { true, v, Value() };
        return { false, Value(), v };
    };
    return jdb_shape::pick<VmShape>(cond, branch(t), branch(f),
        [](const Value& c) { return c.to_bool(); });
}

void VM::register_data_builtins() {
    register_native("CDBL", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(conversion_arg(args[0], "CDBL"));
    });
    register_native("CINT", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(jdb_num::cint(conversion_arg(args[0], "CINT")));
    });
    register_native("CLNG", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(jdb_num::clng(conversion_arg(args[0], "CLNG")));
    });
    register_native("CSNG", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_f64(jdb_num::csng(conversion_arg(args[0], "CSNG")));
    });
    register_native("CBOOL", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].to_bool());
    });
    register_native("IIF", 3, 3, [](const std::vector<Value>& args) -> Value {
        return iif_pick(args[0], args[1], args[2]);
    });

    // Type checking
    auto typeof_one = [](const Value& v) -> Value {
        if (v.type == ValueType::FLOAT64 && v.subtype == ValueSubtype::DATE)
            return Value::make_string("DATE");
        switch (v.type) {
            case ValueType::NONE:    return Value::make_string("NONE");
            case ValueType::BOOLEAN: return Value::make_string("BOOLEAN");
            case ValueType::BYTE:    return Value::make_string("BYTE");
            case ValueType::INT16:   return Value::make_string("INT16");
            case ValueType::INT32:   return Value::make_string("INT32");
            case ValueType::INT64:   return Value::make_string("INT64");
            case ValueType::FLOAT16: return Value::make_string("FLOAT16");
            case ValueType::FLOAT32: return Value::make_string("FLOAT32");
            case ValueType::FLOAT64: return Value::make_string("FLOAT64");
            case ValueType::STRING:  return Value::make_string("STRING");
            case ValueType::OBJECT:  return Value::make_string("OBJECT");
            case ValueType::TENSOR:  return Value::make_string("TENSOR");
            case ValueType::ARRAY:   return Value::make_string("ARRAY");
        }
        return Value::make_string("UNKNOWN");
    };
    // __TYPETRACE(value, key$): what the compiler emits after each store,
    // parameter and RETURN under JDB_TYPE_TRACE. Writes "key<TAB>kind" once
    // per distinct pair.
    register_native("__TYPETRACE", 2, 2, [this, typeof_one](const std::vector<Value>& args) -> Value {
        static std::mutex trace_lock;
        static std::unordered_set<std::string> seen;
        static FILE* out = nullptr;
        const char* path = std::getenv("JDB_TYPE_TRACE");
        if (!path || !*path) return Value::make_none();
        const Value& v = args[0];
        std::string kind;
        if (v.type == ValueType::OBJECT) {
            ObjectObj* o = v.as_object();
            Value* tn = o ? o->get("__TYPE__") : nullptr;
            kind = tn && tn->type == ValueType::STRING ? tn->to_string() : "MAP";
        } else {
            kind = typeof_one(v).to_string();
            // A function reference is the text of a FUNC's name.
            if (v.type == ValueType::STRING) {
                std::string up = v.to_string();
                std::transform(up.begin(), up.end(), up.begin(),
                               [](unsigned char c) { return (char)std::toupper(c); });
                if (!up.empty() && func_map.count(up)) kind = "FUNCREF";
            }
            if (v.type == ValueType::ARRAY && v.as_array() && v.as_array()->is_closure)
                kind = "FUNCREF";
        }
        std::string line = args[1].to_string() + "\t" + kind;
        std::lock_guard<std::mutex> hold(trace_lock);
        if (!seen.insert(line).second) return Value::make_none();
        if (!out) out = std::fopen(path, "ab");
        if (out) {
            std::fprintf(out, "%s\n", line.c_str());
            std::fflush(out);
        }
        return Value::make_none();
    });
    register_native("TYPEOF", 1, -1, [typeof_one](const std::vector<Value>& args) -> Value {
        if (args.size() == 1) return typeof_one(args[0]);
        // Multiple args: return array of type strings
        Value result = Value::make_array();
        for (auto& a : args) result.as_array()->elements.push_back(typeof_one(a));
        return result;
    });

    // ── MAP functions ────────────────────────────────────────

    // A number or truth value names the key its text names, as m{k} does.
    auto map_key = [](const Value& k) -> std::string {
        if (is_numeric(k.type)) return k.to_string();
        return k.as_string()->data;
    };

    register_native("MAP.EXISTS", 2, 2, [map_key](const std::vector<Value>& args) -> Value {
        auto* o = args[0].as_object();
        std::string key = map_key(args[1]);
        return Value::make_bool(o->get(key) != nullptr);
    });

    register_native("MAP.KEYS", 1, -1, [](const std::vector<Value>& args) -> Value {
        auto* o = args[0].as_object();
        Value r = Value::make_array();
        for (auto& [k, v] : o->fields) r.as_array()->elements.push_back(Value::make_string(k));
        return r;
    });

    register_native("MAP.VALUES", 1, -1, [](const std::vector<Value>& args) -> Value {
        auto* o = args[0].as_object();
        Value r = Value::make_array();
        for (auto& [k, v] : o->fields) r.as_array()->elements.push_back(v);
        return r;
    });

    register_native("MAP.ITEMS", 1, -1, [](const std::vector<Value>& args) -> Value {
        auto* o = args[0].as_object();
        Value r = Value::make_array();
        for (auto& [k, v] : o->fields) {
            Value pair = Value::make_array();
            pair.as_array()->elements.push_back(Value::make_string(k));
            pair.as_array()->elements.push_back(v);
            r.as_array()->elements.push_back(std::move(pair));
        }
        return r;
    });

    register_native("MAP.SIZE", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(args[0].as_object()->fields.size());
    });

    register_native("MAP.DELETE", 2, 2, [map_key](const std::vector<Value>& args) -> Value {
        auto* o = args[0].as_object();
        std::string key = map_key(args[1]);
        auto& f = o->fields;
        f.erase(std::remove_if(f.begin(), f.end(), [&](auto& p) { return p.first == key; }), f.end());
        return Value::make_none();
    });

    register_native("MAP.CLEAR", 1, 1, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::OBJECT)
            throw jdError(ErrCode::TYPE_MISMATCH, "MAP.CLEAR: the argument must be a map");
        args[0].as_object()->fields.clear();
        return Value::make_none();
    });

    register_native("MAP.MERGE", 2, 2, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::OBJECT)
            throw jdError(ErrCode::TYPE_MISMATCH, "MAP.MERGE: the first argument must be a map");
        auto* dst = args[0].as_object();
        auto* src = args[1].as_object();
        for (auto& [k, v] : src->fields) dst->set(k, v);
        return Value::make_none();
    });

    // ── JSON functions ───────────────────────────────────────

    // JSON.PARSE and JSON.PARSE$ are the same function. The $ says "answers a
    // string" everywhere else in the language, and this one answers a map or an
    // array, so the plain name is the honest one; the $ form stays for the code
    // that already uses it.
    // Reads one complete JSON value with white space around it and nothing
    // else; whatever breaks that is an error that names the place. JSON.PARSE
    // reads any value and names the place as offset, line and column. With
    // object_only (MAP.FROM) the value must be an object, and the error names
    // the text and the offset.
    auto json_read = [](const std::string& s, bool object_only) -> Value {
        size_t p = 0;
        auto fail = [&](const std::string& what, size_t at) {
            if (object_only) {
                size_t cut = std::min<size_t>(s.size(), 40);
                while (cut < s.size() && cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;
                throw jdError(ErrCode::RUNTIME_ERROR,
                    "MAP.FROM: \"" + s.substr(0, cut) + (cut < s.size() ? "..." : "") +
                    "\" is not a JSON object: " + what + " at offset " + std::to_string(at));
            }
            // Lines are counted from 1 at each line feed; the column counts
            // characters (UTF-8 sequences) from 1 at the start of the line;
            // a leading byte order mark is not counted.
            size_t line = 1, column = 1;
            size_t i = s.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
            for (; i < at && i < s.size(); i++) {
                if (s[i] == '\n') { line++; column = 1; }
                else if (((unsigned char)s[i] & 0xC0) != 0x80) column++;
            }
            throw jdError(ErrCode::RUNTIME_ERROR,
                "JSON.PARSE: " + what + " at offset " + std::to_string(at) +
                " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")");
        };
        // A minus, digits without a leading zero, then an optional fraction
        // and an optional exponent.
        auto json_number = [](const std::string& n) -> bool {
            size_t i = 0;
            auto digits = [&]() -> size_t {
                size_t from = i;
                while (i < n.size() && std::isdigit((unsigned char)n[i])) i++;
                return i - from;
            };
            if (i < n.size() && n[i] == '-') i++;
            size_t whole_at = i, whole = digits();
            if (whole == 0 || (whole > 1 && n[whole_at] == '0')) return false;
            if (i < n.size() && n[i] == '.') { i++; if (digits() == 0) return false; }
            if (i < n.size() && (n[i] == 'e' || n[i] == 'E')) {
                i++;
                if (i < n.size() && (n[i] == '+' || n[i] == '-')) i++;
                if (digits() == 0) return false;
            }
            return i == n.size();
        };
        // Skip UTF-8 BOM (EF BB BF). Files written by VBA's ADODB.Stream,
        // .NET StreamWriter, Notepad-on-save etc. all emit a BOM by default.
        // Without this skip the first byte (0xEF) falls through the parser's
        // if-chain and the "number" branch trips stoll on an empty string.
        if (s.size() >= 3 &&
            (unsigned char)s[0] == 0xEF &&
            (unsigned char)s[1] == 0xBB &&
            (unsigned char)s[2] == 0xBF) {
            p = 3;
        }
        auto skip_ws = [&]() { while (p < s.size() && std::isspace((unsigned char)s[p])) p++; };

        // A JSON string from the opening quote through the closing one. Object
        // keys read through this too: they are strings and carry the same
        // escapes, and a key holding a quote ends where the escape says, not
        // at the first quote byte. A control character (below U+0020) written
        // raw, an escape JSON does not have and a \u without four hex digits
        // are errors at the byte where they start.
        auto parse_string = [&]() -> std::string {
            p++; std::string r;
            while (p < s.size() && s[p] != '"') {
                if ((unsigned char)s[p] < 0x20)
                    fail("a control character inside a string", p);
                if (s[p] == '\\') {
                    if (p + 1 >= s.size()) fail("a string without its closing quote", s.size());
                    p++;
                    switch(s[p]) {
                        case 'n': r += '\n'; break;
                        case 't': r += '\t'; break;
                        case 'r': r += '\r'; break;
                        case 'b': r += '\b'; break;
                        case 'f': r += '\f'; break;
                        case '/': r += '/'; break;
                        case '\\': r += '\\'; break;
                        case '"': r += '"'; break;
                        case 'u': {
                            // \uXXXX to UTF-8. A high surrogate followed by a
                            // \u low surrogate joins into one code point; a
                            // surrogate without its partner is written as the
                            // three bytes of its own code point.
                            auto hex4 = [&](size_t at, unsigned int& out) -> bool {
                                if (at + 4 > s.size()) return false;
                                unsigned int v = 0;
                                for (size_t k = at; k < at + 4; k++) {
                                    char h = s[k];
                                    v <<= 4;
                                    if (h >= '0' && h <= '9') v |= (unsigned int)(h - '0');
                                    else if (h >= 'a' && h <= 'f') v |= (unsigned int)(h - 'a' + 10);
                                    else if (h >= 'A' && h <= 'F') v |= (unsigned int)(h - 'A' + 10);
                                    else return false;
                                }
                                out = v;
                                return true;
                            };
                            unsigned int cp = 0;
                            if (!hex4(p + 1, cp)) fail("four hex digits expected after \\u", p - 1);
                            p += 4;
                            if (cp >= 0xD800 && cp <= 0xDBFF) {
                                unsigned int lo = 0;
                                if (p + 2 < s.size() && s[p + 1] == '\\' && s[p + 2] == 'u' &&
                                    hex4(p + 3, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                    p += 6;
                                }
                            }
                            if (cp < 0x80) { r += (char)cp; }
                            else if (cp < 0x800) { r += (char)(0xC0 | (cp >> 6)); r += (char)(0x80 | (cp & 0x3F)); }
                            else if (cp < 0x10000) { r += (char)(0xE0 | (cp >> 12)); r += (char)(0x80 | ((cp >> 6) & 0x3F)); r += (char)(0x80 | (cp & 0x3F)); }
                            else { r += (char)(0xF0 | (cp >> 18)); r += (char)(0x80 | ((cp >> 12) & 0x3F)); r += (char)(0x80 | ((cp >> 6) & 0x3F)); r += (char)(0x80 | (cp & 0x3F)); }
                            break;
                        }
                        default: fail("an unknown escape in a string", p - 1);
                    }
                }
                else r += s[p];
                p++;
            }
            if (p < s.size()) p++;
            else fail("a string without its closing quote", p);
            return r;
        };

        std::function<Value()> parse_value = [&]() -> Value {
            if (jdb_stack::low())
                throw jdError(ErrCode::RUNTIME_ERROR,
                              "JSON.PARSE: the document nests too deeply");
            skip_ws();
            if (p >= s.size()) fail("the text ends where a value is expected", p);
            char c = s[p];
            if (c == '"') return Value::make_string(parse_string());
            if (c == '{') {
                p++;
                Value m = Value::make_object();
                auto* o = m.as_object();
                skip_ws();
                if (p < s.size() && s[p] == '}') { p++; return m; }
                while (true) {
                    skip_ws();
                    if (p >= s.size()) break;
                    if (s[p] != '"') fail("a key in quotes expected", p);
                    std::string key = parse_string();
                    skip_ws();
                    if (p < s.size() && s[p] == ':') p++;
                    else fail("':' expected after the key", p);
                    o->set(key, parse_value());
                    skip_ws(); if (p < s.size() && s[p] == ',') p++; else break;
                }
                if (p < s.size() && s[p] == '}') p++;
                else fail("',' or '}' expected", p);
                return m;
            }
            if (c == '[') {
                p++;
                Value a = Value::make_array();
                skip_ws();
                if (p < s.size() && s[p] == ']') { p++; return a; }
                while (true) {
                    skip_ws();
                    if (p >= s.size()) break;
                    a.as_array()->elements.push_back(parse_value());
                    skip_ws(); if (p < s.size() && s[p] == ',') p++; else break;
                }
                if (p < s.size() && s[p] == ']') p++;
                else fail("',' or ']' expected", p);
                return a;
            }
            if (c == 't' || c == 'f' || c == 'n') {
                const char* word = c == 't' ? "true" : c == 'f' ? "false" : "null";
                if (s.compare(p, strlen(word), word) != 0) fail("a value expected", p);
                p += strlen(word);
                if (c == 't') return Value::make_bool(true);
                if (c == 'f') return Value::make_bool(false);
                return Value::make_none();
            }
            // Number
            size_t start = p; bool is_f = false;
            if (p < s.size() && s[p] == '-') p++;
            while (p < s.size() && (std::isdigit((unsigned char)s[p]) || s[p] == '.' || s[p] == 'e' || s[p] == 'E' || s[p] == '+' || s[p] == '-')) {
                if (s[p] == '.' || s[p] == 'e' || s[p] == 'E') is_f = true;
                p++;
            }
            std::string ns = s.substr(start, p - start);
            if (ns.empty() || ns == "-") {
                if (object_only) fail("a value expected", start);
                size_t len = 1;
                unsigned char lead = (unsigned char)s[start];
                if (lead >= 0xF0) len = 4; else if (lead >= 0xE0) len = 3; else if (lead >= 0xC0) len = 2;
                fail("unexpected character '" + s.substr(start, len) + "'", start);
            }
            if (!json_number(ns))
                fail(object_only ? std::string("a value expected") : "bad number '" + ns + "'", start);
            try {
                if (!is_f) {
                    // A whole number beyond 64 bits is read as a double.
                    try { return Value::make_i64(std::stoll(ns)); }
                    catch (const std::out_of_range&) {}
                }
                // Subnormals are read; a text that overflows, or that is
                // not zero and comes out as zero, is a bad number.
                char* end = nullptr;
                double d = std::strtod(ns.c_str(), &end);
                size_t used = (size_t)(end - ns.c_str());
                bool nonzero = ns.find_first_of("123456789") < std::min(used, ns.find_first_of("eE"));
                if (end == ns.c_str() || std::isinf(d) || (d == 0.0 && nonzero))
                    throw std::out_of_range(ns);
                return Value::make_f64(d);
            } catch (const std::exception&) {}
            fail("bad number '" + ns + "'", start);
            return Value::make_none();
        };

        skip_ws();
        if (object_only && (p >= s.size() || s[p] != '{')) fail("'{' expected", p);
        Value value = parse_value();
        skip_ws();
        if (p < s.size())
            fail(object_only ? "text after the closing '}'" : "text after the value", p);
        return value;
    };
    auto json_parse = [json_read](const std::vector<Value>& args) -> Value {
        return json_read(args[0].as_string()->data, false);
    };
    register_native("JSON.PARSE", 1, -1, json_parse);
    register_native("JSON.PARSE$", 1, -1, json_parse);

    register_native("MAP.FROM", 1, -1, [json_read](const std::vector<Value>& args) -> Value {
        return json_read(args[0].as_string()->data, true);
    });

    register_native("JSON.STRINGIFY$", 1, -1, [](const std::vector<Value>& args) -> Value {
        // RFC 8259-compliant string escape: " \ and the C0 control range
        // must be escaped, otherwise the output is not valid JSON.
        auto escape_string = [](const std::string& s) -> std::string {
            std::string out;
            out.reserve(s.size() + 2);
            out.push_back('"');
            for (unsigned char c : s) {
                switch (c) {
                    case '"':  out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\b': out += "\\b";  break;
                    case '\f': out += "\\f";  break;
                    case '\n': out += "\\n";  break;
                    case '\r': out += "\\r";  break;
                    case '\t': out += "\\t";  break;
                    default:
                        if (c < 0x20) {
                            char buf[8];
                            snprintf(buf, sizeof(buf), "\\u%04x", c);
                            out += buf;
                        } else {
                            // Pass through UTF-8 bytes >= 0x20 unchanged.
                            out.push_back((char)c);
                        }
                }
            }
            out.push_back('"');
            return out;
        };
        // The maps and arrays to_json is inside of right now. Meeting one of
        // them again means the value refers back to itself.
        std::unordered_set<const void*> on_path;
        std::function<std::string(const Value&)> to_json = [&](const Value& v) -> std::string {
            if (jdb_stack::low())
                throw jdError(ErrCode::RUNTIME_ERROR,
                              "JSON.STRINGIFY$: the value nests too deeply");
            switch (v.type) {
                case ValueType::NONE: return "null";
                case ValueType::BOOLEAN: return v.boolean ? "true" : "false";
                case ValueType::STRING: return escape_string(v.as_string()->data);
                // A date prints as a timestamp, which is text, so it is
                // quoted like text. Written bare it is not JSON at all.
                // A number is written with a dot and no grouping whatever
                // locale SETLOCALE chose, since JSON knows no other, with the
                // digits it needs to read back as the same value.
                case ValueType::FLOAT64: {
                    if (v.subtype == ValueSubtype::DATE)
                        return escape_string(v.to_string());
                    char buf[512];
                    jdb_num::format_json_double(buf, sizeof(buf), v.f64);
                    return std::string(buf);
                }
                case ValueType::BYTE: case ValueType::INT16:
                case ValueType::INT32: case ValueType::INT64: {
                    char buf[64];
                    jdb_num::format_int(buf, sizeof(buf), v.to_int(), jdb_num::Punct{});
                    return std::string(buf);
                }
                case ValueType::FLOAT16: case ValueType::FLOAT32: {
                    char buf[512];
                    jdb_num::format_json_double(buf, sizeof(buf), v.to_double());
                    return std::string(buf);
                }
                case ValueType::ARRAY: {
                    std::string r = "[";
                    auto* a = v.as_array();
                    if (!on_path.insert(a).second)
                        throw jdError(ErrCode::RUNTIME_ERROR,
                            "JSON.STRINGIFY$: an array that refers back to itself cannot be converted");
                    for (size_t i = 0; i < a->elements.size(); i++) {
                        if (i > 0) r += ",";
                        r += to_json(a->elements[i]);
                    }
                    on_path.erase(a);
                    return r + "]";
                }
                case ValueType::OBJECT: {
                    std::string r = "{";
                    auto* o = v.as_object();
                    if (!on_path.insert(o).second)
                        throw jdError(ErrCode::RUNTIME_ERROR,
                            "JSON.STRINGIFY$: a map that refers back to itself cannot be converted");
                    for (size_t i = 0; i < o->fields.size(); i++) {
                        if (i > 0) r += ",";
                        r += escape_string(o->fields[i].first) + ":" + to_json(o->fields[i].second);
                    }
                    on_path.erase(o);
                    return r + "}";
                }
                default: return v.to_string();
            }
        };
        return Value::make_string(to_json(args[0]));
    });

    // ── 5. Type Checking ─────────────────────────────────────

    register_native("ISNUM", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(is_numeric(args[0].type) && args[0].type != ValueType::BOOLEAN);
    });
    register_native("ISSTR", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].type == ValueType::STRING);
    });
    register_native("ISARR", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].type == ValueType::ARRAY);
    });
    register_native("ISMAP", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].type == ValueType::OBJECT);
    });
    register_native("ISBOOL", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].type == ValueType::BOOLEAN);
    });
    register_native("ISNONE", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].type == ValueType::NONE);
    });
    register_native("ISNULL", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(args[0].type == ValueType::NONE);
    });
    register_native("TONUM", 1, -1, [](const std::vector<Value>& args) -> Value {
        // Mirror VAL: strings go through stod so "1.5" → 1.5, not 0.
        if (args[0].type == ValueType::STRING)
            return Value::make_f64(jdb_num::parse_prefix(args[0].as_string()->data.c_str()));
        return Value::make_f64(args[0].to_double());
    });
    register_native("TOSTR", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_string(args[0].to_string());
    });
    register_native("CSTR", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_string(args[0].to_string());
    });
}
