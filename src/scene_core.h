#pragma once

// The scene graph of SCENE.*: objects, properties and matrices. No GL and no
// VM types in here; scene.cpp binds it to the VM, scene_gl.cpp draws it.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace scene {

enum class Kind { Scene, Group, Mesh, Perspective, Orthographic, Box, Basic, Normal };

// What is drawn in place of the materials.
enum class View { Materials, Normals, Uv, Wireframe, Overdraw };

struct Object {
    Kind kind = Kind::Group;

    double position[3] = {0, 0, 0};
    double quaternion[4] = {0, 0, 0, 1};
    double scale[3] = {1, 1, 1};
    bool visible = true;
    std::string name;
    int64_t parent = 0;
    std::vector<int64_t> children;

    double background[3] = {0, 0, 0};
    View view = View::Materials;
    int64_t geometry = 0;
    int64_t material = 0;
    int64_t users = 0;  // meshes that refer to this geometry or material

    double fov = 50, aspect = 0;
    double left = -1, right = 1, bottom = -1, top = 1;
    double near_plane = 0.1, far_plane = 1000;

    double width = 1, height = 1, depth = 1;
    double color[3] = {255, 255, 255};
    std::string map;  // path of the picture a "basic" material lays on the mesh
};

// A property value on its way in or out. On the way in only Number, Vector,
// Boolean and Text occur; a handle arrives as a Number.
struct Prop {
    enum Type { Number, Vector, Boolean, Text, Handle, Handles, Other } type = Other;
    double number = 0;
    bool flag = false;
    std::string text;
    int64_t handle = 0;
    std::vector<double> vector;
    std::vector<int64_t> handles;
};

bool is_node(Kind k);
bool is_camera(Kind k);
bool is_geometry(Kind k);
bool is_material(Kind k);
const char* kind_name(Kind k);
const char* view_name(View v);
View view_from_name(const std::string& name, const char* fn);

// Every function takes the builtin's name for its error messages and raises
// jdError.
int64_t create(const std::string& kind, const char* fn);
void set(int64_t handle, const std::string& property, const Prop& value, const char* fn);
Prop get(int64_t handle, const std::string& property, const char* fn);
void add(int64_t parent, int64_t child, const char* fn);
void remove(int64_t parent, int64_t child, const char* fn);
void free_object(int64_t handle, const char* fn);

Object& object_at(int64_t handle, const char* fn);
// nullptr for 0, an unknown or a freed handle.
Object* find(int64_t handle);

void local_matrix(const Object& o, double out[16]);
void world_matrix(int64_t handle, double out[16]);
// aspect_for_zero stands in for an "aspect" of 0; at 0 the window's is taken.
void projection_matrix(const Object& camera, double out[16], const char* fn, double aspect_for_zero = 0);

// The world box around the visible meshes of a node and below. false when
// there is none.
bool world_bounds(int64_t handle, double lo[3], double hi[3]);

// The names from the top of the tree down to the node, joined with /.
std::string path_of(int64_t handle);
// Kind, handle and where it has one the path or name: mesh 4 "player/arm_l".
std::string label_of(int64_t handle);
// The node a path names below `node`, or 0.
int64_t find_path(int64_t node, const std::string& path, const char* fn);
// The readable properties a kind adds, in the order SCENE.DUMP lists them.
std::vector<std::string> own_properties(Kind k);

// What the last drawing did.
struct Stats {
    int64_t draw_calls = 0, triangles = 0, skipped = 0;
    double cpu_ms = 0, gpu_ms = -1;
    int64_t texture_bytes = 0;
    std::vector<std::string> warnings;
    int64_t warning_count = 0;
};

// The scene clock in seconds. It follows the real clock until it is set.
double clock_now();
void clock_set(double seconds);

void mat4_multiply(double out[16], const double a[16], const double b[16]);
bool mat4_invert(double out[16], const double m[16]);

// The window's width / height, or 0 without a window. Set by the backend.
extern double (*viewport_aspect)();

}  // namespace scene
