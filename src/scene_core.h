#pragma once

// The scene graph of SCENE.*: objects, properties and matrices. No GL and no
// VM types in here; scene.cpp binds it to the VM, scene_gl.cpp draws it.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace scene {

enum class Kind { Scene, Group, Mesh, Perspective, Orthographic, Box, Sphere, Plane, Cylinder, Torus,
                  Geometry, Basic, Normal, Ambient, Hemisphere, Directional, Point, Spot, Lambert, Phong,
                  Standard, Texture, Emitter, Label };

// What picking keeps between two searches (scene_pick.cpp).
struct PickTree;
struct PickBoxes;

// The triangles of a geometry, as the backend draws them.
struct Shape {
    std::vector<double> positions;  // 3 per vertex
    std::vector<float> normals;     // 3 per vertex
    std::vector<float> uvs;         // 2 per vertex
    std::vector<float> colors;      // 3 per vertex as parts of 1, or none
    std::vector<uint32_t> indices;  // 3 per triangle
    bool has_bounds = false;        // false without a vertex at a finite place
    double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    double sphere[4] = {0, 0, 0, 0};
    // the boxes around the triangles, made at the first search
    mutable std::shared_ptr<const PickTree> pick_tree;
};

// The most vertices and the most triangles of a "geometry".
const size_t kMostVertices = 4000000;
const size_t kMostInstances = 1000000;
// The most characters of the "text" of a label.
const size_t kMostLabelCharacters = 10000;

// What is drawn in place of the materials.
enum class View { Materials, Normals, Uv, Wireframe, Overdraw };

// The pictures a material can carry, in the order of Object::maps.
enum MapUse { ColorMap, EmissiveMap, NormalMap, RoughnessMap, MetalnessMap, kMapSlots };

// One picture of a material: a "texture" object, or the path of a file.
struct MapSlot {
    std::string path;
    int64_t texture = 0;
};

// A picture file and how it is laid on, as a material slot resolves to it.
// `file` is empty when the slot holds nothing.
struct Lookup {
    std::string file;
    int wraps = 0, wrapt = 0;  // 0 repeat, 1 clamp, 2 mirror
    bool nearest = false, mipmaps = true;
    double repeat[2] = {1, 1}, offset[2] = {0, 0};
};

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
    double exposure = 1, gamma = 1, vignette = 0, bloom = 0, bloomthreshold = 1, bloomradius = 0.5, aperture = 0, focus = 10;
    int tonemap = 0;  // 0 none, 1 reinhard, 2 aces
    int antialias = 0, samples = 4;  // antialias: 0 none, 1 fxaa, 2 msaa
    double left = -1, right = 1, bottom = -1, top = 1;
    double near_plane = 0.1, far_plane = 1000;

    double width = 1, height = 1, depth = 1;
    // "radius" or "radiustop", and "radiusbottom" or "tube".
    double radius = 1, radius2 = 1;
    // Sphere and plane: across, then up. Cylinder: around, then rows.
    // Torus: around the tube, then along the ring.
    int segments_a = 1, segments_b = 1;
    bool open = false;
    std::vector<double> positions, normals, uvs, colors;
    std::vector<uint32_t> indices;
    // Counts the changes of a geometry, so the backend knows a stale buffer.
    uint64_t revision = 0;
    mutable std::shared_ptr<const Shape> shape;  // built when first asked for

    double color[3] = {255, 255, 255};

    double intensity = 1, distance = 0, decay = 2, angle = 60, penumbra = 0;
    double target[3] = {0, 0, 0};
    double groundcolor[3] = {255, 255, 255};
    double emissive[3] = {0, 0, 0};
    double specular[3] = {17, 17, 17};
    double shininess = 30, metalness = 0, roughness = 1, emissiveintensity = 1;
    MapSlot maps[kMapSlots];
    double normalscale = 1, opacity = 1, alphatest = 0;
    int blend = 0;  // 0 normal, 1 additive, 2 multiply
    bool transparent = false;
    bool frustumculled = true;
    bool castshadow = false, receiveshadow = false;
    // a mesh: 9 numbers for each instance, 3 for the colour of each
    std::vector<double> instances, instancecolors;
    uint64_t instance_revision = 0;
    uint64_t places_revision = 0;  // counts the writes of "instances" alone
    // the box around all instances and what it was made from
    mutable double box[6] = {0, 0, 0, 0, 0, 0};
    mutable uint64_t box_instances = ~(uint64_t)0, box_shape = 0;
    mutable int64_t box_geometry = 0;
    // the box around each instance, made at the first search
    mutable std::shared_ptr<const PickBoxes> pick_boxes;
    // an emitter
    double rate = 10, burst = 0, start = 0, duration = 0, life = 1, lifespread = 0, emit_radius = 0;
    double velocity[3] = {0, 1, 0}, gravity[3] = {0, 0, 0}, colorend[3] = {255, 255, 255};
    double spread = 0, speedspread = 0, size = 0.1, sizeend = 0.1, opacityend = 0, seed = 0;
    double drag = 0, wander = 0, wanderspeed = 0.5, spin = 0, spinspread = 0, flutter = 0, floor_height = 0;
    bool additive = false, landing = false;
    // a label; "size", "color" and "opacity" are the fields above
    std::string text, font;
    int align = 0;  // 0 left, 1 center, 2 right
    bool billboard = false;
    int resolution = 64;
    double shadowsize = 1024, shadowbias = 0.002, shadowsoft = 1, shadowbox = 10, shadowfar = 50;

    int fog = 0;  // 0 none, 1 linear, 2 exp2
    double fogcolor[3] = {255, 255, 255};
    double fognear = 1, fogfar = 1000, fogdensity = 0.00025;

    std::string file;
    int wraps = 0, wrapt = 0;  // 0 repeat, 1 clamp, 2 mirror
    bool nearest = false, mipmaps = true;
    double repeat[2] = {1, 1}, offset[2] = {0, 0};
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
bool is_light(Kind k);
bool is_texture(Kind k);
// A material that shows what the lights give it.
bool is_lit(Kind k);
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
// A copy of a node and the nodes below it; the meshes share geometry and
// material with their originals. Answers the copy of the top node.
int64_t clone_tree(int64_t root, const char* fn);

Object& object_at(int64_t handle, const char* fn);
// nullptr for 0, an unknown or a freed handle.
Object* find(int64_t handle);

void local_matrix(const Object& o, double out[16]);
void world_matrix(int64_t handle, double out[16]);
// aspect_for_zero stands in for an "aspect" of 0; at 0 the window's is taken.
void projection_matrix(const Object& camera, double out[16], const char* fn, double aspect_for_zero = 0);
// The projection and the view matrix a drawing uses; an error when they are
// not finite or the camera's transform cannot be inverted.
void camera_matrices(const Object& camera, int64_t camera_handle, double aspect_for_zero,
                     double projection[16], double view[16], const char* fn);

// The triangles of a geometry object; they stay as they are until one of
// its properties is written.
const Shape& shape_of(const Object& geometry);
// The matrix of an instance from its position, rotation in degrees and scale.
void instance_matrix(const double* nine, double m[16]);
// The box around all instances of a mesh, in its space. False without instances or vertices.
bool instance_box(const Object& mesh, int64_t geometry_handle, const Object& geometry, double lo[3], double hi[3]);
std::shared_ptr<const Shape> build_shape(const Object& geometry);

// What one of the pictures of a material resolves to.
Lookup lookup_of(const Object& material, int slot);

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
    int64_t draw_calls = 0, triangles = 0, skipped = 0, culled = 0, lights = 0, programs = 0;
    double cpu_ms = 0, gpu_ms = -1;
    int64_t texture_bytes = 0, shadow_maps = 0, shadow_calls = 0, particles = 0;
    bool lens = false;
    std::string antialias;  // "", "fxaa" or "msaa": what the drawing smoothed with
    int64_t samples = 0;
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
// The window's size in the coordinates of the mouse events; false without a
// window. Set by the backend.
extern bool (*viewport_size)(double& width, double& height);

}  // namespace scene
