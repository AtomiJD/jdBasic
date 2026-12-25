#ifdef OPENGL
#include "scene_file.h"
#include "scene_core.h"
#include "errors.h"
#include "jdb_crypto.h"

#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <tuple>
#include <unordered_map>

namespace {

// atof with a dot whatever the locale says.
double plain_atof(const char* text) {
    const struct lconv* lc = std::localeconv();
    const char point = lc && lc->decimal_point && lc->decimal_point[0] ? lc->decimal_point[0] : '.';
    if (point == '.') return std::atof(text);
    std::string copy(text);
    for (char& c : copy)
        if (c == '.') c = point;
    return std::atof(copy.c_str());
}

}  // namespace

#define CGLTF_ATOF(str) plain_atof(str)
#define CGLTF_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "../libs/cgltf/cgltf.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#ifdef MESHOPT
#include "../libs/meshoptimizer/meshoptimizer.h"
#endif

namespace scene {

namespace {

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

const size_t kMostGltfBytes = 1024u * 1024u * 1024u;
const int kDeepestTree = 200;
// The JSON text of a glTF file; the reader keeps 32 bytes for each of its tokens.
const size_t kMostGltfJson = 64u * 1024u * 1024u;
// What one load may make: objects, and vertices and indices in all its geometries.
const size_t kMostObjects = 1000000;
const size_t kMostLoadedNumbers = 4 * kMostVertices;
// The most bytes the paths and names in the tracks of all animations of a file take.
const size_t kMostTrackBytes = 256u * 1024u * 1024u;
const double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------- writing

void put_u32(std::string& out, uint32_t v) {
    const char b[4] = {(char)(v & 255), (char)((v >> 8) & 255), (char)((v >> 16) & 255), (char)((v >> 24) & 255)};
    out.append(b, 4);
}

void put_f32(std::string& out, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    put_u32(out, bits);
}

std::string numbers_json(const double* v, size_t n) {
    std::string out = "[";
    for (size_t i = 0; i < n; i++) {
        if (i) out += ", ";
        out += json_number(v[i]);
    }
    out += ']';
    return out;
}

// A path as a relative URI: forward slashes, blanks and percent signs escaped.
std::string uri_of(const std::string& generic_path) {
    std::string out;
    for (const char c : generic_path) {
        if (c == ' ') out += "%20";
        else if (c == '%') out += "%25";
        else if (c == '\\') out += '/';
        else out += c;
    }
    return out;
}

struct GeometryRefs {
    bool drawn = false;
    size_t position = 0, normal = 0, uv = 0, color = 0, index = 0;
    bool has_normal = false, has_uv = false, has_color = false;
    size_t joints = 0, shares = 0;
    bool has_skin = false;
    // the accessors of each morph target: its positions, and its normals or -1
    std::vector<std::pair<size_t, long long>> targets;
    std::vector<std::string> target_names;
};

struct Writer {
    const char* fn;
    std::filesystem::path folder;
    std::string bin;
    std::vector<std::string> accessors, views, meshes, materials, textures, images, samplers, cameras, lights;
    std::vector<std::string> skins, animations;
    // The glTF animation of a clip, by its handle.
    std::unordered_map<int64_t, size_t> clip_of;
    std::unordered_map<int64_t, GeometryRefs> geometries;
    std::map<std::pair<int64_t, int64_t>, size_t> mesh_of;
    std::unordered_map<int64_t, size_t> material_of;
    // A texture object by its handle; a path by its text.
    std::unordered_map<int64_t, size_t> texture_of;
    std::unordered_map<std::string, size_t> path_texture_of;
    // The glTF image of a picture held in memory.
    std::unordered_map<const HeldPicture*, size_t> image_of;
    bool uses_unlit = false, uses_transform = false, uses_transmission = false;

    size_t view(size_t offset, size_t length, int target) {
        views.push_back("{\"buffer\": 0, \"byteOffset\": " + std::to_string(offset) + ", \"byteLength\": " +
                        std::to_string(length) + ", \"target\": " + std::to_string(target) + "}");
        return views.size() - 1;
    }

    void finite(double v, int64_t handle, const char* what) {
        if (!std::isfinite(v))
            fail(fn, std::string("\"") + what + "\" is not finite and cannot be written (" + label_of(handle) + ")");
    }

    const GeometryRefs& geometry(int64_t handle) {
        auto found = geometries.find(handle);
        if (found != geometries.end()) return found->second;
        GeometryRefs refs;
        const Shape& s = shape_of(*find(handle));
        const size_t n = s.positions.size() / 3;
        if (n > 0 && s.indices.size() >= 3) {
            refs.drawn = true;
            float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
            size_t at = bin.size();
            for (size_t i = 0; i < n * 3; i++) {
                finite(s.positions[i], handle, "positions");
                const float f = (float)s.positions[i];
                if (!std::isfinite(f))
                    fail(fn, "a position is too large for a 32 bit number (" + label_of(handle) + ")");
                if (i < 3 || f < lo[i % 3]) lo[i % 3] = f;
                if (i < 3 || f > hi[i % 3]) hi[i % 3] = f;
                put_f32(bin, f);
            }
            const double lo_d[3] = {lo[0], lo[1], lo[2]}, hi_d[3] = {hi[0], hi[1], hi[2]};
            accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 12, 34962)) +
                                ", \"componentType\": 5126, \"count\": " + std::to_string(n) +
                                ", \"type\": \"VEC3\", \"min\": " + numbers_json(lo_d, 3) + ", \"max\": " +
                                numbers_json(hi_d, 3) + "}");
            refs.position = accessors.size() - 1;
            if (s.normals.size() == n * 3) {
                at = bin.size();
                for (const float f : s.normals) {
                    finite(f, handle, "normals");
                    put_f32(bin, f);
                }
                accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 12, 34962)) +
                                    ", \"componentType\": 5126, \"count\": " + std::to_string(n) +
                                    ", \"type\": \"VEC3\"}");
                refs.normal = accessors.size() - 1;
                refs.has_normal = true;
            }
            // A "geometry" without uvs of its own is drawn with zeros; those are not written.
            const Object& held = *find(handle);
            const bool own_uvs = held.kind != Kind::Geometry || !held.uvs.empty();
            if (own_uvs && s.uvs.size() == n * 2) {
                at = bin.size();
                for (size_t i = 0; i < n * 2; i++) {
                    finite(s.uvs[i], handle, "uvs");
                    put_f32(bin, i % 2 == 1 ? 1.0f - s.uvs[i] : s.uvs[i]);
                }
                accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 8, 34962)) +
                                    ", \"componentType\": 5126, \"count\": " + std::to_string(n) +
                                    ", \"type\": \"VEC2\"}");
                refs.uv = accessors.size() - 1;
                refs.has_uv = true;
            }
            if (held.kind == Kind::Geometry && s.colors.size() == n * 3) {
                at = bin.size();
                for (size_t i = 0; i < n * 3; i++) put_f32(bin, s.colors[i]);
                accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 12, 34962)) +
                                    ", \"componentType\": 5126, \"count\": " + std::to_string(n) +
                                    ", \"type\": \"VEC3\"}");
                refs.color = accessors.size() - 1;
                refs.has_color = true;
            }
            at = bin.size();
            const size_t n_index = s.indices.size() - s.indices.size() % 3;
            for (size_t i = 0; i < n_index; i++) put_u32(bin, s.indices[i]);
            accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n_index * 4, 34963)) +
                                ", \"componentType\": 5125, \"count\": " + std::to_string(n_index) +
                                ", \"type\": \"SCALAR\"}");
            refs.index = accessors.size() - 1;
            if (held.kind == Kind::Geometry && held.joints.size() == n * 4 && held.jointweights.size() == n * 4) {
                at = bin.size();
                for (const double joint : held.joints) {
                    const unsigned place = (unsigned)joint;
                    bin += (char)(place & 255);
                    bin += (char)((place >> 8) & 255);
                }
                accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 8, 34962)) +
                                    ", \"componentType\": 5123, \"count\": " + std::to_string(n) + ", \"type\": \"VEC4\"}");
                refs.joints = accessors.size() - 1;
                at = bin.size();
                for (const double share : held.jointweights) put_f32(bin, (float)share);
                accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 16, 34962)) +
                                    ", \"componentType\": 5126, \"count\": " + std::to_string(n) + ", \"type\": \"VEC4\"}");
                refs.shares = accessors.size() - 1;
                refs.has_skin = true;
            }
            if (held.kind == Kind::Geometry) {
                for (const Morph& m : held.morphs) {
                    if (m.positions.size() != n * 3) continue;
                    float least[3] = {0, 0, 0}, most[3] = {0, 0, 0};
                    at = bin.size();
                    for (size_t i = 0; i < n * 3; i++) {
                        const float f = (float)m.positions[i];
                        if (!std::isfinite(f))
                            fail(fn, "a morph target is too large for a 32 bit number (" + label_of(handle) + ")");
                        if (i < 3 || f < least[i % 3]) least[i % 3] = f;
                        if (i < 3 || f > most[i % 3]) most[i % 3] = f;
                        put_f32(bin, f);
                    }
                    const double least_d[3] = {least[0], least[1], least[2]}, most_d[3] = {most[0], most[1], most[2]};
                    accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 12, 34962)) +
                                        ", \"componentType\": 5126, \"count\": " + std::to_string(n) +
                                        ", \"type\": \"VEC3\", \"min\": " + numbers_json(least_d, 3) + ", \"max\": " +
                                        numbers_json(most_d, 3) + "}");
                    const size_t moved = accessors.size() - 1;
                    long long turned = -1;
                    if (m.normals.size() == n * 3) {
                        at = bin.size();
                        for (const double d : m.normals) {
                            const float f = (float)d;
                            if (!std::isfinite(f))
                                fail(fn, "a morph target is too large for a 32 bit number (" + label_of(handle) + ")");
                            put_f32(bin, f);
                        }
                        accessors.push_back("{\"bufferView\": " + std::to_string(view(at, n * 12, 34962)) +
                                            ", \"componentType\": 5126, \"count\": " + std::to_string(n) +
                                            ", \"type\": \"VEC3\"}");
                        turned = (long long)accessors.size() - 1;
                    }
                    refs.targets.emplace_back(moved, turned);
                    refs.target_names.push_back(m.name);
                }
            }
            check_size();
        }
        return geometries[handle] = refs;
    }

    void check_size() const {
        if (bin.size() > kMostGltfBytes)
            fail(fn, "the numbers of the meshes and the pictures take more than " + std::to_string(kMostGltfBytes) + " bytes");
    }

    // The glTF image of a picture held in memory, its bytes in the binary part.
    size_t image(const HeldPicture& held) {
        auto found = image_of.find(&held);
        if (found != image_of.end()) return found->second;
        while (bin.size() % 4 != 0) bin += '\0';
        views.push_back("{\"buffer\": 0, \"byteOffset\": " + std::to_string(bin.size()) + ", \"byteLength\": " +
                        std::to_string(held.bytes.size()) + "}");
        bin += held.bytes;
        while (bin.size() % 4 != 0) bin += '\0';
        check_size();
        images.push_back("{" + (held.name.empty() ? "" : "\"name\": " + json_text(held.name) + ", ") +
                         "\"bufferView\": " + std::to_string(views.size() - 1) + ", \"mimeType\": " + json_text(held.mime) + "}");
        return image_of[&held] = images.size() - 1;
    }

    // The glTF texture for one picture of a material, or -1 without one.
    long long texture(const Object& material, int slot) {
        const MapSlot& held = material.maps[slot];
        const Lookup look = lookup_of(material, slot);
        if (look.file.empty() && !look.held) return -1;
        const bool object = held.texture != 0 && find(held.texture);
        if (object) {
            auto found = texture_of.find(held.texture);
            if (found != texture_of.end()) return (long long)found->second;
        } else {
            auto found = path_texture_of.find(look.file);
            if (found != path_texture_of.end()) return (long long)found->second;
        }
        size_t source = 0;
        if (look.held) {
            source = image(*look.held);
        } else {
            std::error_code ec;
            const std::filesystem::path named = file_path(look.file, fn);
            std::filesystem::path picture = std::filesystem::absolute(named, ec);
            std::filesystem::path relative = ec ? named : picture.lexically_relative(folder);
            if (relative.empty()) relative = named;
            images.push_back("{\"uri\": " + json_text(uri_of(relative.generic_u8string())) + "}");
            source = images.size() - 1;
        }
        static const int wraps[3] = {10497, 33071, 33648};
        const int mag = look.nearest ? 9728 : 9729;
        const int min = look.mipmaps ? (look.nearest ? 9984 : 9987) : mag;
        samplers.push_back("{\"magFilter\": " + std::to_string(mag) + ", \"minFilter\": " + std::to_string(min) +
                           ", \"wrapS\": " + std::to_string(wraps[look.wraps]) + ", \"wrapT\": " +
                           std::to_string(wraps[look.wrapt]) + "}");
        std::string entry = "{\"sampler\": " + std::to_string(samplers.size() - 1) + ", \"source\": " +
                            std::to_string(source);
        if (object) entry += ", \"extras\": {\"scene\": " + entry_json(held.texture, {}, "", fn) + "}";
        entry += '}';
        textures.push_back(entry);
        const size_t place = textures.size() - 1;
        if (object) texture_of[held.texture] = place;
        else path_texture_of[look.file] = place;
        return (long long)place;
    }

    // A textureInfo for one picture, or "" without one. `more` is put inside.
    std::string texture_info(const Object& material, int slot, const std::string& more) {
        const long long place = texture(material, slot);
        if (place < 0) return "";
        const Lookup look = lookup_of(material, slot);
        std::string out = "{\"index\": " + std::to_string(place) + more;
        if (look.repeat[0] != 1 || look.repeat[1] != 1 || look.offset[0] != 0 || look.offset[1] != 0) {
            // v runs the other way in glTF, so the offset along v is counted from the other edge.
            const double offset[2] = {look.offset[0], 1.0 - look.repeat[1] - look.offset[1]};
            if (!std::isfinite(offset[1])) fail(fn, "the offset of a picture is too large to be written");
            out += ", \"extensions\": {\"KHR_texture_transform\": {\"offset\": " + numbers_json(offset, 2) +
                   ", \"scale\": " + numbers_json(look.repeat, 2) + "}}";
            uses_transform = true;
        }
        out += '}';
        return out;
    }

    size_t material(int64_t handle) {
        auto found = material_of.find(handle);
        if (found != material_of.end()) return found->second;
        const Object& m = *find(handle);
        const bool lit = is_lit(m.kind);
        const bool plain = m.kind == Kind::Normal;
        const double base[4] = {plain ? 1 : m.color[0] / 255.0, plain ? 1 : m.color[1] / 255.0,
                                plain ? 1 : m.color[2] / 255.0, plain ? 1 : m.opacity};
        for (const double c : base) finite(c, handle, "color");
        const double metal = m.kind == Kind::Standard || m.kind == Kind::Shader ? m.metalness : 0;
        const double rough = m.kind == Kind::Standard || m.kind == Kind::Shader ? m.roughness : 1;
        finite(metal, handle, "metalness");
        finite(rough, handle, "roughness");
        std::string out = "{\"pbrMetallicRoughness\": {\"baseColorFactor\": " + numbers_json(base, 4) +
                          ", \"metallicFactor\": " + json_number(metal) + ", \"roughnessFactor\": " + json_number(rough);
        if (!plain) {
            const std::string color_map = texture_info(m, ColorMap, "");
            if (!color_map.empty()) out += ", \"baseColorTexture\": " + color_map;
        }
        if (m.kind == Kind::Standard || m.kind == Kind::Shader) {
            const Lookup rough_map = lookup_of(m, RoughnessMap);
            const int slot = rough_map.file.empty() && !rough_map.held ? MetalnessMap : RoughnessMap;
            const std::string both = texture_info(m, slot, "");
            if (!both.empty()) out += ", \"metallicRoughnessTexture\": " + both;
        }
        out += '}';
        if (lit) {
            const double glow[3] = {m.emissive[0] / 255.0, m.emissive[1] / 255.0, m.emissive[2] / 255.0};
            for (const double c : glow) finite(c, handle, "emissive");
            out += ", \"emissiveFactor\": " + numbers_json(glow, 3);
            finite(m.normalscale, handle, "normalscale");
            const std::string bumps = texture_info(m, NormalMap, ", \"scale\": " + json_number(m.normalscale));
            if (!bumps.empty()) out += ", \"normalTexture\": " + bumps;
            const std::string glow_map = texture_info(m, EmissiveMap, "");
            if (!glow_map.empty()) out += ", \"emissiveTexture\": " + glow_map;
            if (m.translucency > 0) {
                const double tint[3] = {m.translucentcolor[0] / 255.0, m.translucentcolor[1] / 255.0,
                                        m.translucentcolor[2] / 255.0};
                for (const double c : tint) finite(c, handle, "translucentcolor");
                out += ", \"extensions\": {\"KHR_materials_diffuse_transmission\": {\"diffuseTransmissionFactor\": " +
                       json_number(m.translucency) + ", \"diffuseTransmissionColorFactor\": " + numbers_json(tint, 3) + "}}";
                uses_transmission = true;
            }
        } else {
            out += ", \"extensions\": {\"KHR_materials_unlit\": {}}";
            uses_unlit = true;
        }
        if (!plain && m.transparent) out += ", \"alphaMode\": \"BLEND\"";
        if (m.side == 2) out += ", \"doubleSided\": true";
        // The pictures a material names are in `textures` by now.
        out += ", \"extras\": {\"scene\": " + entry_json(handle, texture_of, "", fn) + "}}";
        materials.push_back(out);
        return material_of[handle] = materials.size() - 1;
    }

    // The weights of a mesh for the morph targets of its geometry, in their order, as a JSON list.
    std::string weights_json(const Object& user, int64_t geometry_handle) {
        const Object& held = *find(geometry_handle);
        std::vector<double> weights;
        morph_weights(user, held, weights);
        weights.resize(held.morphs.size(), 0.0);
        return numbers_json(weights.data(), weights.size());
    }

    // The glTF mesh of a geometry drawn with a material (0 for none), or -1
    // when the geometry has no triangle. With morph targets it carries the
    // weights of `user`, the first mesh that shows it.
    long long mesh(int64_t geometry_handle, int64_t material_handle, const Object& user) {
        const std::pair<int64_t, int64_t> key{geometry_handle, material_handle};
        auto found = mesh_of.find(key);
        if (found != mesh_of.end()) return (long long)found->second;
        const GeometryRefs refs = geometry(geometry_handle);
        if (!refs.drawn) return -1;
        std::string out = "{\"primitives\": [{\"attributes\": {\"POSITION\": " + std::to_string(refs.position);
        if (refs.has_normal) out += ", \"NORMAL\": " + std::to_string(refs.normal);
        if (refs.has_uv) out += ", \"TEXCOORD_0\": " + std::to_string(refs.uv);
        if (refs.has_color) out += ", \"COLOR_0\": " + std::to_string(refs.color);
        if (refs.has_skin)
            out += ", \"JOINTS_0\": " + std::to_string(refs.joints) + ", \"WEIGHTS_0\": " + std::to_string(refs.shares);
        out += "}, \"indices\": " + std::to_string(refs.index) + ", \"mode\": 4";
        if (material_handle != 0) out += ", \"material\": " + std::to_string(material(material_handle));
        if (!refs.targets.empty()) {
            out += ", \"targets\": [";
            for (size_t i = 0; i < refs.targets.size(); i++) {
                out += std::string(i ? ", " : "") + "{\"POSITION\": " + std::to_string(refs.targets[i].first);
                if (refs.targets[i].second >= 0) out += ", \"NORMAL\": " + std::to_string(refs.targets[i].second);
                out += '}';
            }
            out += ']';
        }
        out += "}]";
        if (!refs.targets.empty()) {
            out += ", \"weights\": " + weights_json(user, geometry_handle) + ", \"extras\": {\"targetNames\": [";
            for (size_t i = 0; i < refs.target_names.size(); i++)
                out += (i ? ", " : "") + json_text(refs.target_names[i]);
            out += "]}";
        }
        if (find(geometry_handle)->kind != Kind::Geometry)
            out += ", \"extras\": {\"scene\": " + entry_json(geometry_handle, {}, "", fn) + "}";
        out += '}';
        meshes.push_back(out);
        mesh_of[key] = meshes.size() - 1;
        return (long long)meshes.size() - 1;
    }

    // Numbers as 32 bit floats in the binary part, as an accessor of `type`
    // with `per` numbers in each entry; `bounds` adds the least and the largest.
    size_t floats(const std::vector<double>& numbers, const char* type, size_t per, bool bounds, int64_t handle,
                  const char* what) {
        const size_t at = bin.size();
        float least = 0, most = 0;
        for (size_t i = 0; i < numbers.size(); i++) {
            finite(numbers[i], handle, what);
            const float f = (float)numbers[i];
            if (!std::isfinite(f))
                fail(fn, std::string("\"") + what + "\" is too large for a 32 bit number (" + label_of(handle) + ")");
            if (i == 0 || f < least) least = f;
            if (i == 0 || f > most) most = f;
            put_f32(bin, f);
        }
        views.push_back("{\"buffer\": 0, \"byteOffset\": " + std::to_string(at) + ", \"byteLength\": " +
                        std::to_string(numbers.size() * 4) + "}");
        std::string out = "{\"bufferView\": " + std::to_string(views.size() - 1) + ", \"componentType\": 5126, \"count\": " +
                          std::to_string(numbers.size() / per) + ", \"type\": \"" + type + "\"";
        if (bounds) out += ", \"min\": [" + json_number(least) + "], \"max\": [" + json_number(most) + "]";
        accessors.push_back(out + "}");
        if (bin.size() > kMostGltfBytes)
            fail(fn, "the numbers of the file take more than " + std::to_string(kMostGltfBytes) + " bytes");
        return accessors.size() - 1;
    }

    // The skin of a mesh with bones: its joints as nodes of the file and the bind matrices.
    size_t skin(int64_t handle, const Object& mesh, const std::unordered_map<int64_t, size_t>& index_of) {
        std::string joints;
        for (const int64_t bone : mesh.bones) {
            auto found = index_of.find(bone);
            if (found == index_of.end())
                fail(fn, "the bone " + std::to_string(bone) + " does not lie in the saved tree (" + label_of(handle) + ")");
            joints += (joints.empty() ? "" : ", ") + std::to_string(found->second);
        }
        const size_t bind = floats(mesh.bindmatrices, "MAT4", 16, false, handle, "bindmatrices");
        skins.push_back("{\"joints\": [" + joints + "], \"inverseBindMatrices\": " + std::to_string(bind) + "}");
        return skins.size() - 1;
    }

    // A clip as an animation: each track that reaches a node below `player`
    // as a channel. False when no track does; the clip is then not written.
    bool animation(int64_t handle, int64_t player, const std::unordered_map<int64_t, size_t>& index_of) {
        const Object& clip = *find(handle);
        std::string samplers_json, channels;
        size_t count = 0;
        for (const Track& t : clip.tracks) {
            const int64_t target = t.node.empty() ? player : find_path(player, t.node, fn);
            auto node = index_of.find(target);
            const Object* reached = find(target);
            if (!reached || node == index_of.end()) continue;
            std::vector<double> values = t.values;
            const char* type = t.property == Track::Quaternion ? "VEC4" : "VEC3";
            size_t per = t.property == Track::Quaternion ? 4 : 3;
            if (t.property == Track::Weights) {
                // glTF holds a weight for every target of the mesh, in their order.
                const Object* held = reached->kind == Kind::Mesh ? find(reached->geometry) : nullptr;
                if (!held || held->morphs.empty() || !geometry(reached->geometry).drawn) continue;
                std::vector<double> own;
                morph_weights(*reached, *held, own);
                own.resize(held->morphs.size(), 0.0);
                const size_t entries = t.values.size() / t.targets.size();
                const bool curve = t.interpolation == Track::CubicSpline;
                values.assign(entries * held->morphs.size(), 0.0);
                for (size_t e = 0; e < entries; e++)
                    for (size_t m = 0; m < held->morphs.size(); m++) {
                        size_t named = 0;
                        while (named < t.targets.size() && t.targets[named] != held->morphs[m].name) named++;
                        const bool is_value = !curve || e % 3 == 1;
                        values[e * held->morphs.size() + m] =
                            named < t.targets.size() ? t.values[e * t.targets.size() + named] : (is_value ? own[m] : 0.0);
                    }
                type = "SCALAR";
                per = 1;
            }
            const size_t input = floats(t.times, "SCALAR", 1, true, handle, "times");
            const size_t output = floats(values, type, per, false, handle, "values");
            static const char* const curves[] = {"LINEAR", "STEP", "CUBICSPLINE"};
            static const char* const paths[] = {"translation", "rotation", "scale", "weights"};
            samplers_json += std::string(count ? ", " : "") + "{\"input\": " + std::to_string(input) + ", \"output\": " +
                             std::to_string(output) + ", \"interpolation\": \"" + curves[t.interpolation] + "\"}";
            channels += std::string(count ? ", " : "") + "{\"sampler\": " + std::to_string(count) + ", \"target\": {\"node\": " +
                        std::to_string(node->second) + ", \"path\": \"" + paths[t.property] + "\"}}";
            count++;
        }
        if (count == 0) return false;
        std::string out = "{";
        if (!clip.name.empty()) out += "\"name\": " + json_text(clip.name) + ", ";
        animations.push_back(out + "\"channels\": [" + channels + "], \"samplers\": [" + samplers_json + "]}");
        clip_of[handle] = animations.size() - 1;
        return true;
    }
};

void list_json(std::string& out, const char* name, const std::vector<std::string>& entries) {
    if (entries.empty()) return;
    out += ",\n  \"";
    out += name;
    out += "\": [";
    for (size_t i = 0; i < entries.size(); i++) {
        out += i ? ",\n    " : "\n    ";
        out += entries[i];
    }
    out += "\n  ]";
}

}  // namespace

void save_gltf(int64_t root, const std::string& path, bool binary, const char* fn) {
    const std::vector<Walked> nodes = walk(root, fn);
    Writer w;
    w.fn = fn;
    std::error_code ec;
    const std::filesystem::path target = file_path(path, fn);
    w.folder = std::filesystem::absolute(target, ec).parent_path();

    std::unordered_map<int64_t, size_t> index_of;
    for (size_t i = 0; i < nodes.size(); i++) index_of[nodes[i].handle] = i;

    // The clips the nodes play, each from the first node that plays it.
    for (const Walked& walked : nodes)
        for (const Animation& a : find(walked.handle)->animations) {
            const Object* clip = find(a.clip);
            if (clip && clip->kind == Kind::Clip && !w.clip_of.count(a.clip)) w.animation(a.clip, walked.handle, index_of);
        }

    std::vector<std::string> node_json;
    for (const Walked& walked : nodes) {
        const int64_t h = walked.handle;
        const Object& o = *find(h);
        std::string more;
        std::string out = "{";
        if (!o.name.empty()) out += "\"name\": " + json_text(o.name) + ", ";
        if (o.kind == Kind::Mesh) {
            const int64_t material_handle = find(o.material) ? o.material : 0;
            const long long mesh = find(o.geometry) ? w.mesh(o.geometry, material_handle, o) : -1;
            if (mesh >= 0) out += "\"mesh\": " + std::to_string(mesh) + ", ";
            else if (material_handle != 0) more = ", \"material\": " + std::to_string(w.material(material_handle));
            if (mesh >= 0 && !find(o.geometry)->morphs.empty()) out += "\"weights\": " + w.weights_json(o, o.geometry) + ", ";
            if (!o.bones.empty() && mesh >= 0 && w.geometry(o.geometry).has_skin)
                out += "\"skin\": " + std::to_string(w.skin(h, o, index_of)) + ", ";
        } else if (o.kind == Kind::Perspective) {
            std::string cam = "{\"type\": \"perspective\", \"perspective\": {\"yfov\": " +
                              json_number(o.fov * kPi / 180.0) + ", \"znear\": " + json_number(o.near_plane) +
                              ", \"zfar\": " + json_number(o.far_plane);
            if (o.aspect > 0) cam += ", \"aspectRatio\": " + json_number(o.aspect);
            w.cameras.push_back(cam + "}}");
            out += "\"camera\": " + std::to_string(w.cameras.size() - 1) + ", ";
        } else if (o.kind == Kind::Orthographic) {
            if (!std::isfinite(o.right - o.left) || !std::isfinite(o.top - o.bottom))
                fail(fn, "the size of the camera is too large to be written (" + label_of(h) + ")");
            w.cameras.push_back("{\"type\": \"orthographic\", \"orthographic\": {\"xmag\": " +
                                json_number(std::fabs(o.right - o.left) / 2) + ", \"ymag\": " +
                                json_number(std::fabs(o.top - o.bottom) / 2) + ", \"znear\": " +
                                json_number(o.near_plane) + ", \"zfar\": " + json_number(o.far_plane) + "}}");
            out += "\"camera\": " + std::to_string(w.cameras.size() - 1) + ", ";
        } else if (o.kind == Kind::Directional || o.kind == Kind::Point || o.kind == Kind::Spot) {
            const double color[3] = {o.color[0] / 255.0, o.color[1] / 255.0, o.color[2] / 255.0};
            std::string light = std::string("{\"type\": \"") + kind_name(o.kind) + "\", \"color\": " +
                                numbers_json(color, 3) + ", \"intensity\": " + json_number(o.intensity);
            if (o.kind != Kind::Directional && o.distance > 0) light += ", \"range\": " + json_number(o.distance);
            if (o.kind == Kind::Spot) {
                const double outer = o.angle * kPi / 180.0;
                light += ", \"spot\": {\"innerConeAngle\": " + json_number(outer * (1.0 - o.penumbra)) +
                         ", \"outerConeAngle\": " + json_number(outer) + "}";
            }
            w.lights.push_back(light + "}");
            out += "\"extensions\": {\"KHR_lights_punctual\": {\"light\": " + std::to_string(w.lights.size() - 1) +
                   "}}, ";
        }
        // Raises for a number that is not finite, before the same numbers are written below.
        std::vector<std::string> left_out = {"bones", "bindmatrices"};
        if (o.kind == Kind::Sprite && o.maps[0].texture != 0) {
            const long long place = w.texture(o, 0);
            left_out.push_back("map");
            if (place >= 0) more += ", \"map\": {\"texture\": " + std::to_string(place) + "}";
        }
        const std::string entry = entry_json(h, w.clip_of, more, fn, left_out);
        out += "\"translation\": " + numbers_json(o.position, 3) + ", \"rotation\": " +
               numbers_json(o.quaternion, 4) + ", \"scale\": " + numbers_json(o.scale, 3);
        std::string kids;
        for (const int64_t kid : o.children) {
            auto found = index_of.find(kid);
            if (found == index_of.end()) continue;
            kids += kids.empty() ? "" : ", ";
            kids += std::to_string(found->second);
        }
        if (!kids.empty()) out += ", \"children\": [" + kids + "]";
        out += ", \"extras\": {\"scene\": " + entry + "}}";
        node_json.push_back(out);
    }

    while (w.bin.size() % 4 != 0) w.bin += '\0';
    std::string bin_name;
    if (!binary) {
        std::filesystem::path beside = target;
        beside.replace_extension(".bin");
        bin_name = beside.filename().u8string();
    }

    std::string json = "{\n  \"asset\": {\"version\": \"2.0\", \"generator\": \"jdBasic SCENE\"},\n"
                       "  \"scene\": 0,\n  \"scenes\": [{\"nodes\": [0]}]";
    std::vector<std::string> used;
    if (!w.lights.empty()) used.push_back("\"KHR_lights_punctual\"");
    if (w.uses_unlit) used.push_back("\"KHR_materials_unlit\"");
    if (w.uses_transform) used.push_back("\"KHR_texture_transform\"");
    if (w.uses_transmission) used.push_back("\"KHR_materials_diffuse_transmission\"");
    if (!used.empty()) {
        json += ",\n  \"extensionsUsed\": [";
        for (size_t i = 0; i < used.size(); i++) json += (i ? ", " : "") + used[i];
        json += "]";
    }
    if (!w.lights.empty()) {
        json += ",\n  \"extensions\": {\"KHR_lights_punctual\": {\"lights\": [";
        for (size_t i = 0; i < w.lights.size(); i++) json += (i ? ", " : "") + w.lights[i];
        json += "]}}";
    }
    list_json(json, "nodes", node_json);
    list_json(json, "meshes", w.meshes);
    list_json(json, "materials", w.materials);
    list_json(json, "textures", w.textures);
    list_json(json, "images", w.images);
    list_json(json, "samplers", w.samplers);
    list_json(json, "cameras", w.cameras);
    list_json(json, "skins", w.skins);
    list_json(json, "animations", w.animations);
    list_json(json, "accessors", w.accessors);
    list_json(json, "bufferViews", w.views);
    if (!w.bin.empty()) {
        json += ",\n  \"buffers\": [{\"byteLength\": " + std::to_string(w.bin.size());
        if (!binary) json += ", \"uri\": " + json_text(uri_of(bin_name));
        json += "}]";
    }
    json += "\n}\n";

    if (!binary) {
        if (!w.bin.empty()) {
            std::filesystem::path beside = target;
            beside.replace_extension(".bin");
            write_file(beside.u8string(), w.bin, fn);
        }
        write_file(path, json, fn);
        return;
    }
    while (json.size() % 4 != 0) json += ' ';
    const size_t total = 12 + 8 + json.size() + (w.bin.empty() ? 0 : 8 + w.bin.size());
    if (total > kMostGltfBytes)
        fail(fn, "the file would have " + std::to_string(total) + " bytes, a glTF file has at most " +
                 std::to_string(kMostGltfBytes));
    std::string file;
    file.reserve(total);
    put_u32(file, 0x46546C67u);
    put_u32(file, 2);
    put_u32(file, (uint32_t)total);
    put_u32(file, (uint32_t)json.size());
    put_u32(file, 0x4E4F534Au);
    file += json;
    if (!w.bin.empty()) {
        put_u32(file, (uint32_t)w.bin.size());
        put_u32(file, 0x004E4942u);
        file += w.bin;
    }
    write_file(path, file, fn);
}

// ---------------------------------------------------------------- reading

namespace {

struct Parsed {
    cgltf_data* data = nullptr;
    ~Parsed() {
        if (data) cgltf_free(data);
    }
};

// A relative URI that stays beside or below the file: no scheme, no drive,
// no leading slash, no "..".
bool stays_below(const std::string& uri) {
    if (uri.empty() || uri[0] == '/' || uri[0] == '\\') return false;
    if (uri.find(':') != std::string::npos) return false;
    size_t from = 0;
    while (from <= uri.size()) {
        size_t to = uri.find_first_of("/\\", from);
        if (to == std::string::npos) to = uri.size();
        if (uri.compare(from, to - from, "..") == 0) return false;
        from = to + 1;
    }
    return true;
}

std::string decoded(const char* uri) {
    std::string copy(uri ? uri : "");
    if (!copy.empty()) {
        cgltf_decode_uri(copy.data());
        copy.resize(std::strlen(copy.c_str()));
    }
    return copy;
}

// Whether a decoded URI is text a file function takes: valid UTF-8 without a NUL.
bool is_path(const std::string& uri) {
    try {
        file_path(uri, "");
        return true;
    } catch (const jdError&) {
        return false;
    }
}

// The "scene" member of the extras of an object, parsed; false without one.
// Pictures the extras name by a path: one is kept when it lies below the
// folder of the glTF file, or is relative without ".."; any other is taken
// out, so the object is made without that picture. With `of_node` the
// same holds for the "font" of a label, the "map" of an emitter or a sprite and the "environment" of a scene.
void keep_pictures_below(Json& extras, const std::string& folder, const char* fn, bool of_node = false) {
    auto slashed = [](std::string t) {
        for (char& c : t)
            if (c == '\\') c = '/';
        return t;
    };
    const std::string home = slashed(folder);
    // The folder also as a full path, so a full path below it is known when
    // the file was named by a relative one.
    std::string full_home;
    if (!folder.empty()) {
        std::error_code ec;
        const std::filesystem::path full = std::filesystem::absolute(file_path(folder, fn), ec);
        if (!ec) full_home = slashed(full.lexically_normal().u8string());
        if (!full_home.empty() && full_home.back() != '/' && !home.empty() && home.back() == '/') full_home += '/';
    }
    auto below = [](const std::string& path, const std::string& base) {
        return !base.empty() && path.size() > base.size() && path.compare(0, base.size(), base) == 0 &&
               (base.back() == '/' || path[base.size()] == '/') &&
               stays_below(path.substr(base.size() + (base.back() == '/' ? 0 : 1)));
    };
    for (auto& m : extras.members) {
        if (m.second.type != Json::Text || m.second.text.empty()) continue;
        const std::string& name = m.first;
        const bool picture = of_node ? name == "font" || name == "map" || name == "environment"
                                        : name == "file" || (name.size() >= 3 && name.compare(name.size() - 3, 3, "map") == 0);
        if (!picture) continue;
        const std::string path = slashed(m.second.text);
        const bool beside = (!home.empty() && path.size() > home.size() && path.compare(0, home.size(), home) == 0 &&
                             stays_below(path.substr(home.size()))) ||
                            below(path, full_home);
        // A path into the network stays, for the error it gets when it is applied.
        const bool network = path.size() >= 2 && path[0] == '/' && path[1] == '/';
        if (!beside && !network && !stays_below(path)) m.second.text.clear();
    }
}

// The extras of a mesh are known by their place in the JSON text only.
bool scene_extras(const cgltf_data* d, const cgltf_extras& extras, Json& out, const char* fn) {
    std::string text;
    if (extras.data) text = extras.data;
    else if (d->json && extras.end_offset > extras.start_offset && extras.end_offset <= d->json_size)
        text.assign(d->json + extras.start_offset, extras.end_offset - extras.start_offset);
    if (text.empty()) return false;
    Json all;
    try {
        all = json_parse(text, fn);
    } catch (const jdError&) {
        return false;
    }
    const Json* held = all.member("scene");
    if (!held || held->type != Json::Object) return false;
    out = *held;
    return true;
}

// The picture of a texture: its "source", else the KTX2 picture of
// KHR_texture_basisu.
const cgltf_image* picture_of(const cgltf_texture* t) {
    if (!t) return nullptr;
    return t->image ? t->image : (t->has_basisu ? t->basisu_image : nullptr);
}

struct Reader {
    const char* fn;
    cgltf_data* d;
    std::string folder;  // with its last slash, or empty
    Made& made;
    std::map<std::tuple<long long, long long, long long>, int64_t> geometry_of;
    // The node made for each node of the file, or 0, and the other way round.
    std::vector<int64_t> node_handle;
    std::unordered_map<int64_t, size_t> node_index;
    // The meshes that wait for the tree to take their bones, and the
    // animations the extras of a node hold.
    std::vector<std::pair<int64_t, const cgltf_skin*>> skinned;
    std::vector<std::pair<int64_t, Json>> playing;
    std::unordered_map<size_t, int64_t> material_of;
    std::map<std::string, int64_t> texture_of;
    std::vector<int64_t> aimed_lights;
    size_t n_made = 0, loaded_numbers = 0;
    // Whether a texture has extras of this program, looked at once.
    std::unordered_map<size_t, bool> texture_is_own;
    // For the tracks of the animations: the path found for a player and a
    // node (false when the node does not lie below the player), the nodes
    // whose name was looked at, for a parent the first child of each name,
    // and the bytes of the paths and names in the tracks of the animation
    // at hand and of the file.
    std::map<std::pair<int64_t, int64_t>, std::pair<bool, std::string>> path_of_pair;
    std::unordered_map<int64_t, bool> name_settled;
    std::unordered_map<int64_t, std::unordered_map<std::string, int64_t>> first_named;
    size_t clip_bytes = 0, track_bytes = 0;
    std::string path;  // the glTF file
    // The pictures inside the file by the place of their image, and their bytes in all.
    std::unordered_map<size_t, std::shared_ptr<const HeldPicture>> held_of;
    size_t held_bytes = 0;

    // The bytes an accessor reads lie inside its view, and the view inside
    // its buffer.
    void check(const cgltf_accessor* a, size_t most, const char* what) {
        if (a->is_sparse) fail(fn, std::string("a sparse accessor (") + what + ") is not read");
        if (a->count < 1 || a->count > most)
            fail(fn, std::string(what) + " has " + std::to_string(a->count) + " entries, 1 to " +
                     std::to_string(most) + " are read");
        const cgltf_buffer_view* v = a->buffer_view;
        if (!v) fail(fn, std::string(what) + " names no buffer view");
        loaded_numbers += (size_t)a->count;
        if (loaded_numbers > kMostLoadedNumbers)
            fail(fn, "the meshes of the file hold more than " + std::to_string(kMostLoadedNumbers) + " vertices and indices");
        const cgltf_buffer* b = v->buffer;
        const cgltf_size element = cgltf_calc_size(a->type, a->component_type);
        // A view decoded from meshopt compression holds its own v->size bytes.
        if (!v->data && (!b || !b->data || v->offset > b->size || v->size > b->size - v->offset))
            fail(fn, std::string("the numbers of ") + what + " lie outside the binary part");
        if (element == 0 || a->stride < element || a->stride > v->size || a->offset > v->size ||
            element > v->size - a->offset || (a->count - 1) > (v->size - a->offset - element) / a->stride)
            fail(fn, std::string("the numbers of ") + what + " reach beyond their buffer view");
    }

    int64_t make(const std::string& kind, std::vector<int64_t>& list) {
        if (++n_made > kMostObjects)
            fail(fn, "the file makes more than " + std::to_string(kMostObjects) + " objects");
        const int64_t h = create(kind, fn);
        list.push_back(h);
        return h;
    }

    void put(int64_t h, const char* name, double v) {
        Prop p;
        p.type = Prop::Number;
        p.number = v;
        set(h, name, p, fn);
    }
    void put(int64_t h, const char* name, const std::vector<double>& v) {
        Prop p;
        p.type = Prop::Vector;
        p.vector = v;
        set(h, name, p, fn);
    }
    void put(int64_t h, const char* name, const std::string& v) {
        Prop p;
        p.type = Prop::Text;
        p.text = v;
        set(h, name, p, fn);
    }
    void put_flag(int64_t h, const char* name, bool v) {
        Prop p;
        p.type = Prop::Boolean;
        p.flag = v;
        set(h, name, p, fn);
    }
    // A value from a file from elsewhere that the property refuses leaves the default.
    template <typename T>
    void offer(int64_t h, const char* name, const T& v) {
        try {
            put(h, name, v);
        } catch (const jdError&) {
        }
    }

    static std::vector<double> colour(const cgltf_float* c) {
        std::vector<double> out(3);
        for (int i = 0; i < 3; i++) {
            const double v = std::isfinite(c[i]) ? (double)c[i] * 255.0 : 0.0;
            out[i] = v < 0 ? 0 : (v > 255 ? 255 : v);
        }
        return out;
    }

    // The place of a picture the extras name, after the glTF file moved: when
    // the saved path ends in the place the file itself gives for the picture,
    // it is that place below the folder the file is in now.
    std::string moved(const std::string& saved, const cgltf_texture* t) const {
        const cgltf_image* image = picture_of(t);
        if (!image || !image->uri || is_data(image)) return saved;
        const std::string uri = decoded(image->uri);
        if (!stays_below(uri)) return saved;
        std::string path = saved;
        for (char& c : path)
            if (c == '\\') c = '/';
        const bool ends = path == uri || (path.size() > uri.size() && path[path.size() - uri.size() - 1] == '/' &&
                                          path.compare(path.size() - uri.size(), uri.size(), uri) == 0);
        return ends ? folder + uri : saved;
    }

    void move_picture(Json& extras, const char* name, const cgltf_texture* t) const {
        for (auto& m : extras.members)
            if (m.first == name && m.second.type == Json::Text && !m.second.text.empty())
                m.second.text = moved(m.second.text, t);
    }

    static bool is_data(const cgltf_image* image) { return image->uri && std::strncmp(image->uri, "data:", 5) == 0; }

    // The picture the file holds itself, as data: text or in a buffer view,
    // or nullptr for a picture that is a file of its own.
    std::shared_ptr<const HeldPicture> held_picture(const cgltf_image* image) {
        if (!image || (image->uri ? !is_data(image) : !image->buffer_view)) return nullptr;
        const size_t index = cgltf_image_index(d, image);
        auto found = held_of.find(index);
        if (found != held_of.end()) return found->second;
        const std::string which = image->name && *image->name ? "\"" + std::string(image->name) + "\"" : std::to_string(index);
        auto budget = [&](size_t more) {
            if (more > kMostGltfBytes - held_bytes)
                fail(fn, "the pictures inside the file have more than " + std::to_string(kMostGltfBytes) + " bytes in all");
            held_bytes += more;
        };
        std::string bytes, mime = image->mime_type ? image->mime_type : "";
        if (image->uri) {
            const char* comma = std::strchr(image->uri, ',');
            if (!comma || comma - image->uri < 12 || std::strncmp(comma - 7, ";base64", 7) != 0)
                fail(fn, "the picture " + which + " as data: text is not base64");
            const size_t length = std::strlen(comma + 1);
            budget(length / 4 * 3 + 3);
            bool valid = false;
            bytes = jdb_crypto::base64_decode(comma + 1, length, &valid);
            if (!valid) fail(fn, "the base64 text of the picture " + which + " is cut off or wrong");
        } else {
            const cgltf_buffer_view* v = image->buffer_view;
            const cgltf_buffer* b = v->buffer;
            if (!v->data && (!b || !b->data || v->offset > b->size || v->size > b->size - v->offset))
                fail(fn, "the picture " + which + " lies outside the binary part");
            budget((size_t)v->size);
            const char* from = v->data ? (const char*)v->data : (const char*)b->data + v->offset;
            bytes.assign(from, (size_t)v->size);
        }
        if (bytes.empty()) fail(fn, "the picture " + which + " has no bytes");
        return held_of[index] = hold_picture(std::move(bytes), image->name ? image->name : "", mime,
                                             "picture " + which + " inside " + path);
    }

    // The texture object for a use of a glTF texture, or 0 when its picture is
    // neither inside the glTF file nor a file beside or below it.
    int64_t texture(const cgltf_texture* t, const cgltf_texture_transform* transform) {
        if (!t) return 0;
        const size_t index = cgltf_texture_index(d, t);
        std::string key = std::to_string(index);
        Json extras;
        bool own = false;
        auto known = texture_is_own.find(index);
        if (known == texture_is_own.end()) {
            own = scene_extras(d, t->extras, extras, fn);
            texture_is_own[index] = own;
        } else {
            own = known->second;
        }
        if (!own && transform)
            key += "/" + json_number(transform->scale[0]) + "/" + json_number(transform->scale[1]) + "/" +
                   json_number(transform->offset[0]) + "/" + json_number(transform->offset[1]);
        auto found = texture_of.find(key);
        if (found != texture_of.end()) return found->second;
        int64_t h = 0;
        if (own) {
            h = make("texture", made.textures);
            move_picture(extras, "file", t);
            keep_pictures_below(extras, folder, fn);
            apply_entry(h, extras, [](const Json&) { return (int64_t)0; }, {}, fn);
            Object& o = *find(h);
            if (o.file.empty() && o.files.empty()) o.held = held_picture(picture_of(t));
        } else if (const cgltf_image* image = picture_of(t)) {
            const std::shared_ptr<const HeldPicture> held = held_picture(image);
            const std::string uri = image->uri && !held ? decoded(image->uri) : "";
            if (held || (stays_below(uri) && !names_device(uri) && is_path(uri))) {
                h = make("texture", made.textures);
                if (held) find(h)->held = held;
                else put(h, "file", folder + uri);
                if (const cgltf_sampler* s = t->sampler) {
                    auto wrap = [](cgltf_int w) { return w == 33071 ? "clamp" : (w == 33648 ? "mirror" : "repeat"); };
                    put(h, "wraps", std::string(wrap(s->wrap_s)));
                    put(h, "wrapt", std::string(wrap(s->wrap_t)));
                    if (s->mag_filter == 9728) put(h, "filter", std::string("nearest"));
                    if (s->min_filter == 9728 || s->min_filter == 9729) put_flag(h, "mipmaps", false);
                }
                if (transform) {
                    const double sx = transform->scale[0], sy = transform->scale[1];
                    offer(h, "repeat", std::vector<double>{sx, sy});
                    offer(h, "offset", std::vector<double>{(double)transform->offset[0],
                                                           1.0 - sy - (double)transform->offset[1]});
                }
            }
        }
        return texture_of[key] = h;
    }

    void put_map(int64_t material, const char* slot, const cgltf_texture_view& view) {
        const int64_t t = texture(view.texture, view.has_transform ? &view.transform : nullptr);
        if (t != 0) put(material, slot, (double)t);
    }

    int64_t material(const cgltf_material* m) {
        if (!m) return 0;
        const size_t index = cgltf_material_index(d, m);
        auto found = material_of.find(index);
        if (found != material_of.end()) return found->second;
        int64_t h = 0;
        Json extras;
        if (scene_extras(d, m->extras, extras, fn)) {
            const Json* kind = extras.member("kind");
            if (!kind || kind->type != Json::Text) fail(fn, "the extras of a material have no \"kind\"");
            h = make(kind->text, made.materials);
            if (!is_material(find(h)->kind)) fail(fn, "\"" + kind->text + "\" in the extras of a material is not a material");
            const cgltf_pbr_metallic_roughness& look = m->pbr_metallic_roughness;
            move_picture(extras, "map", m->has_pbr_metallic_roughness ? look.base_color_texture.texture : nullptr);
            move_picture(extras, "roughnessmap", m->has_pbr_metallic_roughness ? look.metallic_roughness_texture.texture : nullptr);
            move_picture(extras, "metalnessmap", m->has_pbr_metallic_roughness ? look.metallic_roughness_texture.texture : nullptr);
            move_picture(extras, "emissivemap", m->emissive_texture.texture);
            move_picture(extras, "normalmap", m->normal_texture.texture);
            keep_pictures_below(extras, folder, fn);
            apply_entry(h, extras, [&](const Json& n) -> int64_t {
                if (n.type != Json::Number || !std::isfinite(n.number) || n.number != std::floor(n.number) ||
                    n.number < 0 || n.number >= (double)d->textures_count)
                    fail(fn, "a material names a texture the file does not have");
                return texture(&d->textures[(size_t)n.number], nullptr);
            }, {}, fn);
        } else {
            h = make(m->unlit ? "basic" : "standard", made.materials);
            const cgltf_pbr_metallic_roughness& pbr = m->pbr_metallic_roughness;
            cgltf_float white[4] = {1, 1, 1, 1};
            const cgltf_float* base = m->has_pbr_metallic_roughness ? pbr.base_color_factor : white;
            put(h, "color", colour(base));
            offer(h, "opacity", (double)base[3]);
            if (m->alpha_mode == cgltf_alpha_mode_blend) put_flag(h, "transparent", true);
            if (m->has_pbr_metallic_roughness) put_map(h, "map", pbr.base_color_texture);
            if (!m->unlit) {
                offer(h, "metalness", m->has_pbr_metallic_roughness ? (double)pbr.metallic_factor : 1.0);
                offer(h, "roughness", m->has_pbr_metallic_roughness ? (double)pbr.roughness_factor : 1.0);
                put(h, "emissive", colour(m->emissive_factor));
                if (m->has_pbr_metallic_roughness) {
                    put_map(h, "roughnessmap", pbr.metallic_roughness_texture);
                    put_map(h, "metalnessmap", pbr.metallic_roughness_texture);
                }
                put_map(h, "normalmap", m->normal_texture);
                if (m->normal_texture.texture) offer(h, "normalscale", (double)m->normal_texture.scale);
                put_map(h, "emissivemap", m->emissive_texture);
            }
        }
        return material_of[index] = h;
    }

    static const cgltf_accessor* attribute(const cgltf_primitive& p, cgltf_attribute_type type) {
        for (cgltf_size i = 0; i < p.attributes_count; i++)
            if (p.attributes[i].type == type && p.attributes[i].index == 0) return p.attributes[i].data;
        return nullptr;
    }

    std::vector<double> floats(const cgltf_accessor* a, size_t per, const char* what) {
        const size_t n = (size_t)a->count * per;
        std::vector<cgltf_float> raw(n);
        if (cgltf_accessor_unpack_floats(a, raw.data(), n) != n)
            fail(fn, std::string("the numbers of ") + what + " cannot be read");
        return std::vector<double>(raw.begin(), raw.end());
    }

    // The geometry of a triangle primitive; `mesh` carries the extras.
    int64_t geometry(const cgltf_mesh& mesh, const cgltf_primitive& p) {
        const cgltf_accessor* positions = attribute(p, cgltf_attribute_type_position);
        if (!positions) fail(fn, "a mesh has no POSITION");
        const cgltf_accessor* joints = attribute(p, cgltf_attribute_type_joints);
        const cgltf_accessor* shares = attribute(p, cgltf_attribute_type_weights);
        const auto key = std::make_tuple((long long)cgltf_accessor_index(d, positions),
                                         p.indices ? (long long)cgltf_accessor_index(d, p.indices) : -1LL,
                                         joints ? (long long)cgltf_accessor_index(d, joints) : -1LL);
        auto found = geometry_of.find(key);
        if (found != geometry_of.end()) return found->second;
        Json extras;
        if (mesh.primitives_count == 1 && scene_extras(d, mesh.extras, extras, fn)) {
            const Json* kind = extras.member("kind");
            if (!kind || kind->type != Json::Text) fail(fn, "the extras of a mesh have no \"kind\"");
            const int64_t h = make(kind->text, made.geometries);
            if (!is_geometry(find(h)->kind)) fail(fn, "\"" + kind->text + "\" in the extras of a mesh is not a geometry");
            apply_entry(h, extras, [](const Json&) { return (int64_t)0; }, {}, fn);
            return geometry_of[key] = h;
        }
        if (positions->type != cgltf_type_vec3) fail(fn, "POSITION must be of type VEC3");
        check(positions, kMostVertices, "POSITION");
        const int64_t h = make("geometry", made.geometries);
        put(h, "positions", floats(positions, 3, "POSITION"));
        const cgltf_accessor* normals = attribute(p, cgltf_attribute_type_normal);
        if (normals && normals->type == cgltf_type_vec3 && normals->count == positions->count) {
            check(normals, kMostVertices, "NORMAL");
            put(h, "normals", floats(normals, 3, "NORMAL"));
        }
        const cgltf_accessor* uvs = attribute(p, cgltf_attribute_type_texcoord);
        if (uvs && uvs->type == cgltf_type_vec2 && uvs->count == positions->count) {
            check(uvs, kMostVertices, "TEXCOORD_0");
            std::vector<double> v = floats(uvs, 2, "TEXCOORD_0");
            for (size_t i = 1; i < v.size(); i += 2) v[i] = 1.0 - v[i];
            put(h, "uvs", v);
        }
        const cgltf_accessor* colors = attribute(p, cgltf_attribute_type_color);
        if (colors && (colors->type == cgltf_type_vec3 || colors->type == cgltf_type_vec4) && colors->count == positions->count) {
            check(colors, kMostVertices, "COLOR_0");
            const size_t per = colors->type == cgltf_type_vec4 ? 4 : 3;
            const std::vector<double> read = floats(colors, per, "COLOR_0");
            std::vector<double> v;
            v.reserve(read.size() / per * 3);
            for (size_t i = 0; i + per <= read.size(); i += per)
                for (size_t c = 0; c < 3; c++) {
                    const double part = read[i + c];
                    v.push_back(std::isfinite(part) ? std::min(std::max(part, 0.0), 1.0) * 255.0 : 255.0);
                }
            put(h, "colors", v);
        }
        std::vector<double> indices;
        if (p.indices) {
            if (p.indices->type != cgltf_type_scalar) fail(fn, "indices must be of type SCALAR");
            check(p.indices, kMostVertices * 3, "the indices");
            std::vector<uint32_t> raw((size_t)p.indices->count);
            if (cgltf_accessor_unpack_indices(p.indices, raw.data(), 4, raw.size()) != raw.size())
                fail(fn, "the indices cannot be read");
            indices.assign(raw.begin(), raw.end());
        } else {
            indices.resize((size_t)positions->count);
            for (size_t i = 0; i < indices.size(); i++) indices[i] = (double)i;
        }
        indices.resize(indices.size() - indices.size() % 3);
        put(h, "indices", indices);
        if (p.targets_count > 0) put_targets(h, mesh, p, positions);
        if (joints && shares) {
            if (joints->type != cgltf_type_vec4 || shares->type != cgltf_type_vec4 || joints->count != positions->count ||
                shares->count != positions->count)
                fail(fn, "JOINTS_0 and WEIGHTS_0 must be one VEC4 for each vertex");
            check(joints, kMostVertices, "JOINTS_0");
            check(shares, kMostVertices, "WEIGHTS_0");
            put(h, "joints", floats(joints, 4, "JOINTS_0"));
            put(h, "jointweights", floats(shares, 4, "WEIGHTS_0"));
        }
        return geometry_of[key] = h;
    }

    // The morph targets of a primitive, named by "targetNames" in the extras
    // of the mesh; one without a name of its own is named by its number.
    void put_targets(int64_t h, const cgltf_mesh& mesh, const cgltf_primitive& p, const cgltf_accessor* positions) {
        if (p.targets_count > kMostMorphs)
            fail(fn, "a mesh has " + std::to_string(p.targets_count) + " morph targets, at most " +
                     std::to_string(kMostMorphs) + " are read");
        // Each target holds its moves, also a target without them, and its normals when it has them.
        size_t blocks = 0;
        for (cgltf_size t = 0; t < p.targets_count; t++) {
            bool turns = false;
            for (cgltf_size i = 0; i < p.targets[t].attributes_count; i++) {
                const cgltf_attribute& a = p.targets[t].attributes[i];
                if (!a.data) continue;
                turns = turns || a.type == cgltf_attribute_type_normal;
            }
            blocks += turns ? 2 : 1;
        }
        if (blocks * (size_t)positions->count > kMostMorphVertices)
            fail(fn, "the morph targets of a geometry hold at most " + std::to_string(kMostMorphVertices) +
                     " vertices in all (a target counts its vertices once, and once more with \"normals\"), these would hold " +
                     std::to_string(blocks * (size_t)positions->count));
        Prop all;
        all.type = Prop::Morphs;
        for (cgltf_size t = 0; t < p.targets_count; t++) {
            const cgltf_morph_target& target = p.targets[t];
            Morph m;
            if (t < mesh.target_names_count && mesh.target_names[t]) m.name = mesh.target_names[t];
            bool taken = m.name.empty();
            for (const Morph& before : all.morphs) taken = taken || before.name == m.name;
            if (taken) m.name = std::to_string(t);
            for (cgltf_size i = 0; i < target.attributes_count; i++) {
                const cgltf_attribute& a = target.attributes[i];
                const bool moves = a.type == cgltf_attribute_type_position, turns = a.type == cgltf_attribute_type_normal;
                if ((!moves && !turns) || !a.data) continue;
                if (a.data->type != cgltf_type_vec3 || a.data->count != positions->count)
                    fail(fn, "a morph target needs one VEC3 for each vertex");
                check(a.data, kMostVertices, "a morph target");
                (moves ? m.positions : m.normals) = floats(a.data, 3, "a morph target");
            }
            // A target that moves nothing still has its place among the weights.
            if (m.positions.empty()) m.positions.assign((size_t)positions->count * 3, 0.0);
            all.morphs.push_back(std::move(m));
        }
        set(h, "morph", all, fn);
    }

    // The weights a node from elsewhere gives the morph targets of its mesh:
    // its own, or those of the glTF mesh.
    void put_weights(int64_t h, int64_t geometry_handle, const cgltf_node& n) {
        const Object* held = find(geometry_handle);
        if (!held || held->morphs.empty() || !n.mesh) return;
        const cgltf_float* given = n.weights_count > 0 ? n.weights : n.mesh->weights;
        const cgltf_size count = n.weights_count > 0 ? n.weights_count : n.mesh->weights_count;
        if (!given || count == 0) return;
        Prop weights;
        weights.type = Prop::Weights;
        for (size_t t = 0; t < held->morphs.size() && t < count; t++)
            weights.weights.emplace_back(held->morphs[t].name, std::isfinite(given[t]) ? (double)given[t] : 0.0);
        set(h, "weights", weights, fn);
    }

    // Position, rotation and scale of a node from elsewhere.
    void transform(int64_t h, const cgltf_node& n) {
        double t[3], q[4], s[3];
        if (n.has_matrix) {
            const cgltf_float* m = n.matrix;
            double col[3][3];
            for (int c = 0; c < 3; c++) {
                t[c] = m[12 + c];
                s[c] = std::sqrt((double)m[c*4] * m[c*4] + (double)m[c*4 + 1] * m[c*4 + 1] + (double)m[c*4 + 2] * m[c*4 + 2]);
            }
            const double det = (double)m[0] * ((double)m[5] * m[10] - (double)m[6] * m[9]) -
                               (double)m[4] * ((double)m[1] * m[10] - (double)m[2] * m[9]) +
                               (double)m[8] * ((double)m[1] * m[6] - (double)m[2] * m[5]);
            if (det < 0) s[0] = -s[0];
            for (int c = 0; c < 3; c++)
                for (int r = 0; r < 3; r++) col[c][r] = s[c] != 0 ? m[c*4 + r] / s[c] : (c == r ? 1.0 : 0.0);
            // col[c][r] is the rotation matrix entry of row r and column c.
            const double trace = col[0][0] + col[1][1] + col[2][2];
            if (trace > 0) {
                const double k = std::sqrt(trace + 1.0) * 2;
                q[3] = 0.25 * k;
                q[0] = (col[1][2] - col[2][1]) / k;
                q[1] = (col[2][0] - col[0][2]) / k;
                q[2] = (col[0][1] - col[1][0]) / k;
            } else if (col[0][0] > col[1][1] && col[0][0] > col[2][2]) {
                const double k = std::sqrt(1.0 + col[0][0] - col[1][1] - col[2][2]) * 2;
                q[3] = (col[1][2] - col[2][1]) / k;
                q[0] = 0.25 * k;
                q[1] = (col[1][0] + col[0][1]) / k;
                q[2] = (col[2][0] + col[0][2]) / k;
            } else if (col[1][1] > col[2][2]) {
                const double k = std::sqrt(1.0 + col[1][1] - col[0][0] - col[2][2]) * 2;
                q[3] = (col[2][0] - col[0][2]) / k;
                q[0] = (col[1][0] + col[0][1]) / k;
                q[1] = 0.25 * k;
                q[2] = (col[2][1] + col[1][2]) / k;
            } else {
                const double k = std::sqrt(1.0 + col[2][2] - col[0][0] - col[1][1]) * 2;
                q[3] = (col[0][1] - col[1][0]) / k;
                q[0] = (col[2][0] + col[0][2]) / k;
                q[1] = (col[2][1] + col[1][2]) / k;
                q[2] = 0.25 * k;
            }
        } else {
            for (int i = 0; i < 3; i++) {
                t[i] = n.has_translation ? n.translation[i] : 0.0;
                s[i] = n.has_scale ? n.scale[i] : 1.0;
            }
            for (int i = 0; i < 4; i++) q[i] = n.has_rotation ? n.rotation[i] : (i == 3 ? 1.0 : 0.0);
        }
        put(h, "position", std::vector<double>(t, t + 3));
        offer(h, "quaternion", std::vector<double>(q, q + 4));
        put(h, "scale", std::vector<double>(s, s + 3));
    }

    // The node for a glTF node, without its children. `parts` takes the
    // meshes of a node with several primitives.
    int64_t node(const cgltf_node& n, std::vector<int64_t>& parts) {
        const cgltf_mesh* mesh = n.mesh;
        Json extras;
        if (scene_extras(d, n.extras, extras, fn)) {
            const Json* kind = extras.member("kind");
            if (!kind || kind->type != Json::Text) fail(fn, "the extras of a node have no \"kind\"");
            const int64_t h = make(kind->text, made.nodes);
            if (!is_node(find(h)->kind)) fail(fn, "\"" + kind->text + "\" in the extras of a node is not a node");
            keep_pictures_below(extras, folder, fn, true);
            apply_entry(h, extras, [&](const Json& t) -> int64_t {
                            if (t.type != Json::Number || !std::isfinite(t.number) || t.number != std::floor(t.number) ||
                                t.number < 0 || t.number >= (double)d->textures_count)
                                fail(fn, "a node names a texture the file does not have");
                            return texture(&d->textures[(size_t)t.number], nullptr);
                        },
                        {"geometry", "material", "children", "lookat", "bones", "bindmatrices", "animations"}, fn);
            if (const Json* held = extras.member("animations")) playing.emplace_back(h, *held);
            if (find(h)->kind == Kind::Mesh) {
                if (mesh && mesh->primitives_count >= 1 && mesh->primitives[0].type == cgltf_primitive_type_triangles) {
                    put(h, "geometry", (double)geometry(*mesh, mesh->primitives[0]));
                    if (n.skin) skinned.emplace_back(h, n.skin);
                    const int64_t m = material(mesh->primitives[0].material);
                    if (m != 0) put(h, "material", (double)m);
                } else if (const Json* held = extras.member("material")) {
                    if (held->type != Json::Number || !std::isfinite(held->number) ||
                        held->number != std::floor(held->number) || held->number < 0 ||
                        held->number >= (double)d->materials_count)
                        fail(fn, "a node names a material the file does not have");
                    put(h, "material", (double)material(&d->materials[(size_t)held->number]));
                }
            }
            return h;
        }

        size_t n_triangles = 0;
        if (mesh)
            for (cgltf_size i = 0; i < mesh->primitives_count; i++)
                if (mesh->primitives[i].type == cgltf_primitive_type_triangles) n_triangles++;
        const bool single = mesh && mesh->primitives_count == 1 && n_triangles == 1;
        std::string kind = "group";
        if (single) kind = "mesh";
        else if (mesh) kind = "group";
        else if (n.camera && n.camera->type == cgltf_camera_type_perspective) kind = "perspective";
        else if (n.camera && n.camera->type == cgltf_camera_type_orthographic) kind = "orthographic";
        else if (n.light && n.light->type == cgltf_light_type_directional) kind = "directional";
        else if (n.light && n.light->type == cgltf_light_type_point) kind = "point";
        else if (n.light && n.light->type == cgltf_light_type_spot) kind = "spot";
        const int64_t h = make(kind, made.nodes);
        const std::string name = n.name ? n.name : "";
        if (!name.empty()) offer(h, "name", name);
        transform(h, n);

        if (single) {
            put(h, "geometry", (double)geometry(*mesh, mesh->primitives[0]));
            if (n.skin) skinned.emplace_back(h, n.skin);
            put_weights(h, find(h)->geometry, n);
            const int64_t m = material(mesh->primitives[0].material);
            if (m != 0) put(h, "material", (double)m);
        } else if (mesh) {
            for (cgltf_size i = 0; i < mesh->primitives_count; i++) {
                const cgltf_primitive& p = mesh->primitives[i];
                if (p.type != cgltf_primitive_type_triangles) continue;
                const int64_t part = make("mesh", made.nodes);
                offer(part, "name", name + "_" + std::to_string(i));
                put(part, "geometry", (double)geometry(*mesh, p));
                if (n.skin) skinned.emplace_back(part, n.skin);
                put_weights(part, find(part)->geometry, n);
                const int64_t m = material(p.material);
                if (m != 0) put(part, "material", (double)m);
                parts.push_back(part);
            }
        } else if (kind == "perspective") {
            const cgltf_camera_perspective& c = n.camera->data.perspective;
            offer(h, "fov", (double)c.yfov * 180.0 / kPi);
            if (c.has_aspect_ratio) offer(h, "aspect", (double)c.aspect_ratio);
            // The far plane first, so a near plane beyond the default far one is taken.
            if (c.has_zfar) offer(h, "far", (double)c.zfar);
            offer(h, "near", (double)c.znear);
        } else if (kind == "orthographic") {
            const cgltf_camera_orthographic& c = n.camera->data.orthographic;
            offer(h, "left", -(double)c.xmag);
            offer(h, "right", (double)c.xmag);
            offer(h, "bottom", -(double)c.ymag);
            offer(h, "top", (double)c.ymag);
            offer(h, "far", (double)c.zfar);
            offer(h, "near", (double)c.znear);
        } else if (kind != "group") {
            const cgltf_light& l = *n.light;
            put(h, "color", colour(l.color));
            offer(h, "intensity", (double)l.intensity);
            if (kind != "directional" && l.range > 0) offer(h, "distance", (double)l.range);
            if (kind == "spot") {
                const double outer = (double)l.spot_outer_cone_angle;
                offer(h, "angle", outer * 180.0 / kPi);
                if (outer > 0) offer(h, "penumbra", 1.0 - (double)l.spot_inner_cone_angle / outer);
            }
            if (kind != "point") aimed_lights.push_back(h);
        }
        return h;
    }

    // Ends the load before the first object is made when the nodes of the
    // tree alone are more than one load may make.
    void count_nodes(const cgltf_scene& scene) {
        size_t n = scene.nodes_count > 1 ? 1 : 0;
        std::vector<char> seen(d->nodes_count, 0);
        std::vector<const cgltf_node*> todo(scene.nodes, scene.nodes + scene.nodes_count);
        while (!todo.empty()) {
            const cgltf_node& now = *todo.back();
            todo.pop_back();
            char& known = seen[cgltf_node_index(d, &now)];
            if (known) continue;
            known = 1;
            n++;
            Json extras;
            if (now.mesh && now.mesh->primitives_count > 1 && !scene_extras(d, now.extras, extras, fn))
                for (cgltf_size i = 0; i < now.mesh->primitives_count; i++)
                    if (now.mesh->primitives[i].type == cgltf_primitive_type_triangles) n++;
            todo.insert(todo.end(), now.children, now.children + now.children_count);
        }
        if (n > kMostObjects)
            fail(fn, "the tree of the file makes " + std::to_string(n) + " nodes, one load makes at most " +
                     std::to_string(kMostObjects) + " objects");
    }

    int64_t tree() {
        const cgltf_scene* scene = d->scene ? d->scene : (d->scenes_count ? &d->scenes[0] : nullptr);
        if (!scene || scene->nodes_count == 0) fail(fn, "the file has no scene with a node");
        count_nodes(*scene);
        struct Open {
            const cgltf_node* node;
            int64_t parent;
            int depth;
        };
        int64_t top = 0;
        int first_depth = 1;
        if (scene->nodes_count > 1) {
            top = make("group", made.nodes);
            if (scene->name) offer(top, "name", std::string(scene->name));
            first_depth = 2;
        }
        std::vector<Open> todo;
        for (cgltf_size i = scene->nodes_count; i-- > 0;) todo.push_back({scene->nodes[i], top, first_depth});
        std::vector<char> seen(d->nodes_count, 0);
        node_handle.assign(d->nodes_count, 0);
        while (!todo.empty()) {
            const Open now = todo.back();
            todo.pop_back();
            const size_t index = cgltf_node_index(d, now.node);
            if (seen[index]) fail(fn, "a node is reached twice");
            seen[index] = 1;
            if (now.depth > kDeepestTree)
                fail(fn, "the tree is more than " + std::to_string(kDeepestTree) + " levels deep");
            std::vector<int64_t> parts;
            const int64_t h = node(*now.node, parts);
            node_handle[index] = h;
            node_index[h] = index;
            if (now.parent != 0) add(now.parent, h, fn);
            else top = h;
            for (const int64_t part : parts) add(h, part, fn);
            for (cgltf_size i = now.node->children_count; i-- > 0;)
                todo.push_back({now.node->children[i], h, now.depth + 1});
        }
        // A light from elsewhere shines along its own -z axis.
        for (const int64_t light : aimed_lights) {
            double m[16];
            world_matrix(light, m);
            const double len = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);
            if (!std::isfinite(len) || len == 0) continue;
            offer(light, "target", std::vector<double>{m[12] - m[8] / len, m[13] - m[9] / len, m[14] - m[10] / len});
        }
        for (const auto& waiting : skinned) put_skin(waiting.first, *waiting.second);
        put_animations(top);
        return top;
    }

    // Gives a mesh the joints of a skin as its bones, with the inverse bind
    // matrices of the file, or unit matrices without them.
    void put_skin(int64_t mesh, const cgltf_skin& skin) {
        const Object* held = find(find(mesh)->geometry);
        if (!held || held->joints.empty() || held->jointweights.empty()) return;
        if (skin.joints_count < 1 || skin.joints_count > kMostBones)
            fail(fn, "a skin has " + std::to_string(skin.joints_count) + " joints, 1 to " + std::to_string(kMostBones) + " are read");
        std::vector<double> bones;
        for (cgltf_size j = 0; j < skin.joints_count; j++) {
            const cgltf_node* joint = skin.joints[j];
            const int64_t bone = joint ? node_handle[cgltf_node_index(d, joint)] : 0;
            if (bone == 0) fail(fn, "joint " + std::to_string(j) + " of a skin is no node of the scene that is read");
            bones.push_back((double)bone);
        }
        const size_t n = std::min(held->joints.size(), held->jointweights.size());
        for (size_t i = 0; i < n; i++)
            if (held->jointweights[i] > 0 && held->joints[i] >= (double)skin.joints_count)
                fail(fn, "vertex " + std::to_string(i / 4) + " names the joint " + std::to_string((long long)held->joints[i]) +
                         ", its skin has " + std::to_string(skin.joints_count));
        std::vector<double> bind;
        if (const cgltf_accessor* a = skin.inverse_bind_matrices) {
            if (a->type != cgltf_type_mat4 || a->count != skin.joints_count)
                fail(fn, "the inverse bind matrices of a skin must be one MAT4 for each joint");
            check(a, kMostBones, "the inverse bind matrices");
            bind = floats(a, 16, "the inverse bind matrices");
            for (const double v : bind)
                if (!std::isfinite(v)) fail(fn, "an inverse bind matrix is not finite");
        } else {
            bind.assign((size_t)skin.joints_count * 16, 0.0);
            for (size_t b = 0; b < (size_t)skin.joints_count; b++)
                for (size_t i = 0; i < 16; i++) bind[b * 16 + i] = i % 5 == 0 ? 1.0 : 0.0;
        }
        put(mesh, "bones", bones);
        put(mesh, "bindmatrices", bind);
    }

    // Gives a node a name a path can find it by, once in a load: one that
    // has none, or the name of a sibling before it, is named by its number,
    // followed by _ for as long as a sibling has that name.
    void settle_name(int64_t h) {
        if (!name_settled.emplace(h, true).second) return;
        const int64_t above = find(h)->parent;
        const Object* parent = find(above);
        bool taken = find(h)->name.empty();
        std::unordered_map<std::string, int64_t>* first = nullptr;
        if (parent) {
            const auto held = first_named.find(above);
            if (held != first_named.end()) {
                first = &held->second;
            } else {
                first = &first_named[above];
                for (const int64_t kid : parent->children)
                    if (const Object* sibling = find(kid)) first->emplace(sibling->name, kid);
            }
            if (!taken) {
                const auto named = first->find(find(h)->name);
                taken = named != first->end() && named->second != h;
            }
        }
        if (!taken) return;
        auto index = node_index.find(h);
        std::string given = "node" + (index != node_index.end() ? std::to_string(index->second) : "_" + std::to_string(h));
        while (first && first->count(given)) given += "_";
        put(h, "name", given);
        if (first) first->emplace(given, h);
    }

    // The path of a node below `player` as a track names it, worked out once
    // in a load for each pair of them. False when the node does not lie below
    // the player.
    bool path_below(int64_t player, int64_t target, std::string& path) {
        const auto known = path_of_pair.find(std::make_pair(player, target));
        if (known != path_of_pair.end()) {
            path = known->second.second;
            return known->second.first;
        }
        std::pair<bool, std::string>& kept = path_of_pair[std::make_pair(player, target)];
        kept.first = false;
        std::vector<int64_t> way;
        for (int64_t h = target; h != player; h = find(h)->parent) {
            if (h == 0 || !find(h)) return false;
            way.push_back(h);
            if (way.size() > (size_t)kDeepestTree) return false;
        }
        path.clear();
        for (size_t i = way.size(); i-- > 0;) {
            const int64_t h = way[i];
            settle_name(h);
            path += (path.empty() ? "" : "/") + find(h)->name;
            if (path.size() > kMostPathBytes)
                fail(fn, "the path of a node an animation moves has more than " + std::to_string(kMostPathBytes) + " bytes");
        }
        kept.first = true;
        kept.second = path;
        return true;
    }

    // One track of a clip from a channel, for the node `target` below `player`.
    void put_track(Prop& tracks, const cgltf_animation_channel& c, int64_t player, int64_t target, size_t per,
                   const std::vector<std::string>& targets) {
        std::string path;
        if (!path_below(player, target, path)) return;
        size_t bytes = path.size();
        for (const std::string& name : targets) bytes += name.size();
        clip_bytes += bytes;
        track_bytes += bytes;
        if (clip_bytes > kMostClipBytes)
            fail(fn, "the paths and names in the tracks of an animation take more than " + std::to_string(kMostClipBytes) + " bytes");
        if (track_bytes > kMostTrackBytes)
            fail(fn, "the paths and names in the tracks of the file take more than " + std::to_string(kMostTrackBytes) + " bytes");
        const cgltf_animation_sampler& s = *c.sampler;
        const bool curve = s.interpolation == cgltf_interpolation_type_cubic_spline;
        if (!s.input || !s.output) fail(fn, "a sampler of an animation has no input or no output");
        if (s.input->type != cgltf_type_scalar) fail(fn, "the times of an animation must be of type SCALAR");
        check(s.input, kMostClipNumbers, "the times of an animation");
        const size_t keys = (size_t)s.input->count;
        const cgltf_type wanted = c.target_path == cgltf_animation_path_type_rotation ? cgltf_type_vec4
                                : c.target_path == cgltf_animation_path_type_weights ? cgltf_type_scalar : cgltf_type_vec3;
        const size_t entries = keys * (curve ? 3 : 1) * (wanted == cgltf_type_scalar ? per : 1);
        if (s.output->type != wanted || (size_t)s.output->count != entries)
            fail(fn, "the values of an animation are " + std::to_string(s.output->count) + ", its " + std::to_string(keys) +
                     " keys ask for " + std::to_string(entries) + " of the type of its property");
        check(s.output, kMostClipNumbers, "the values of an animation");
        Record r;
        auto text = [&](const char* name, const std::string& value) {
            Prop p; p.type = Prop::Text; p.text = value;
            r.fields.emplace_back(name, std::move(p));
        };
        auto numbers = [&](const char* name, std::vector<double> value) {
            Prop p; p.type = Prop::Vector; p.vector = std::move(value);
            r.fields.emplace_back(name, std::move(p));
        };
        text("node", path);
        text("property", wanted == cgltf_type_vec4 ? "quaternion" : wanted == cgltf_type_scalar ? "weights"
                         : c.target_path == cgltf_animation_path_type_scale ? "scale" : "position");
        text("interpolation", curve ? "cubicspline" : s.interpolation == cgltf_interpolation_type_step ? "step" : "linear");
        if (wanted == cgltf_type_scalar) {
            Prop names; names.type = Prop::Texts; names.texts = targets;
            r.fields.emplace_back("targets", std::move(names));
        }
        numbers("times", floats(s.input, 1, "the times of an animation"));
        numbers("values", floats(s.output, wanted == cgltf_type_vec4 ? 4 : wanted == cgltf_type_scalar ? 1 : 3, "the values of an animation"));
        tracks.records.push_back(std::move(r));
    }

    // The animations of the file as clips. A clip the extras of a node play
    // takes its paths from the first such node; without any, the top node
    // plays all clips, the first with the weight 1.
    void put_animations(int64_t top) {
        if (d->animations_count == 0) return;
        std::vector<int64_t> player(d->animations_count, 0);
        for (const auto& held : playing) {
            if (held.second.type != Json::Array) continue;
            for (const Json& entry : held.second.items) {
                const Json* clip = entry.member("clip");
                if (!clip || clip->type != Json::Number || !std::isfinite(clip->number) || clip->number < 0 ||
                    clip->number >= (double)d->animations_count || clip->number != std::floor(clip->number))
                    fail(fn, "a node plays an animation the file does not have");
                if (player[(size_t)clip->number] == 0) player[(size_t)clip->number] = held.first;
            }
        }
        for (cgltf_size i = 0; i < d->animations_count; i++) {
            const cgltf_animation& a = d->animations[i];
            if (a.channels_count > kMostTracks)
                fail(fn, "an animation has " + std::to_string(a.channels_count) + " channels, at most " +
                         std::to_string(kMostTracks) + " are read");
            const int64_t from = player[i] != 0 ? player[i] : top;
            clip_bytes = 0;
            Prop tracks;
            tracks.type = Prop::Records;
            for (cgltf_size k = 0; k < a.channels_count; k++) {
                const cgltf_animation_channel& c = a.channels[k];
                if (!c.sampler || !c.target_node) continue;
                const int64_t target = node_handle[cgltf_node_index(d, c.target_node)];
                if (target == 0) continue;
                if (c.target_path == cgltf_animation_path_type_translation || c.target_path == cgltf_animation_path_type_rotation ||
                    c.target_path == cgltf_animation_path_type_scale) {
                    put_track(tracks, c, from, target, 1, {});
                } else if (c.target_path == cgltf_animation_path_type_weights) {
                    // The meshes of the node: itself, or one below it for each primitive.
                    std::vector<int64_t> meshes;
                    if (find(target)->kind == Kind::Mesh) meshes.push_back(target);
                    else
                        for (const int64_t kid : find(target)->children)
                            if (find(kid) && find(kid)->kind == Kind::Mesh && !node_index.count(kid)) meshes.push_back(kid);
                    for (const int64_t mesh : meshes) {
                        const Object* held = find(find(mesh)->geometry);
                        if (!held || held->morphs.empty()) continue;
                        std::vector<std::string> names;
                        for (const Morph& m : held->morphs) names.push_back(m.name);
                        put_track(tracks, c, from, mesh, names.size(), names);
                    }
                }
            }
            const int64_t clip = make("clip", made.clips);
            if (a.name) put(clip, "name", std::string(a.name));
            set(clip, "tracks", tracks, fn);
        }
        if (playing.empty()) {
            Prop all;
            all.type = Prop::Records;
            for (size_t i = 0; i < made.clips.size(); i++) {
                Record r;
                Prop clip; clip.type = Prop::Number; clip.number = (double)made.clips[i];
                Prop share; share.type = Prop::Number; share.number = i == 0 ? 1.0 : 0.0;
                r.fields.emplace_back("clip", std::move(clip));
                r.fields.emplace_back("weight", std::move(share));
                all.records.push_back(std::move(r));
            }
            set(top, "animations", all, fn);
            return;
        }
        for (const auto& held : playing) set(held.first, "animations", animations_of(held.second, made.clips, fn), fn);
    }
};

const char* result_text(cgltf_result r) {
    switch (r) {
        case cgltf_result_data_too_short: return "the file is cut off or names numbers it does not hold";
        case cgltf_result_unknown_format: return "the file does not begin as a glTF file";
        case cgltf_result_invalid_json: return "the JSON part cannot be read";
        case cgltf_result_invalid_gltf: return "the file does not hold what glTF asks for";
        case cgltf_result_out_of_memory: return "not enough memory";
        case cgltf_result_legacy_gltf: return "the file is glTF 1, only glTF 2 is read";
        default: return "the file cannot be read";
    }
}

bool listed(char** names, cgltf_size count, const char* name) {
    for (cgltf_size i = 0; i < count; i++)
        if (names[i] && std::strcmp(names[i], name) == 0) return true;
    return false;
}

// The extension of a buffer view or buffer by its name, or nullptr.
const cgltf_extension* extension_of(const cgltf_extension* list, cgltf_size count, const char* name) {
    for (cgltf_size i = 0; i < count; i++)
        if (list[i].name && std::strcmp(list[i].name, name) == 0) return &list[i];
    return nullptr;
}

// A buffer that only stands in for the data of meshopt compressed buffer
// views: it has no bytes of its own.
bool fallback_buffer(const cgltf_buffer& b) {
    for (const char* name : {"EXT_meshopt_compression", "KHR_meshopt_compression"}) {
        const cgltf_extension* e = extension_of(b.extensions, b.extensions_count, name);
        if (!e || !e->data) continue;
        try {
            const Json j = json_parse(e->data, "glTF");
            const Json* f = j.member("fallback");
            if (f && f->type == Json::Bool && f->flag) return true;
        } catch (const jdError&) {
        }
    }
    return false;
}

// Reads KHR_meshopt_compression of a buffer view, which the glTF reader
// keeps as text, into the form EXT_meshopt_compression is read into. A
// filter value only KHR_meshopt_compression knows is `color`.
void read_khr_meshopt(cgltf_data* d, cgltf_buffer_view& v, bool& color, const char* fn) {
    color = false;
    const cgltf_extension* e = extension_of(v.extensions, v.extensions_count, "KHR_meshopt_compression");
    if (!e) return;
    const std::string where = "KHR_meshopt_compression of buffer view " + std::to_string(cgltf_buffer_view_index(d, &v));
    Json j;
    try {
        j = json_parse(e->data ? e->data : "", fn);
    } catch (const jdError&) {
        fail(fn, where + " is not JSON");
    }
    auto whole = [&](const char* name, bool needed, cgltf_size& out) {
        const Json* m = j.member(name);
        if (!m) {
            if (needed) fail(fn, where + " has no \"" + name + "\"");
            return;
        }
        if (m->type != Json::Number || !(m->number >= 0) || m->number > 9007199254740992.0 ||
            m->number != std::floor(m->number))
            fail(fn, where + ": \"" + name + "\" is not a whole number of 0 or more");
        out = (cgltf_size)m->number;
    };
    cgltf_meshopt_compression& mc = v.meshopt_compression;
    mc = cgltf_meshopt_compression();
    cgltf_size buffer = 0;
    whole("buffer", true, buffer);
    if (buffer >= d->buffers_count) fail(fn, where + " names buffer " + std::to_string(buffer) + ", which is not there");
    mc.buffer = &d->buffers[buffer];
    whole("byteOffset", false, mc.offset);
    whole("byteLength", true, mc.size);
    whole("byteStride", true, mc.stride);
    whole("count", true, mc.count);
    const Json* mode = j.member("mode");
    const std::string m = mode && mode->type == Json::Text ? mode->text : "";
    mc.mode = m == "ATTRIBUTES" ? cgltf_meshopt_compression_mode_attributes
              : m == "TRIANGLES" ? cgltf_meshopt_compression_mode_triangles
              : m == "INDICES"   ? cgltf_meshopt_compression_mode_indices
                                 : cgltf_meshopt_compression_mode_invalid;
    const Json* filter = j.member("filter");
    const std::string f = filter && filter->type == Json::Text ? filter->text : "NONE";
    if (f == "NONE") mc.filter = cgltf_meshopt_compression_filter_none;
    else if (f == "OCTAHEDRAL") mc.filter = cgltf_meshopt_compression_filter_octahedral;
    else if (f == "QUATERNION") mc.filter = cgltf_meshopt_compression_filter_quaternion;
    else if (f == "EXPONENTIAL") mc.filter = cgltf_meshopt_compression_filter_exponential;
    else if (f == "COLOR") {
        mc.filter = cgltf_meshopt_compression_filter_none;
        color = true;
    } else fail(fn, where + ": the filter \"" + f + "\" is not known");
    v.has_meshopt_compression = 1;
}

// Each buffer view compressed with EXT_meshopt_compression or
// KHR_meshopt_compression: with MESHOPT its bytes are decoded into the view;
// without MESHOPT the view keeps its uncompressed fallback data, and a view
// without any is an error.
void decode_meshopt(cgltf_data* d, const std::string& path, const char* fn) {
    size_t decoded_bytes = 0;
    for (cgltf_size i = 0; i < d->buffer_views_count; i++) {
        cgltf_buffer_view& v = d->buffer_views[i];
        bool color = false;
        const bool khr = !v.has_meshopt_compression &&
                         extension_of(v.extensions, v.extensions_count, "KHR_meshopt_compression") != nullptr;
        if (khr) read_khr_meshopt(d, v, color, fn);
        if (!v.has_meshopt_compression) continue;
        const char* ext = khr ? "KHR_meshopt_compression" : "EXT_meshopt_compression";
        const std::string where = std::string(ext) + " of buffer view " + std::to_string(i) + " in \"" + path + "\"";
#ifndef MESHOPT
        (void)decoded_bytes;
        if (!v.buffer || !v.buffer->data)
            fail(fn, where + ": this jdBasic was built without MESHOPT and the file has no uncompressed data for it");
        continue;
#else
        const cgltf_meshopt_compression& mc = v.meshopt_compression;
        const cgltf_buffer* from = mc.buffer;
        if (!from || !from->data) fail(fn, where + ": the compressed bytes lie in a buffer that is not there");
        if (mc.offset > from->size || mc.size > from->size - mc.offset)
            fail(fn, where + ": the compressed bytes reach beyond their buffer");
        const bool indices = mc.mode == cgltf_meshopt_compression_mode_triangles ||
                             mc.mode == cgltf_meshopt_compression_mode_indices;
        if (mc.mode == cgltf_meshopt_compression_mode_invalid) fail(fn, where + ": the mode is not known");
        if (mc.mode == cgltf_meshopt_compression_mode_attributes && (mc.stride < 4 || mc.stride > 256 || mc.stride % 4 != 0))
            fail(fn, where + ": the byteStride of ATTRIBUTES is " + std::to_string(mc.stride) + ", 4 to 256 in steps of 4");
        if (indices && mc.stride != 2 && mc.stride != 4)
            fail(fn, where + ": the byteStride of indices is " + std::to_string(mc.stride) + ", 2 or 4");
        if (mc.mode == cgltf_meshopt_compression_mode_triangles && mc.count % 3 != 0)
            fail(fn, where + ": the count of TRIANGLES is not a multiple of 3");
        if (indices && (mc.filter != cgltf_meshopt_compression_filter_none || color))
            fail(fn, where + ": indices take no filter");
        if ((mc.filter == cgltf_meshopt_compression_filter_octahedral || color) && mc.stride != 4 && mc.stride != 8)
            fail(fn, where + ": this filter needs a byteStride of 4 or 8");
        if (mc.filter == cgltf_meshopt_compression_filter_quaternion && mc.stride != 8)
            fail(fn, where + ": the QUATERNION filter needs a byteStride of 8");
        if (mc.count < 1 || mc.count > kMostGltfBytes / mc.stride)
            fail(fn, where + ": the count " + std::to_string(mc.count) + " is out of range");
        const size_t bytes = (size_t)mc.count * (size_t)mc.stride;
        if (bytes > v.size)
            fail(fn, where + ": " + std::to_string(mc.count) + " x " + std::to_string(mc.stride) +
                     " bytes do not fit into the " + std::to_string(v.size) + " bytes of the view");
        decoded_bytes += (size_t)v.size;
        if (decoded_bytes > kMostGltfBytes)
            fail(fn, "the decoded buffer views of \"" + path + "\" have more than " + std::to_string(kMostGltfBytes) + " bytes");
        void* out = std::calloc((size_t)v.size ? (size_t)v.size : 1, 1);
        if (!out) fail(fn, "not enough memory");
        if (v.data) std::free(v.data);
        v.data = out;
        const unsigned char* src = (const unsigned char*)from->data + mc.offset;
        int r = 0;
        if (mc.mode == cgltf_meshopt_compression_mode_attributes)
            r = meshopt_decodeVertexBuffer(out, (size_t)mc.count, (size_t)mc.stride, src, (size_t)mc.size);
        else if (mc.mode == cgltf_meshopt_compression_mode_triangles)
            r = meshopt_decodeIndexBuffer(out, (size_t)mc.count, (size_t)mc.stride, src, (size_t)mc.size);
        else
            r = meshopt_decodeIndexSequence(out, (size_t)mc.count, (size_t)mc.stride, src, (size_t)mc.size);
        if (r != 0) fail(fn, where + ": the compressed bytes cannot be decoded");
        if (mc.filter == cgltf_meshopt_compression_filter_octahedral) meshopt_decodeFilterOct(out, (size_t)mc.count, (size_t)mc.stride);
        else if (mc.filter == cgltf_meshopt_compression_filter_quaternion) meshopt_decodeFilterQuat(out, (size_t)mc.count, (size_t)mc.stride);
        else if (mc.filter == cgltf_meshopt_compression_filter_exponential) meshopt_decodeFilterExp(out, (size_t)mc.count, (size_t)mc.stride);
        else if (color) meshopt_decodeFilterColor(out, (size_t)mc.count, (size_t)mc.stride);
#endif
    }
}

// A mesh compressed with KHR_draco_mesh_compression is read from the
// uncompressed data the file may carry beside it; without that it is an error.
void check_draco(const cgltf_data* d, const std::string& path, const char* fn) {
    const std::string no = "\"" + path + "\" holds meshes compressed with KHR_draco_mesh_compression, which jdBasic does not "
                           "read, and no uncompressed data for them";
    if (listed(d->extensions_required, d->extensions_required_count, "KHR_draco_mesh_compression")) fail(fn, no);
    for (cgltf_size m = 0; m < d->meshes_count; m++)
        for (cgltf_size p = 0; p < d->meshes[m].primitives_count; p++) {
            const cgltf_primitive& prim = d->meshes[m].primitives[p];
            if (!prim.has_draco_mesh_compression) continue;
            if (prim.indices && !prim.indices->buffer_view) fail(fn, no);
            for (cgltf_size a = 0; a < prim.attributes_count; a++)
                if (prim.attributes[a].data && !prim.attributes[a].data->buffer_view) fail(fn, no);
        }
}

}  // namespace

int64_t load_gltf(const std::string& path, Made& made, const char* fn) {
    const std::string bytes = read_file(path, kMostGltfBytes, fn);
    // The length of the JSON part: of a .glb the first chunk, else the whole file.
    size_t json_bytes = bytes.size();
    if (bytes.size() >= 16 && bytes.compare(0, 4, "glTF") == 0) {
        const unsigned char* u = (const unsigned char*)bytes.data() + 12;
        json_bytes = (size_t)u[0] | ((size_t)u[1] << 8) | ((size_t)u[2] << 16) | ((size_t)u[3] << 24);
    }
    if (json_bytes > kMostGltfJson)
        fail(fn, "the JSON part has " + std::to_string(json_bytes) + " bytes, more than " + std::to_string(kMostGltfJson));
    cgltf_options options;
    std::memset(&options, 0, sizeof(options));
    Parsed parsed;
    cgltf_result r = cgltf_parse(&options, bytes.data(), bytes.size(), &parsed.data);
    if (r != cgltf_result_success) fail(fn, result_text(r));
    cgltf_data* d = parsed.data;

    const size_t slash = path.find_last_of("/\\");
    const std::string folder = slash == std::string::npos ? "" : path.substr(0, slash + 1);

#ifndef MESHOPT
    for (const char* name : {"EXT_meshopt_compression", "KHR_meshopt_compression"})
        if (listed(d->extensions_required, d->extensions_required_count, name))
            fail(fn, "\"" + path + "\" needs " + name + ", and this jdBasic was built without MESHOPT");
#endif
    check_draco(d, path, fn);

    size_t buffer_bytes = 0;
    for (cgltf_size i = 0; i < d->buffers_count; i++) {
        cgltf_buffer& b = d->buffers[i];
        if (b.data) continue;
        if (!b.uri && fallback_buffer(b)) continue;
        buffer_bytes += b.size <= kMostGltfBytes ? (size_t)b.size : kMostGltfBytes + 1;
        if (buffer_bytes > kMostGltfBytes)
            fail(fn, "the buffers of the file have more than " + std::to_string(kMostGltfBytes) + " bytes in all");
        if (b.size > kMostGltfBytes)
            fail(fn, "a buffer has " + std::to_string(b.size) + " bytes, more than " + std::to_string(kMostGltfBytes));
        if (!b.uri) {
            if (i != 0 || !d->bin || d->bin_size < b.size) fail(fn, "the binary part is missing or cut off");
            b.data = const_cast<void*>(d->bin);
            b.data_free_method = cgltf_data_free_method_none;
            continue;
        }
        if (std::strncmp(b.uri, "data:", 5) == 0) {
            const char* comma = std::strchr(b.uri, ',');
            if (!comma || comma - b.uri < 7 || std::strncmp(comma - 7, ";base64", 7) != 0)
                fail(fn, "a buffer as data: text is not base64");
            if (b.size > std::strlen(comma + 1) / 4 * 3 + 3)
                fail(fn, "a buffer as data: text is shorter than the file says");
            r = cgltf_load_buffer_base64(&options, b.size, comma + 1, &b.data);
            if (r != cgltf_result_success) fail(fn, "the base64 text of a buffer is cut off or wrong");
            b.data_free_method = cgltf_data_free_method_memory_free;
            continue;
        }
        const std::string uri = decoded(b.uri);
        if (!stays_below(uri))
            fail(fn, "the buffer \"" + uri + "\" does not lie beside or below the file");
        if (names_device(uri)) fail(fn, "the buffer \"" + uri + "\" names a device, which a file may not name");
        const std::string held = read_file(folder + uri, kMostGltfBytes, fn);
        if (held.size() < b.size)
            fail(fn, "the buffer \"" + uri + "\" has " + std::to_string(held.size()) + " bytes, the file asks for " +
                     std::to_string(b.size));
        b.data = std::malloc(b.size ? b.size : 1);
        if (!b.data) fail(fn, "not enough memory");
        std::memcpy(b.data, held.data(), b.size);
        b.data_free_method = cgltf_data_free_method_memory_free;
    }
    decode_meshopt(d, path, fn);

    Reader reader{fn, d, folder, made, {}, {}, {}, {}};
    reader.path = path;
    return reader.tree();
}

}  // namespace scene
#endif
