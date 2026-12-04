#pragma once

// Trees of SCENE.* as files: the prefab JSON of SCENE.SAVE and SCENE.LOAD,
// and the JSON reader and writer they are made of. No GL and no VM types.

#include <cstdint>
#include <string>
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

// The whole file as bytes; raises when it cannot be read or is larger than
// `most` bytes.
std::string read_file(const std::string& path, size_t most, const char* fn);
// Writes the bytes; a file that could not be written whole is removed.
void write_file(const std::string& path, const std::string& bytes, const char* fn);

// The ending of a path in small letters, with its dot.
std::string ending_of(const std::string& path);

// Writes the node and everything below it into the file the ending of the
// path names.
void save(int64_t node, const std::string& path, const char* fn);
// Makes the tree a file holds and answers its top node.
int64_t load(const std::string& path, const char* fn);

}  // namespace scene
