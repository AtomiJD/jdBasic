#ifdef OPENGL
#include "scene_file.h"
#include "scene_core.h"
#include "scene_font.h"
#include "errors.h"
#include "jdb_crypto.h"

#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <new>
#include <unordered_map>

namespace scene {

namespace {

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

// The deepest tree a file may hold, as SCENE.DUMP.
const int kDeepestTree = 200;
// A node is an object inside the "children" array of its parent.
const int kDeepestJson = kDeepestTree * 2 + 16;
const size_t kMostFileBytes = 256u * 1024u * 1024u;
// The most values other than plain numbers, and the most numbers, one text may hold.
const size_t kMostValues = 2000000;
const size_t kMostNumbers = 64000000;

char decimal_point() {
    const struct lconv* lc = std::localeconv();
    return lc && lc->decimal_point && lc->decimal_point[0] ? lc->decimal_point[0] : '.';
}

struct Parser {
    const std::string& s;
    size_t at = 0;
    const char* fn;
    char point = decimal_point();
    size_t n_values = 0, n_numbers = 0;

    [[noreturn]] void stop(const char* what) {
        size_t line = 1;
        for (size_t i = 0; i < at && i < s.size(); i++)
            if (s[i] == '\n') line++;
        fail(fn, std::string("not JSON: ") + what + " in line " + std::to_string(line));
    }

    void blanks() {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r')) at++;
    }

    bool word(const char* w) {
        const size_t n = std::strlen(w);
        if (s.compare(at, n, w) != 0) return false;
        at += n;
        return true;
    }

    double number() {
        const size_t from = at;
        if (at < s.size() && s[at] == '-') at++;
        if (at >= s.size() || s[at] < '0' || s[at] > '9') stop("a number is expected");
        if (s[at] == '0') at++;
        else while (at < s.size() && s[at] >= '0' && s[at] <= '9') at++;
        if (at < s.size() && s[at] == '.') {
            at++;
            if (at >= s.size() || s[at] < '0' || s[at] > '9') stop("a digit is expected after the dot");
            while (at < s.size() && s[at] >= '0' && s[at] <= '9') at++;
        }
        if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {
            at++;
            if (at < s.size() && (s[at] == '+' || s[at] == '-')) at++;
            if (at >= s.size() || s[at] < '0' || s[at] > '9') stop("a digit is expected in the exponent");
            while (at < s.size() && s[at] >= '0' && s[at] <= '9') at++;
        }
        char small[64];
        const size_t n = at - from;
        std::string large;
        char* token = small;
        if (n < sizeof(small)) {
            std::memcpy(small, s.data() + from, n);
            small[n] = 0;
        } else {
            large.assign(s, from, n);
            token = large.data();
        }
        if (point != '.')
            for (size_t i = 0; i < n; i++)
                if (token[i] == '.') token[i] = point;
        const double v = std::strtod(token, nullptr);
        if (!std::isfinite(v)) stop("a number is too large");
        return v;
    }

    void hex4(unsigned& code) {
        code = 0;
        for (int i = 0; i < 4; i++) {
            if (at >= s.size()) stop("the text ends inside a string");
            const char c = s[at++];
            code <<= 4;
            if (c >= '0' && c <= '9') code |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') code |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') code |= (unsigned)(c - 'A' + 10);
            else stop("four hex digits are expected after \\u");
        }
    }

    std::string text() {
        std::string out;
        at++;
        for (;;) {
            if (at >= s.size()) stop("the text ends inside a string");
            const unsigned char c = (unsigned char)s[at++];
            if (c == '"') return out;
            if (c < 0x20) stop("a control character inside a string");
            if (c != '\\') { out += (char)c; continue; }
            if (at >= s.size()) stop("the text ends inside a string");
            const char e = s[at++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned code = 0;
                    hex4(code);
                    if (code >= 0xD800 && code <= 0xDBFF && s.compare(at, 2, "\\u") == 0) {
                        at += 2;
                        unsigned low = 0;
                        hex4(low);
                        if (low < 0xDC00 || low > 0xDFFF) stop("half a surrogate pair in a string");
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    } else if (code >= 0xD800 && code <= 0xDFFF) {
                        stop("half a surrogate pair in a string");
                    }
                    if (code < 0x80) {
                        out += (char)code;
                    } else if (code < 0x800) {
                        out += (char)(0xC0 | (code >> 6));
                        out += (char)(0x80 | (code & 0x3F));
                    } else if (code < 0x10000) {
                        out += (char)(0xE0 | (code >> 12));
                        out += (char)(0x80 | ((code >> 6) & 0x3F));
                        out += (char)(0x80 | (code & 0x3F));
                    } else {
                        out += (char)(0xF0 | (code >> 18));
                        out += (char)(0x80 | ((code >> 12) & 0x3F));
                        out += (char)(0x80 | ((code >> 6) & 0x3F));
                        out += (char)(0x80 | (code & 0x3F));
                    }
                    break;
                }
                default: stop("an unknown escape in a string");
            }
        }
    }

    Json value(int depth) {
        if (depth > kDeepestJson) stop("nested too deep");
        if (++n_values > kMostValues) stop("more than 2000000 values");
        blanks();
        if (at >= s.size()) stop("the text ends where a value is expected");
        Json v;
        const char c = s[at];
        if (c == '{') {
            at++;
            v.type = Json::Object;
            blanks();
            if (at < s.size() && s[at] == '}') { at++; return v; }
            for (;;) {
                blanks();
                if (at >= s.size() || s[at] != '"') stop("a member name is expected");
                std::string name = text();
                blanks();
                if (at >= s.size() || s[at] != ':') stop("a colon is expected after a member name");
                at++;
                v.members.emplace_back(std::move(name), value(depth + 1));
                blanks();
                if (at < s.size() && s[at] == ',') { at++; continue; }
                if (at < s.size() && s[at] == '}') { at++; return v; }
                stop("a comma or } is expected");
            }
        }
        if (c == '[') {
            at++;
            v.type = Json::Numbers;
            blanks();
            if (at < s.size() && s[at] == ']') { at++; return v; }
            for (;;) {
                blanks();
                const bool numeric = at < s.size() && (s[at] == '-' || (s[at] >= '0' && s[at] <= '9'));
                if (numeric && v.type == Json::Numbers) {
                    if (++n_numbers > kMostNumbers) stop("more than 64000000 numbers");
                    v.numbers.push_back(number());
                } else {
                    if (v.type == Json::Numbers) {
                        v.type = Json::Array;
                        n_values += v.numbers.size();
                        if (n_values > kMostValues) stop("more than 2000000 values");
                        for (double d : v.numbers) {
                            Json n;
                            n.type = Json::Number;
                            n.number = d;
                            v.items.push_back(std::move(n));
                        }
                        v.numbers.clear();
                    }
                    v.items.push_back(value(depth + 1));
                }
                blanks();
                if (at < s.size() && s[at] == ',') { at++; continue; }
                if (at < s.size() && s[at] == ']') { at++; return v; }
                stop("a comma or ] is expected");
            }
        }
        if (c == '"') { v.type = Json::Text; v.text = text(); return v; }
        if (word("true")) { v.type = Json::Bool; v.flag = true; return v; }
        if (word("false")) { v.type = Json::Bool; return v; }
        if (word("null")) return v;
        v.type = Json::Number;
        v.number = number();
        return v;
    }
};

}  // namespace

const Json* Json::member(const char* name) const {
    for (const auto& m : members)
        if (m.first == name) return &m.second;
    return nullptr;
}

Json json_parse(const std::string& text, const char* fn) {
    Parser p{text, 0, fn};
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) p.at = 3;
    Json v = p.value(0);
    p.blanks();
    if (p.at != text.size()) p.stop("something follows the value");
    return v;
}

std::string json_number(double v) {
    if (v == 0) return "0";
    char buf[40];
    if (v == std::floor(v) && std::fabs(v) < 1e15) {
        std::snprintf(buf, sizeof(buf), "%.0f", v);
        return buf;
    }
    const char point = decimal_point();
    for (int digits = 15; digits <= 17; digits++) {
        std::snprintf(buf, sizeof(buf), "%.*g", digits, v);
        if (digits == 17 || std::strtod(buf, nullptr) == v) break;
    }
    if (point != '.')
        for (char* c = buf; *c; c++)
            if (*c == point) *c = '.';
    return buf;
}

std::string json_text(const std::string& s) {
    std::string out = "\"";
    for (const char ch : s) {
        const unsigned char c = (unsigned char)ch;
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out += ch;
        }
    }
    out += '"';
    return out;
}

std::filesystem::path file_path(const std::string& text, const char* fn) {
    std::vector<uint32_t> letters;
    const bool is_text = text.find('\0') == std::string::npos && characters_of(text, letters);
    if (is_text) {
        try {
            return std::filesystem::u8path(text);
        } catch (const std::exception&) {
        }
    }
    std::string shown = text;
    for (char& c : shown)
        if ((unsigned char)c >= 0x80 || (unsigned char)c < 0x20) c = '?';
    fail(fn, "\"" + shown + "\" is not a path: it is not valid UTF-8 or holds a NUL character");
}

std::string read_file(const std::string& path, size_t most, const char* fn) {
    std::ifstream in(file_path(path, fn), std::ios::binary);
    if (!in) fail(fn, "cannot read the file \"" + path + "\"");
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) fail(fn, "cannot read the file \"" + path + "\"");
    if ((uint64_t)size > (uint64_t)most)
        fail(fn, "the file \"" + path + "\" has " + std::to_string((uint64_t)size) + " bytes, more than " +
                 std::to_string(most));
    in.seekg(0, std::ios::beg);
    std::string bytes((size_t)size, '\0');
    if (size > 0) in.read(bytes.data(), size);
    if (!in) fail(fn, "cannot read the file \"" + path + "\"");
    return bytes;
}

void write_file(const std::string& path, const std::string& bytes, const char* fn) {
    // Written beside the target and moved over it, so a file that is there stays whole until the new one is.
    const std::filesystem::path target = file_path(path, fn);
    // A file that already has the name is not written over: the next of .part1 to .part9 is taken.
    std::filesystem::path beside;
    for (int n = 0; n < 10; n++) {
        beside = target;
        beside += n == 0 ? std::string(".part") : ".part" + std::to_string(n);
        std::error_code none;
        const std::filesystem::file_status there = std::filesystem::symlink_status(beside, none);
        if (!std::filesystem::exists(there)) break;
        if (n == 9 || !std::filesystem::is_regular_file(there)) fail(fn, "cannot write the file \"" + path + "\"");
    }
    bool whole = false;
    {
        std::ofstream out(beside, std::ios::binary | std::ios::trunc);
        if (!out) fail(fn, "cannot write the file \"" + path + "\"");
        out.write(bytes.data(), (std::streamsize)bytes.size());
        out.flush();
        whole = (bool)out;
    }
    std::error_code failed;
    if (whole) std::filesystem::rename(beside, target, failed);
    if (!whole || failed) {
        std::error_code ignored;
        std::filesystem::remove(beside, ignored);
        fail(fn, "cannot write the file \"" + path + "\"");
    }
}

std::string ending_of(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    std::string e = path.substr(dot);
    for (char& c : e)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return e;
}

namespace {

const char* const kMapNames[kMapSlots] = {"map", "emissivemap", "normalmap", "roughnessmap", "metalnessmap"};

bool is_map_name(const std::string& p) {
    for (const char* n : kMapNames)
        if (p == n) return true;
    return false;
}

// The properties of a kind a file holds, in the order it lists them.
std::vector<std::string> saved_properties(Kind k) {
    std::vector<std::string> out;
    if (k == Kind::Geometry) return {"positions", "normals", "uvs", "colors", "indices", "outlineweights"};
    // The arrays of a "lines" or "points" node, the positions first: the others are measured against them.
    if (k == Kind::Lines) out = {"positions", "strips", "widths", "colors"};
    if (k == Kind::Points) out = {"positions", "sizes", "colors"};
    for (const std::string& p : own_properties(k))
        if (p != "vertices" && p != "triangles" && p != "bounds") out.push_back(p);
    if (k == Kind::Mesh) {
        out.push_back("frustumculled");
        out.push_back("castshadow");
        out.push_back("receiveshadow");
        out.push_back("instances");
        out.push_back("instancecolors");
        out.push_back("outline");
        out.push_back("outlinecolor");
    }
    return out;
}

// The same, and what only an object with morph targets or weights holds.
std::vector<std::string> saved_properties(const Object& o) {
    std::vector<std::string> out = saved_properties(o.kind);
    if (o.kind == Kind::Scene && o.environment.texture == 0 && o.environment.path.empty())
        out.erase(std::remove_if(out.begin(), out.end(),
                                 [](const std::string& p) { return p.compare(0, 11, "environment") == 0; }),
                  out.end());
    // The light through a surface is written only when it differs from the start.
    if (is_lit(o.kind) && o.translucency == 0 && o.translucentcolor[0] == 255 && o.translucentcolor[1] == 255 &&
        o.translucentcolor[2] == 255)
        out.erase(std::remove_if(out.begin(), out.end(),
                                 [](const std::string& p) { return p.compare(0, 10, "translucen") == 0; }),
                  out.end());
    if (is_lit(o.kind) && o.triplanar == 0) out.erase(std::remove(out.begin(), out.end(), "triplanar"), out.end());
    if ((o.kind == Kind::Point || o.kind == Kind::Spot) && o.mindistance == 0.01)
        out.erase(std::remove(out.begin(), out.end(), "mindistance"), out.end());
    // The glow of each instance and the sorted faces are written only when a mesh has them.
    if (o.kind == Kind::Mesh && !o.instanceemissive.empty()) out.push_back("instanceemissive");
    if (o.kind == Kind::Mesh && o.sortfaces) out.push_back("sortfaces");
    if (o.kind == Kind::Texture && !o.files.empty()) out.push_back("files");
    if (o.kind == Kind::Texture && (o.picture_camera != 0 || o.picture_mirror != 0))
        for (const char* p : {"width", "height", "live"}) out.push_back(p);
    if (!o.morphs.empty()) out.push_back("morph");
    if (!o.weights.empty()) out.push_back("weights");
    if (o.kind == Kind::Geometry && !o.joints.empty()) out.push_back("joints");
    if (o.kind == Kind::Geometry && !o.jointweights.empty()) out.push_back("jointweights");
    if (o.kind == Kind::Mesh && !o.bones.empty()) {
        out.push_back("bones");
        out.push_back("bindmatrices");
    }
    if (o.kind == Kind::Clip) out = {"name", "tracks"};
    if (is_node(o.kind) && !o.animations.empty()) out.push_back("animations");
    return out;
}

using Places = std::unordered_map<int64_t, size_t>;

// What a tree refers to, each object once, in the order the tree reaches it.
struct Parts {
    std::vector<int64_t> textures, geometries, materials, clips;
    Places place;

    void take(std::vector<int64_t>& list, int64_t handle) {
        if (handle == 0 || !find(handle) || place.count(handle)) return;
        place[handle] = list.size();
        list.push_back(handle);
    }
};

// The nodes of a tree, a node before its children, children in their order.
}  // namespace

std::vector<Walked> walk(int64_t root, const char* fn) {
    std::vector<Walked> out;
    std::vector<Walked> todo{{root, 1}};
    while (!todo.empty()) {
        const Walked w = todo.back();
        todo.pop_back();
        const Object* o = find(w.handle);
        if (!o) continue;
        if (w.depth > kDeepestTree)
            fail(fn, "the tree below " + std::to_string(root) + " is more than " +
                     std::to_string(kDeepestTree) + " levels deep");
        out.push_back(w);
        for (size_t i = o->children.size(); i-- > 0;) todo.push_back({o->children[i], w.depth + 1});
    }
    return out;
}

namespace {

void number_out(std::string& out, double v, int64_t handle, const std::string& p, const char* fn) {
    if (!std::isfinite(v))
        fail(fn, "\"" + p + "\" is not finite and cannot be written (" + label_of(handle) + ")");
    out += json_number(v);
}

// One property as `"name": value`.
void property_out(std::string& out, int64_t handle, const std::string& p, const Places& places, const char* fn) {
    const Prop v = get(handle, p, fn);
    out += json_text(p);
    out += ": ";
    switch (v.type) {
        case Prop::Number: number_out(out, v.number, handle, p, fn); break;
        case Prop::Boolean: out += v.flag ? "true" : "false"; break;
        case Prop::Text: out += json_text(v.text); break;
        case Prop::Vector:
            out += '[';
            for (size_t i = 0; i < v.vector.size(); i++) {
                if (i) out += ", ";
                number_out(out, v.vector[i], handle, p, fn);
            }
            out += ']';
            break;
        case Prop::Handle: {
            auto found = places.find(v.handle);
            // A whole number that is no picture is a count, as the segments of a shape.
            if (!is_map_name(p) && p != "environment")
                out += std::to_string(v.handle);
            else if (found != places.end())
                out += "{\"texture\": " + std::to_string(found->second) + "}";
            else
                out += "\"\"";
            break;
        }
        case Prop::Texts:
            out += '[';
            for (size_t i = 0; i < v.texts.size(); i++) {
                if (i) out += ", ";
                out += json_text(v.texts[i]);
            }
            out += ']';
            break;
        case Prop::Weights:
            out += '{';
            for (size_t i = 0; i < v.weights.size(); i++) {
                if (i) out += ", ";
                out += json_text(v.weights[i].first) + ": ";
                number_out(out, v.weights[i].second, handle, p, fn);
            }
            out += '}';
            break;
        case Prop::Handles: {
            // The bones of a mesh, each as the place of its node in the tree.
            out += '[';
            for (size_t i = 0; i < v.handles.size(); i++) {
                auto found = places.find(v.handles[i]);
                if (found == places.end())
                    fail(fn, "the bone " + std::to_string(v.handles[i]) + " does not lie in the saved tree (" + label_of(handle) + ")");
                out += (i ? ", " : "") + std::to_string(found->second);
            }
            out += ']';
            break;
        }
        case Prop::Values: {
            out += '{';
            const auto& fields = v.records[0].fields;
            for (size_t i = 0; i < fields.size(); i++) {
                if (i) out += ", ";
                out += json_text(fields[i].first) + ": ";
                const Prop& held = fields[i].second;
                if (held.type == Prop::Number) { number_out(out, held.number, handle, p, fn); continue; }
                out += '[';
                for (size_t k = 0; k < held.vector.size(); k++) {
                    if (k) out += ", ";
                    number_out(out, held.vector[k], handle, p, fn);
                }
                out += ']';
            }
            out += '}';
            break;
        }
        case Prop::Records: {
            out += '[';
            bool first_record = true;
            for (const Record& r : v.records) {
                // An animation whose clip is gone is not written.
                bool held = true;
                for (const auto& field : r.fields)
                    if (field.second.type == Prop::Handle && !places.count(field.second.handle)) held = false;
                if (!held) continue;
                out += first_record ? "{" : ", {";
                first_record = false;
                for (size_t i = 0; i < r.fields.size(); i++) {
                    const Prop& value = r.fields[i].second;
                    if (i) out += ", ";
                    out += json_text(r.fields[i].first) + ": ";
                    switch (value.type) {
                        case Prop::Number: number_out(out, value.number, handle, p, fn); break;
                        case Prop::Boolean: out += value.flag ? "true" : "false"; break;
                        case Prop::Text: out += json_text(value.text); break;
                        case Prop::Handle: out += std::to_string(places.find(value.handle)->second); break;
                        case Prop::Texts:
                            out += '[';
                            for (size_t k = 0; k < value.texts.size(); k++) out += (k ? ", " : "") + json_text(value.texts[k]);
                            out += ']';
                            break;
                        case Prop::Vector:
                            out += '[';
                            for (size_t k = 0; k < value.vector.size(); k++) {
                                if (k) out += ", ";
                                number_out(out, value.vector[k], handle, p, fn);
                            }
                            out += ']';
                            break;
                        default: out += "null"; break;
                    }
                }
                out += '}';
            }
            out += ']';
            break;
        }
        case Prop::Morphs:
            out += '[';
            for (size_t i = 0; i < v.morphs.size(); i++) {
                const Morph& m = v.morphs[i];
                if (i) out += ", ";
                out += "{\"name\": " + json_text(m.name);
                for (const std::vector<double>* list : {&m.positions, &m.normals}) {
                    if (list == &m.normals && list->empty()) continue;
                    out += list == &m.positions ? ", \"positions\": [" : ", \"normals\": [";
                    for (size_t k = 0; k < list->size(); k++) {
                        if (k) out += ", ";
                        number_out(out, (*list)[k], handle, p, fn);
                    }
                    out += ']';
                }
                out += '}';
            }
            out += ']';
            break;
        default: out += "null"; break;
    }
}

// A texture, geometry or material as one line.
void part_out(std::string& out, int64_t handle, const Parts& parts, const char* fn) {
    const Object& o = *find(handle);
    out += '{';
    bool first = true;
    if (o.kind != Kind::Texture && o.kind != Kind::Clip) {
        out += "\"kind\": " + json_text(kind_name(o.kind));
        first = false;
    }
    for (const std::string& p : saved_properties(o)) {
        if (!first) out += ", ";
        first = false;
        property_out(out, handle, p, parts.place, fn);
    }
    if (o.held) out += ", \"data\": \"" + jdb_crypto::base64_encode(o.held->bytes.data(), o.held->bytes.size()) + "\"";
    out += '}';
}

void list_out(std::string& out, const char* name, const std::vector<int64_t>& list, const Parts& parts,
              const char* fn) {
    out += "  \"";
    out += name;
    out += "\": [";
    for (size_t i = 0; i < list.size(); i++) {
        out += i ? ",\n    " : "\n    ";
        part_out(out, list[i], parts, fn);
    }
    out += list.empty() ? "],\n" : "\n  ],\n";
}

std::string prefab_text(int64_t root, const char* fn) {
    const std::vector<Walked> nodes = walk(root, fn);
    Parts parts;
    // A node is known by its place in the tree, for the bones of a mesh.
    for (size_t i = 0; i < nodes.size(); i++) parts.place[nodes[i].handle] = i;
    for (const Walked& w : nodes) {
        const Object& o = *find(w.handle);
        for (const Animation& a : o.animations) {
            const Object* clip = find(a.clip);
            if (clip && clip->kind == Kind::Clip) parts.take(parts.clips, a.clip);
        }
        if (o.kind == Kind::Scene) parts.take(parts.textures, o.environment.texture);
        if (o.kind == Kind::Sprite) parts.take(parts.textures, o.maps[0].texture);
        if (o.kind != Kind::Mesh) continue;
        parts.take(parts.geometries, o.geometry);
        if (const Object* m = find(o.material)) {
            parts.take(parts.materials, o.material);
            for (const MapSlot& slot : m->maps) parts.take(parts.textures, slot.texture);
        }
    }

    std::string out = "{\n  \"prefab\": 1,\n";
    list_out(out, "textures", parts.textures, parts, fn);
    list_out(out, "geometries", parts.geometries, parts, fn);
    list_out(out, "materials", parts.materials, parts, fn);
    if (!parts.clips.empty()) list_out(out, "clips", parts.clips, parts, fn);
    out += "  \"root\": ";

    // The nodes come in the order they are written; a node closes the
    // brackets of the levels that end with it.
    for (size_t i = 0; i < nodes.size(); i++) {
        const int64_t h = nodes[i].handle;
        const Object& o = *find(h);
        const int depth = nodes[i].depth;
        if (i > 0) {
            out += '\n';
            out.append((size_t)depth * 2, ' ');
        }
        out += "{\"kind\": " + json_text(kind_name(o.kind));
        for (const char* p : {"name", "position", "quaternion", "scale", "visible"}) {
            out += ", ";
            property_out(out, h, p, parts.place, fn);
        }
        for (const std::string& p : saved_properties(o)) {
            if (o.kind == Kind::Mesh && p == "frustumculled") {
                for (const char* ref : {"geometry", "material"}) {
                    auto found = parts.place.find(ref[0] == 'g' ? o.geometry : o.material);
                    if (found != parts.place.end())
                        out += std::string(", \"") + ref + "\": " + std::to_string(found->second);
                }
            }
            out += ", ";
            property_out(out, h, p, parts.place, fn);
        }
        out += ", \"children\": [";
        const bool has_children = i + 1 < nodes.size() && nodes[i + 1].depth > depth;
        if (has_children) continue;
        out += "]}";
        const int next_depth = i + 1 < nodes.size() ? nodes[i + 1].depth : 1;
        for (int d = depth; d > next_depth; d--) out += "]}";
        if (i + 1 < nodes.size()) out += ',';
    }
    out += "\n}\n";
    return out;
}

// True for a part of a path that Windows takes for a device whatever folder
// it stands in: CON, PRN, AUX, NUL, COM0 to COM9, LPT0 to LPT9, CONIN$ and
// CONOUT$, in any case, also with an ending or blanks behind it.
bool is_device_name(const std::string& part) {
    std::string stem = part.substr(0, part.find('.'));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    for (char& c : stem)
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" || stem == "CONOUT$")
        return true;
    if (stem.compare(0, 3, "COM") != 0 && stem.compare(0, 3, "LPT") != 0) return false;
    const std::string digit = stem.substr(3);
    // The superscript digits 1, 2 and 3 count as the plain ones do.
    return (digit.size() == 1 && digit[0] >= '0' && digit[0] <= '9') || digit == "\xC2\xB9" || digit == "\xC2\xB2" ||
           digit == "\xC2\xB3";
}

// A picture in a file is a path or {"texture": n}, never the number of an
// object the program holds, and no path into the network or to a device:
// two slashes at its start, \??\, or the name of a device as one of its
// parts; a colon ends a part as a slash does.
void check_picture(const std::string& name, const Json& v, const char* fn) {
    if (v.type == Json::Number)
        fail(fn, "\"" + name + "\" must be a path or {\"texture\": n}, not a number");
    if (v.type != Json::Text || v.text.empty()) return;
    file_path(v.text, fn);
    const std::string& path = v.text;
    const bool first = path[0] == '/' || path[0] == '\\';
    const bool second = path.size() > 1 && (path[1] == '/' || path[1] == '\\');
    if (first && second)
        fail(fn, "the picture \"" + path + "\" of \"" + name + "\" is a path into the network, which a file may not name");
    if (names_device(path))
        fail(fn, "the picture \"" + path + "\" of \"" + name + "\" names a device, which a file may not name");
}

// The morph targets of a geometry as a file holds them: a list of objects
// with "name", "positions" and "normals".
Prop morphs_of(const Json& v, const char* fn) {
    Prop p;
    p.type = Prop::Morphs;
    if (v.type == Json::Numbers && v.numbers.empty()) return p;
    if (v.type != Json::Array) fail(fn, "\"morph\" must be a list of objects");
    for (const Json& entry : v.items) {
        if (entry.type != Json::Object) fail(fn, "\"morph\" must be a list of objects");
        Morph m;
        for (const auto& member : entry.members) {
            if (member.first == "name" && member.second.type == Json::Text) {
                m.name = member.second.text;
            } else if ((member.first == "positions" || member.first == "normals") && member.second.type == Json::Numbers) {
                (member.first == "positions" ? m.positions : m.normals) = member.second.numbers;
            } else {
                fail(fn, "a morph target has a \"name\", \"positions\" and \"normals\"; \"" + member.first + "\" is not one of them or has the wrong kind of value");
            }
        }
        p.morphs.push_back(std::move(m));
    }
    return p;
}

// The tracks of a clip or the animations of a node as a file holds them: a list of objects.
Prop records_of(const Json& v, const std::string& name, const char* fn) {
    Prop p;
    p.type = Prop::Records;
    if (v.type == Json::Numbers && v.numbers.empty()) return p;
    if (v.type != Json::Array) fail(fn, "\"" + name + "\" must be a list of objects");
    for (const Json& entry : v.items) {
        if (entry.type != Json::Object) fail(fn, "\"" + name + "\" must be a list of objects");
        Record r;
        for (const auto& member : entry.members) {
            Prop value;
            const Json& held = member.second;
            switch (held.type) {
                case Json::Number: value.type = Prop::Number; value.number = held.number; break;
                case Json::Bool: value.type = Prop::Boolean; value.flag = held.flag; break;
                case Json::Text: value.type = Prop::Text; value.text = held.text; break;
                case Json::Numbers: value.type = Prop::Vector; value.vector = held.numbers; break;
                case Json::Array:
                    value.type = Prop::Texts;
                    for (const Json& item : held.items) {
                        if (item.type != Json::Text)
                            fail(fn, "\"" + member.first + "\" in \"" + name + "\" must be a list of numbers or of strings");
                        value.texts.push_back(item.text);
                    }
                    break;
                default: fail(fn, "\"" + member.first + "\" in \"" + name + "\" has a value it cannot take");
            }
            r.fields.emplace_back(member.first, std::move(value));
        }
        p.records.push_back(std::move(r));
    }
    return p;
}

// Puts the handle of a clip in place of its place in the list, in every animation.
void place_clips(Prop& animations, const std::vector<int64_t>& clips, const char* fn) {
    for (Record& r : animations.records)
        for (auto& field : r.fields) {
            if (field.first != "clip") continue;
            const Prop& n = field.second;
            if (n.type != Prop::Number || !std::isfinite(n.number) || n.number != std::floor(n.number) || n.number < 0 ||
                n.number >= (double)clips.size())
                fail(fn, "the \"clip\" of an animation must be a place in \"clips\", which has " + std::to_string(clips.size()));
            field.second.number = (double)clips[(size_t)n.number];
        }
}

// What a drawn picture shows is a handle of the running program, which no file knows.
void check_texture_member(const std::string& name, const char* fn) {
    if (name == "camera" || name == "mirror" || name == "scene")
        fail(fn, "a file cannot name the \"" + name + "\" of a texture, set it after SCENE.LOAD");
}

Prop prop_of(const Json& v, const std::string& name, const char* fn) {
    Prop p;
    if (name == "morph") return morphs_of(v, fn);
    if (name == "tracks" || name == "animations") return records_of(v, name, fn);
    if (name == "files" && v.type == Json::Array) {
        p.type = Prop::Texts;
        for (const Json& item : v.items) {
            if (item.type != Json::Text) fail(fn, "\"files\" must be a list of paths");
            check_picture(name, item, fn);
            p.texts.push_back(item.text);
        }
        return p;
    }
    if (name == "values" && v.type == Json::Object) {
        p.type = Prop::Values;
        p.records.emplace_back();
        for (const auto& member : v.members) {
            Prop held;
            if (member.second.type == Json::Number) { held.type = Prop::Number; held.number = member.second.number; }
            else if (member.second.type == Json::Numbers) { held.type = Prop::Vector; held.vector = member.second.numbers; }
            p.records[0].fields.emplace_back(member.first, std::move(held));
        }
        return p;
    }
    if (name == "weights" && v.type == Json::Object) {
        p.type = Prop::Weights;
        for (const auto& member : v.members) {
            if (member.second.type != Json::Number) fail(fn, "the weight of \"" + member.first + "\" must be a number");
            p.weights.emplace_back(member.first, member.second.number);
        }
        return p;
    }
    switch (v.type) {
        case Json::Number: p.type = Prop::Number; p.number = v.number; break;
        case Json::Bool: p.type = Prop::Boolean; p.flag = v.flag; break;
        case Json::Text: p.type = Prop::Text; p.text = v.text; break;
        case Json::Numbers: p.type = Prop::Vector; p.vector = v.numbers; break;
        default: fail(fn, "\"" + name + "\" has a value a property cannot take");
    }
    return p;
}

// The place in a list a number names.
size_t place_in(const Json& v, size_t count, const char* what, const char* fn) {
    if (v.type != Json::Number || !std::isfinite(v.number) || v.number != std::floor(v.number) ||
        v.number < 0 || v.number >= (double)count)
        fail(fn, std::string("a place in \"") + what + "\" must be a whole number from 0 to " +
                 (count ? std::to_string(count - 1) : std::string("-1")) + " (the list has " +
                 std::to_string(count) + ")");
    return (size_t)v.number;
}

const Json& list_of(const Json& file, const char* name, const char* fn) {
    static const Json empty = [] { Json j; j.type = Json::Array; return j; }();
    const Json* list = file.member(name);
    if (!list) return empty;
    if (list->type == Json::Numbers && list->numbers.empty()) return empty;
    if (list->type != Json::Array) fail(fn, std::string("\"") + name + "\" must be a list of objects");
    return *list;
}

std::string kind_in(const Json& entry, const char* where, const char* fn) {
    if (entry.type != Json::Object) fail(fn, std::string("an entry of ") + where + " must be an object");
    const Json* kind = entry.member("kind");
    if (!kind || kind->type != Json::Text) fail(fn, std::string("an entry of ") + where + " has no \"kind\"");
    return kind->text;
}

int64_t load_prefab(const Json& file, const std::string& path, Made& made, const char* fn) {
    if (file.type != Json::Object) fail(fn, "a prefab must be an object");
    for (const auto& m : file.members)
        if (m.first != "prefab" && m.first != "textures" && m.first != "geometries" && m.first != "materials" &&
            m.first != "clips" && m.first != "root")
            fail(fn, "a prefab has no member \"" + m.first + "\"");
    const Json* version = file.member("prefab");
    if (!version || version->type != Json::Number || version->number != 1)
        fail(fn, "\"prefab\" must be 1, the version of the layout");
    const Json* root = file.member("root");
    if (!root) fail(fn, "a prefab needs a \"root\"");

    for (const Json& entry : list_of(file, "textures", fn).items) {
        if (entry.type != Json::Object) fail(fn, "an entry of \"textures\" must be an object");
        const int64_t h = create("texture", fn);
        made.textures.push_back(h);
        const Json* data = nullptr;
        for (const auto& m : entry.members) {
            if (m.first == "data") { data = &m.second; continue; }
            check_texture_member(m.first, fn);
            if (m.first == "file") check_picture(m.first, m.second, fn);
            set(h, m.first, prop_of(m.second, m.first, fn), fn);
        }
        if (data) {
            if (data->type != Json::Text) fail(fn, "\"data\" of a texture must be base64 text");
            bool valid = false;
            std::string bytes = jdb_crypto::base64_decode(data->text.data(), data->text.size(), &valid);
            if (!valid || bytes.empty()) fail(fn, "the \"data\" of a texture is not base64 text");
            Object& o = *find(h);
            if (!o.file.empty() || !o.files.empty()) fail(fn, "a texture has a picture file or \"data\", not both");
            o.held = hold_picture(std::move(bytes), "", "",
                                  "the \"data\" of texture " + std::to_string(made.textures.size() - 1) + " in " + path);
        }
    }

    for (const Json& entry : list_of(file, "geometries", fn).items) {
        const std::string kind = kind_in(entry, "\"geometries\"", fn);
        const int64_t h = create(kind, fn);
        made.geometries.push_back(h);
        if (!is_geometry(find(h)->kind)) fail(fn, "\"" + kind + "\" in \"geometries\" is not a geometry");
        // The other arrays of a "geometry" are measured against its vertices.
        if (const Json* positions = entry.member("positions"))
            set(h, "positions", prop_of(*positions, "positions", fn), fn);
        for (const auto& m : entry.members)
            if (m.first != "kind" && m.first != "positions") set(h, m.first, prop_of(m.second, m.first, fn), fn);
    }

    for (const Json& entry : list_of(file, "materials", fn).items) {
        const std::string kind = kind_in(entry, "\"materials\"", fn);
        const int64_t h = create(kind, fn);
        made.materials.push_back(h);
        if (!is_material(find(h)->kind)) fail(fn, "\"" + kind + "\" in \"materials\" is not a material");
        for (const auto& m : entry.members) {
            if (m.first == "kind") continue;
            if (is_map_name(m.first)) check_picture(m.first, m.second, fn);
            if (is_map_name(m.first) && m.second.type == Json::Object) {
                const Json* n = m.second.member("texture");
                if (!n || m.second.members.size() != 1)
                    fail(fn, "\"" + m.first + "\" must be a path or {\"texture\": n}");
                Prop p;
                p.type = Prop::Number;
                p.number = (double)made.textures[place_in(*n, made.textures.size(), "textures", fn)];
                set(h, m.first, p, fn);
            } else {
                set(h, m.first, prop_of(m.second, m.first, fn), fn);
            }
        }
    }

    for (const Json& entry : list_of(file, "clips", fn).items) {
        if (entry.type != Json::Object) fail(fn, "an entry of \"clips\" must be an object");
        const int64_t h = create("clip", fn);
        made.clips.push_back(h);
        for (const auto& m : entry.members) set(h, m.first, prop_of(m.second, m.first, fn), fn);
    }

    struct Open {
        const Json* json;
        int64_t parent;
        int depth;
    };
    std::vector<Open> todo{{root, 0, 1}};
    int64_t top = 0;
    // The bones of a mesh name nodes by their place, so they wait for the whole tree.
    struct Skin { int64_t mesh; const Json* bones; const Json* bind; };
    std::vector<Skin> skins;
    const size_t first_node = made.nodes.size();
    while (!todo.empty()) {
        const Open now = todo.back();
        todo.pop_back();
        if (now.depth > kDeepestTree)
            fail(fn, "the tree is more than " + std::to_string(kDeepestTree) + " levels deep");
        const std::string kind = kind_in(*now.json, "the tree", fn);
        const int64_t h = create(kind, fn);
        made.nodes.push_back(h);
        const Kind k = find(h)->kind;
        if (!is_node(k)) fail(fn, "\"" + kind + "\" in the tree is not a node");
        if (now.json->member("rotation") && now.json->member("quaternion"))
            fail(fn, "a node has \"rotation\" or \"quaternion\", not both");
        const Json* children = nullptr;
        // The other arrays of a "lines" or "points" node are measured against its vertices.
        const Json* positions = (k == Kind::Lines || k == Kind::Points) ? now.json->member("positions") : nullptr;
        if (positions) set(h, "positions", prop_of(*positions, "positions", fn), fn);
        for (const auto& m : now.json->members) {
            if (m.first == "kind" || (positions && m.first == "positions")) continue;
            if (m.first == "children") { children = &m.second; continue; }
            if (m.first == "lookat") fail(fn, "a node in a prefab has no member \"lookat\"");
            if (m.first == "font" || (k == Kind::Emitter && m.first == "map")) check_picture(m.first, m.second, fn);
            if (k == Kind::Mesh && (m.first == "bones" || m.first == "bindmatrices")) {
                if (skins.empty() || skins.back().mesh != h) skins.push_back({h, nullptr, nullptr});
                (m.first == "bones" ? skins.back().bones : skins.back().bind) = &m.second;
                continue;
            }
            if (m.first == "animations") {
                Prop animations = prop_of(m.second, m.first, fn);
                place_clips(animations, made.clips, fn);
                set(h, m.first, animations, fn);
                continue;
            }
            if (m.first == "environment" || (k == Kind::Sprite && m.first == "map")) {
                check_picture(m.first, m.second, fn);
                if (m.second.type == Json::Object) {
                    const Json* n = m.second.member("texture");
                    if (!n || m.second.members.size() != 1)
                        fail(fn, "\"" + m.first + "\" must be a path or {\"texture\": n}");
                    Prop p;
                    p.type = Prop::Number;
                    p.number = (double)made.textures[place_in(*n, made.textures.size(), "textures", fn)];
                    set(h, m.first, p, fn);
                    continue;
                }
            }
            if (k == Kind::Mesh && (m.first == "geometry" || m.first == "material")) {
                const bool shape = m.first == "geometry";
                const std::vector<int64_t>& list = shape ? made.geometries : made.materials;
                Prop p;
                p.type = Prop::Number;
                p.number = (double)list[place_in(m.second, list.size(), shape ? "geometries" : "materials", fn)];
                set(h, m.first, p, fn);
                continue;
            }
            set(h, m.first, prop_of(m.second, m.first, fn), fn);
        }
        if (now.parent != 0) add(now.parent, h, fn);
        else top = h;
        if (children) {
            if (children->type == Json::Numbers && !children->numbers.empty())
                fail(fn, "\"children\" must be a list of nodes");
            if (children->type != Json::Array && children->type != Json::Numbers)
                fail(fn, "\"children\" must be a list of nodes");
            // Pushed backwards, so the first child is made first and the
            // children of a node keep their order.
            for (size_t i = children->items.size(); i-- > 0;)
                todo.push_back({&children->items[i], h, now.depth + 1});
        }
    }
    for (const Skin& skin : skins) {
        if (!skin.bones) fail(fn, "a mesh has \"bindmatrices\" without \"bones\"");
        if (skin.bones->type != Json::Numbers) fail(fn, "\"bones\" must be a list of places in the tree");
        Prop bones;
        bones.type = Prop::Vector;
        const size_t count = made.nodes.size() - first_node;
        for (const double d : skin.bones->numbers) {
            if (!std::isfinite(d) || d != std::floor(d) || d < 0 || d >= (double)count)
                fail(fn, "a bone must be the place of a node in the tree, which has " + std::to_string(count));
            bones.vector.push_back((double)made.nodes[first_node + (size_t)d]);
        }
        set(skin.mesh, "bones", bones, fn);
        if (skin.bind) set(skin.mesh, "bindmatrices", prop_of(*skin.bind, "bindmatrices", fn), fn);
    }
    // What no mesh of the tree uses is let go: nothing would name it. A
    // material goes before the textures only it used.
    for (const std::vector<int64_t>* list : {&made.materials, &made.geometries, &made.textures})
        for (const int64_t h : *list) {
            const Object* o = find(h);
            if (o && o->users == 0) free_object(h, fn);
        }
    return top;
}

}  // namespace

bool names_device(const std::string& path) {
    if (path.compare(0, 4, "\\??\\") == 0 || path.compare(0, 4, "/??/") == 0) return true;
    for (size_t from = 0; from <= path.size();) {
        size_t to = path.find_first_of("/\\:", from);
        if (to == std::string::npos) to = path.size();
        if (is_device_name(path.substr(from, to - from))) return true;
        from = to + 1;
    }
    return false;
}

Prop animations_of(const Json& v, const std::vector<int64_t>& clips, const char* fn) {
    Prop animations = records_of(v, "animations", fn);
    place_clips(animations, clips, fn);
    return animations;
}

Made::~Made() {
    if (keep) return;
    for (const int64_t h : nodes)
        if (Object* o = find(h)) {
            o->children.clear();
            o->parent = 0;
        }
    for (std::vector<int64_t>* list : {&nodes, &materials, &geometries, &textures, &clips})
        for (size_t i = list->size(); i-- > 0;) {
            try {
                if (find((*list)[i])) free_object((*list)[i], "SCENE.LOAD");
            } catch (...) {
            }
        }
}

std::string entry_json(int64_t handle, const std::unordered_map<int64_t, size_t>& texture_place,
                       const std::string& more, const char* fn, const std::vector<std::string>& skip) {
    const Object& o = object_at(handle, fn);
    std::string out = "{";
    bool first = true;
    if (o.kind != Kind::Texture) {
        out += "\"kind\": " + json_text(kind_name(o.kind));
        first = false;
    }
    std::vector<std::string> names;
    if (is_node(o.kind)) names = {"name", "position", "quaternion", "scale", "visible"};
    for (const std::string& p : saved_properties(o)) names.push_back(p);
    for (const std::string& p : names) {
        if (std::find(skip.begin(), skip.end(), p) != skip.end()) continue;
        if (!first) out += ", ";
        first = false;
        property_out(out, handle, p, texture_place, fn);
    }
    out += more;
    out += '}';
    return out;
}

void apply_entry(int64_t handle, const Json& entry, const std::function<int64_t(const Json&)>& texture_at,
                 const std::vector<std::string>& skip, const char* fn) {
    auto skipped = [&](const std::string& name) {
        if (name == "kind") return true;
        for (const std::string& s : skip)
            if (s == name) return true;
        return false;
    };
    // The other arrays of a "geometry" are measured against its vertices.
    if (const Json* positions = entry.member("positions"))
        if (!skipped("positions")) set(handle, "positions", prop_of(*positions, "positions", fn), fn);
    for (const auto& m : entry.members) {
        if (skipped(m.first) || m.first == "positions") continue;
        if (find(handle)->kind == Kind::Texture) check_texture_member(m.first, fn);
        if (is_map_name(m.first) || m.first == "file" || m.first == "font" || m.first == "environment")
            check_picture(m.first, m.second, fn);
        if (is_map_name(m.first) && m.second.type == Json::Object) {
            const Json* n = m.second.member("texture");
            if (!n || m.second.members.size() != 1)
                fail(fn, "\"" + m.first + "\" must be a path or {\"texture\": n}");
            Prop p;
            p.type = Prop::Number;
            p.number = (double)texture_at(*n);
            set(handle, m.first, p, fn);
        } else {
            set(handle, m.first, prop_of(m.second, m.first, fn), fn);
        }
    }
}

void save(int64_t node, const std::string& path, const char* fn) {
    const Object& top = object_at(node, fn);
    if (!is_node(top.kind))
        fail(fn, "the first argument must be a node, " + std::to_string(node) + " is a \"" +
                 kind_name(top.kind) + "\"");
    const std::string ending = ending_of(path);
    if (ending == ".gltf" || ending == ".glb") {
        save_gltf(node, path, ending == ".glb", fn);
        return;
    }
    if (ending != ".json")
        fail(fn, "the path must end in .json, .gltf or .glb, \"" + path + "\" does not");
    const std::string text = prefab_text(node, fn);
    if (text.size() > kMostFileBytes)
        fail(fn, "the prefab would have " + std::to_string(text.size()) + " bytes, a file to load has at most " +
                 std::to_string(kMostFileBytes));
    // What SCENE.LOAD would refuse is not written.
    json_parse(text, fn);
    write_file(path, text, fn);
}

int64_t load(const std::string& path, const char* fn) {
    const std::string ending = ending_of(path);
    if (ending != ".json" && ending != ".gltf" && ending != ".glb")
        fail(fn, "the path must end in .json, .gltf or .glb, \"" + path + "\" does not");
    Made made;
    try {
        int64_t top = 0;
        if (ending == ".json") {
            const Json file = json_parse(read_file(path, kMostFileBytes, fn), fn);
            top = load_prefab(file, path, made, fn);
        } else {
            top = load_gltf(path, made, fn);
        }
        made.keep = true;
        return top;
    } catch (const jdError& e) {
        const std::string said = e.what();
        if (said.find(path) != std::string::npos) throw;
        throw jdError(e.code, said + ", in \"" + path + "\"");
    } catch (const std::bad_alloc&) {
        fail(fn, "not enough memory to load \"" + path + "\"");
    }
}

}  // namespace scene
#endif
