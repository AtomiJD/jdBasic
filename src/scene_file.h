#pragma once

// Trees of SCENE.* as files: the prefab JSON of SCENE.SAVE and SCENE.LOAD,
// and the JSON reader and writer they are made of. No GL and no VM types.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scene {

// A JSON value. An array that holds only numbers keeps them in `numbers`.
struct Json {
    enum Type { Null, Bool, Number, Text, Array, Numbers, Object } type = Null;
    bool flag = false;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::vector<double> numbers;
    std::vector<std::pair<std::string, Json>> members;

    const Json* member(const char* name) const;
    // The count of an Array or of Numbers.
    size_t count() const { return type == Numbers ? numbers.size() : items.size(); }
};

// Reads JSON text; raises a jdError that starts with `fn` and says where the
// text stops being JSON.
Json json_parse(const std::string& text, const char* fn);

// A number with the digits it needs to read back as the same value, with a
// dot whatever the locale says. The number must be finite.
std::string json_number(double v);
// A string with its quotes and escapes.
std::string json_text(const std::string& s);

// The path a text names. Raises for text that is not valid UTF-8 or holds a
// NUL character, which no file function takes.
std::filesystem::path file_path(const std::string& text, const char* fn);

// The whole file as bytes; raises when it cannot be read or is larger than
// `most` bytes.
std::string read_file(const std::string& path, size_t most, const char* fn);
// Writes the bytes beside the target as .part and moves them over it; a file
// that could not be written whole is removed, and a file that already has
// the name .part is left as it is.
void write_file(const std::string& path, const std::string& bytes, const char* fn);

// True for a path that names a device of Windows on any system: one that
// begins with \??\, or has a part, between slashes or colons, that is CON,
// PRN, AUX, NUL, COM0 to COM9, LPT0 to LPT9, CONIN$ or CONOUT$, with or
// without an ending.
bool names_device(const std::string& path);

// The ending of a path in small letters, with its dot.
std::string ending_of(const std::string& path);

// A node of a tree with its level, the top node at 1.
struct Walked {
    int64_t handle;
    int depth;
};
// The nodes of a tree, a node before its children, children in their order.
// Raises for a tree of more than 200 levels.
std::vector<Walked> walk(int64_t root, const char* fn);

// Everything a load has made so far; it is freed again unless `keep` is set.
struct Made {
    std::vector<int64_t> nodes, materials, geometries, textures, clips;
    bool keep = false;
    ~Made();
};

// An object as the JSON object a prefab holds for it: "kind" (not for a
// texture), for a node name, position, quaternion, scale and visible, then
// the properties of its kind. A picture that is a texture is written as
// {"texture": n} with the place `texture_place` has for its handle.
// `more` is put before the closing brace as it is. The properties `skip`
// names are left out. The clip of an animation is written as the place
// `texture_place` has for its handle.
std::string entry_json(int64_t handle, const std::unordered_map<int64_t, size_t>& texture_place,
                       const std::string& more, const char* fn, const std::vector<std::string>& skip = {});
// Writes the members of such an object to `handle`, all but "kind" and
// those `skip` names. `texture_at` answers the handle for {"texture": n},
// or 0 for none.
void apply_entry(int64_t handle, const Json& entry, const std::function<int64_t(const Json&)>& texture_at,
                 const std::vector<std::string>& skip, const char* fn);

// The "animations" of a node as a file holds them, each "clip" a place in `clips`.
struct Prop;
Prop animations_of(const Json& v, const std::vector<int64_t>& clips, const char* fn);

// The glTF side, in scene_gltf.cpp.
void save_gltf(int64_t node, const std::string& path, bool binary, const char* fn);
int64_t load_gltf(const std::string& path, Made& made, const char* fn);

// Writes the node and everything below it into the file the ending of the
// path names.
void save(int64_t node, const std::string& path, const char* fn);
// Makes the tree a file holds and answers its top node.
int64_t load(const std::string& path, const char* fn);

}  // namespace scene
