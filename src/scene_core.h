#pragma once

// The scene graph of SCENE.*: objects, properties and matrices. No GL and no
// VM types in here; scene.cpp binds it to the VM, scene_gl.cpp draws it.

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace scene {

enum class Kind { Scene, Group, Mesh, Perspective, Orthographic, Box, Sphere, Plane, Cylinder, Torus,
                  Geometry, Basic, Normal, Ambient, Hemisphere, Directional, Point, Spot, Lambert, Phong,
                  Standard, Texture, Emitter, Label, Toon, Lines, Points, Clip, Shader, Sprite, Disc };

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
// The most vertices of a "lines" and of a "points" node.
const size_t kMostMarks = 1000000;
// The most characters of the "text" of a label.
const size_t kMostLabelCharacters = 10000;
// The most morph targets of a "geometry", and the most vertices its targets
// hold in all: each target counts its vertices once, and once more with normals.
const size_t kMostMorphs = 64;
const size_t kMostMorphVertices = 16000000;
// The most vertices the shapes of all "box", "sphere", "plane", "cylinder"
// and "torus" objects have together, each counted from its segments; a
// cylinder counts with both ends.
const size_t kMostShapeVertices = 16000000;

// The most characters of the "surface" of a "shader" and the most of its "values".
const size_t kMostSurfaceBytes = 65536;
const size_t kMostShaderValues = 64;

// A number, or two to four, that the text of a "surface" reads by its name.
struct ShaderValue {
    std::string name;
    std::vector<double> numbers;
};

// A morph target of a "geometry": for each vertex how far it moves, and
// with `normals` how its normal changes.
struct Morph {
    std::string name;
    std::vector<double> positions;  // 3 per vertex
    std::vector<double> normals;    // 3 per vertex, or none
    // the least and the largest move along each axis
    double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
};

// The most bones of a mesh, tracks of a clip, numbers in the tracks of a
// clip (times and values together) and animations of a node.
const size_t kMostBones = 256;
const size_t kMostTracks = 4096;
const size_t kMostClipNumbers = 4000000;
const size_t kMostAnimations = 64;
// The most tracks that play at one time, over all nodes and their animations.
const size_t kMostPlayedTracks = 1000000;
// The most bytes of the "name" of a node or a clip and of a name in the
// "targets" of a track, of the "node" path of a track, and of the paths and
// names in the tracks of one clip together.
const size_t kMostNameBytes = 1024;
const size_t kMostPathBytes = 16384;
const size_t kMostClipBytes = 4000000;
// The most weights of a mesh, those it has and those its clips move together.
const size_t kMostWeights = 256;

// One property of one node over time, as a "clip" holds it.
struct Track {
    enum Property { Position, Quaternion, Scale, Weights };
    enum Interpolation { Linear, Step, CubicSpline };
    std::string node;  // the path below the playing node
    Property property = Position;
    Interpolation interpolation = Linear;
    std::vector<double> times, values;
    std::vector<std::string> targets;  // Weights: the morph targets the values are for
};

// One clip a node plays.
struct Animation {
    int64_t clip = 0;
    double weight = 1, start = 0, speed = 1, offset = 0, fadein = 0, fadeout = 0, end = 0;
    bool loop = true, has_end = false;
};

// What is drawn in place of the materials.
enum class View { Materials, Normals, Uv, Wireframe, Overdraw };

// The pictures a material can carry, in the order of Object::maps.
enum MapUse { ColorMap, EmissiveMap, NormalMap, RoughnessMap, MetalnessMap, kMapSlots };

// One picture of a material: a "texture" object, or the path of a file.
struct MapSlot {
    std::string path;
    int64_t texture = 0;
};

// The bytes of a picture file held in memory; they never change. `key` is
// the same for the same bytes, `label` says where they came from.
struct HeldPicture {
    std::string bytes, name, mime, label, key;
};
// `mime` is what the bytes begin like, else `declared`.
std::shared_ptr<const HeldPicture> hold_picture(std::string bytes, const std::string& name,
                                                const std::string& declared, const std::string& label);

// A picture file and how it is laid on, as a material slot resolves to it.
// `file` is empty when the slot holds nothing or a picture held in memory.
struct Lookup {
    std::string file;
    std::shared_ptr<const HeldPicture> held;
    int wraps = 0, wrapt = 0;  // 0 repeat, 1 clamp, 2 mirror
    bool nearest = false, mipmaps = true;
    double repeat[2] = {1, 1}, offset[2] = {0, 0};
    // The "texture" when its picture is drawn by a camera or a mirror; `file` is empty then.
    int64_t drawn = 0;

    bool nothing() const { return file.empty() && !held && drawn == 0; }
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
    // a "scene": the picture of the surroundings, whether it is the
    // background, what its light is multiplied with and its turn around +y
    MapSlot environment;
    bool background_environment = false;
    double environmentintensity = 1, environmentrotation = 0;
    View view = View::Materials;
    int64_t geometry = 0;
    int64_t material = 0;
    int64_t users = 0;  // meshes that refer to this geometry or material

    double fov = 50, aspect = 0;
    double exposure = 1, gamma = 1, vignette = 0, bloom = 0, bloomthreshold = 1, bloomradius = 0.5, aperture = 0, focus = 10;
    int tonemap = 0;  // 0 none, 1 reinhard, 2 aces
    int antialias = 0, samples = 4;  // antialias: 0 none, 1 fxaa, 2 msaa
    // The drawn look of the lens: steps of colour, dots of ink, lines around a centre, grain.
    double posterize = 0;
    double halftone = 0, halftonesize = 8, halftoneangle = 45, halftonerange = 1;
    double halftonecolor[3] = {0, 0, 0};
    double speedlines = 0, speedradius = 0.4, speedseed = 0, speedrate = 0;
    double speedcenter[2] = {0.5, 0.5};
    double speedcolor[3] = {0, 0, 0};
    double grain = 0, grainsize = 2, grainspeed = 0;
    // Ambient occlusion of the lens: the strength and the radius in units of the world.
    double occlusion = 0, occlusionradius = 0.5;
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
    // a mesh: 9 numbers for each instance, 3 for the colour of each, 3 for the tint of its glow
    std::vector<double> instances, instancecolors, instanceemissive;
    // a mesh: its triangles are drawn back to front while it is see-through
    bool sortfaces = false;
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
    double cascades = 1, cascadesplit = 0.5;
    double lightsize = 0, lightangle = 0;
    // a point or spot light: a surface nearer than this gets the light of this distance
    double mindistance = 0.01;

    int fog = 0;  // 0 none, 1 linear, 2 exp2
    double fogcolor[3] = {255, 255, 255};
    double fognear = 1, fogfar = 1000, fogdensity = 0.00025;

    std::string file;
    std::shared_ptr<const HeldPicture> held;  // in place of `file`
    int wraps = 0, wrapt = 0;  // 0 repeat, 1 clamp, 2 mirror
    bool nearest = false, mipmaps = true;
    double repeat[2] = {1, 1}, offset[2] = {0, 0};
    // a "texture": the six pictures of a cube map, or none
    std::vector<std::string> files;
    // a "texture" whose picture the engine draws: what `picture_camera` sees, or
    // what the plane of the mesh `picture_mirror` mirrors, of `picture_scene`
    // (0: the scene being drawn). picture_edit counts the writes to them.
    int64_t picture_camera = 0, picture_mirror = 0, picture_scene = 0;
    int picture_width = 512, picture_height = 512;
    bool picture_live = true;
    uint64_t picture_edit = 0;

    // a "sprite": the point of its picture that stands at its place
    double anchor[2] = {0.5, 0.5};

    // a "shader": its GLSL and the numbers that reads
    std::string surface;
    std::vector<ShaderValue> values;

    // a "geometry": its morph targets, in the order they were made
    std::vector<Morph> morphs;
    // a mesh: the weights of morph targets by their names
    std::vector<std::pair<std::string, double>> weights;
    uint64_t weights_revision = 0;
    // the shape of a mesh with weights, and what it was mixed from
    mutable std::shared_ptr<const Shape> mixed;
    mutable int64_t mixed_geometry = 0;
    mutable uint64_t mixed_shape = 0, mixed_weights = 0;
    mutable uint64_t box_weights = 0;
    // which faces a material draws: 0 front, 1 back, 2 both
    int side = 0;
    // a lit material: the share of the light behind the surface it shows, and its tint
    // a lit material: how often its pictures repeat in one unit of the mesh when they are laid along its axes, 0 for texture coordinates
    double triplanar = 0;
    double translucency = 0, translucentcolor[3] = {255, 255, 255};
    // a "toon" material: the number of tones, the softness of their borders,
    // the light on the silhouette and the highlight
    int steps = 2;
    double edge = 0.01, rim = 0, highlight = 0, highlightsize = 0.3;
    bool highlightband = false;
    std::vector<double> shadecolor;  // 3 numbers, or none for half of "color"
    double rimcolor[3] = {255, 255, 255}, highlightcolor[3] = {255, 255, 255};
    // a mesh: the width of the line around it in pixels, and its colour
    double outline = 0, outlinecolor[3] = {0, 0, 0};
    // a "geometry": a factor for the width of the line at each vertex, or none
    std::vector<double> outlineweights;
    // "lines" and "points": "positions", "colors", "color", "intensity",
    // "opacity", "width", "size", "additive" and "frustumculled" are the fields
    // above, and `revision` counts the changes of what their buffer holds.
    std::vector<double> factors;  // "widths" or "sizes": one for each vertex, or none
    std::vector<double> strips;   // the vertices of each stroke, or none
    int line_mode = 0;            // 0 strip, 1 loop, 2 segments
    bool butt = false, square = false, world_units = false, world_dash = false, depthtest = true;
    double dash = 0, gap = 0, dashoffset = 0, soft = 0;
    // the box around the vertices, the largest factor, and what they were made from
    mutable double marks_box[6] = {0, 0, 0, 0, 0, 0}, marks_factor = 1;
    mutable uint64_t marks_measured = ~(uint64_t)0;


    // a "geometry": for each vertex four places in the bones of a mesh and their shares
    std::vector<double> joints, jointweights;
    // the largest place a vertex uses with a share above 0, and the revision it was found for
    mutable int most_joint = -1;
    mutable uint64_t most_joint_revision = ~(uint64_t)0;
    // a mesh: its bones and for each 16 numbers that carry the mesh into the bone at rest
    std::vector<int64_t> bones;
    std::vector<double> bindmatrices;
    // for each bone the box around the vertices it moves, and what it was made from
    mutable std::vector<double> bone_boxes;
    mutable int64_t bone_boxes_geometry = 0;
    mutable uint64_t bone_boxes_shape = ~(uint64_t)0;
    // the triangles as the bones have them, and the matrices and the mix they were made from
    mutable std::shared_ptr<const Shape> skinned;
    mutable std::shared_ptr<const Shape> skinned_base;
    mutable std::vector<double> skinned_matrices;
    // a "clip"
    std::vector<Track> tracks;
    double clip_duration = 0;
    // a node: the clips it plays
    std::vector<Animation> animations;
    // a node: what the clips played at the time of the last look make of it.
    // `reached` says that a track names the node.
    mutable bool reached = false;
    mutable bool posed_position = false, posed_quaternion = false, posed_scale = false, posed_weights = false;
    mutable double pose_position[3] = {0, 0, 0}, pose_quaternion[4] = {0, 0, 0, 1}, pose_scale[3] = {1, 1, 1};
    mutable std::vector<std::pair<std::string, double>> pose_weights;
};

// A property value on its way in or out. On the way in only Number, Vector,
// Boolean and Text occur; a handle arrives as a Number.
struct Record;
struct Prop {
    enum Type { Number, Vector, Boolean, Text, Handle, Handles, Other, Morphs, Weights, Texts, Records, Values } type = Other;
    double number = 0;
    bool flag = false;
    std::string text;
    int64_t handle = 0;
    std::vector<double> vector;
    std::vector<int64_t> handles;
    std::vector<Morph> morphs;                            // Morphs
    std::vector<std::pair<std::string, double>> weights;  // Weights
    std::vector<std::string> texts;                       // Texts
    std::vector<Record> records;                          // Records: the tracks of a clip, the animations of a node; Values: one, the values of a shader
};

// A map of names and values inside a property.
struct Record {
    std::vector<std::pair<std::string, Prop>> fields;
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
// With `own_materials` the meshes of the copy get copies of their materials: one for each material of the tree.
int64_t clone_tree(int64_t root, bool own_materials, const char* fn);

Object& object_at(int64_t handle, const char* fn);
// nullptr for 0, an unknown or a freed handle.
Object* find(int64_t handle);

// The matrix of a node in its parent, with the pose the clips played at
// the time of the scene clock give it.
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
// With `mesh_handle` the box follows the bones of the mesh.
bool instance_box(const Object& mesh, int64_t geometry_handle, const Object& geometry, double lo[3], double hi[3],
                  int64_t mesh_handle = 0);
std::shared_ptr<const Shape> build_shape(const Object& geometry);
// The bounds and the sphere of a shape from its positions.
void measure_shape(Shape& shape);

// The weight of each morph target of the geometry as the mesh sets them, in
// the order of the targets. False when none of them is other than 0. A
// weight that a 32 bit number cannot hold counts as 0. Names among the
// weights that no target has are added to `unknown`.
bool morph_weights(const Object& mesh, const Object& geometry, std::vector<double>& out,
                   std::vector<std::string>* unknown = nullptr);
// A box around the geometry as the mesh mixes it; false when the mesh mixes nothing.
bool mixed_bounds(const Object& mesh, const Object& geometry, double lo[3], double hi[3]);
// The shape a mesh shows: the geometry's own, or with weights the mix of
// its morph targets, kept until the weights or the geometry change. A mix
// that is not finite gives the geometry's own. With `mesh_handle` the
// triangles are where the bones of the mesh have them.
std::shared_ptr<const Shape> mesh_shape(const Object& mesh, const Object& geometry, int64_t mesh_handle = 0);

// The weights of a mesh as the clips played at the time of the scene clock
// leave them, and a number that changes when they do.
const std::vector<std::pair<std::string, double>>& shown_weights(const Object& mesh);
uint64_t weights_stamp(const Object& mesh);

// The animations that do not play because more than kMostPlayedTracks tracks
// would play at once; `first` is then the node of the first of them.
size_t animations_left_out(int64_t& first);

// For each bone of a mesh 16 numbers: the matrix that carries a vertex of
// the geometry to where the bone has it, in the space of the mesh, each a
// number a 32 bit number can hold. False when the mesh is drawn without a
// skin; `why` then says why, or is empty for a mesh without bones.
bool skin_matrices(int64_t mesh_handle, const Object& mesh, const Object& geometry, std::vector<double>& out,
                   std::string* why = nullptr);
// A box in the space of the mesh that holds every vertex as the bones have
// it. False for a mesh without a skin.
bool skin_bounds(int64_t mesh_handle, const Object& mesh, const Object& geometry, double lo[3], double hi[3]);

// Says that a node was moved without SCENE.SET.
void note_edit();

// What one of the pictures of a material resolves to.
Lookup lookup_of(const Object& material, int slot);

// The pictures the "environment" of a scene names: one of all directions,
// or the six of a cube map. Both empty when the scene has none.
struct Surroundings {
    std::string file;
    std::shared_ptr<const HeldPicture> held;  // in place of `file`
    std::vector<std::string> files;
};
Surroundings surroundings_of(const Object& scene);

// The world box around the visible meshes and the vertices of the visible
// "lines" and "points" of a node and below. false when there is none.
bool world_bounds(int64_t handle, double lo[3], double hi[3]);

// The box around the vertices of a "lines" or "points" node, in its space,
// and the largest of its "widths" or "sizes" (1 without them). False without
// a vertex.
bool marks_bounds(const Object& node, double lo[3], double hi[3], double& factor);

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
    int64_t targets = 0, target_calls = 0;  // the pictures drawn into textures
    bool lens = false;
    std::string antialias;  // "", "fxaa" or "msaa": what the drawing smoothed with
    int64_t samples = 0;
    std::vector<std::string> warnings;
    int64_t warning_count = 0;
};

// The scene clock in seconds. It follows the real clock until it is set.
double clock_now();
void clock_set(double seconds);
// While one of these lives the clock answers the time it had when the first was made.
struct ClockHold {
    ClockHold();
    ~ClockHold();
    ClockHold(const ClockHold&) = delete;
    ClockHold& operator=(const ClockHold&) = delete;
};

void mat4_multiply(double out[16], const double a[16], const double b[16]);
bool mat4_invert(double out[16], const double m[16]);

// The window's width / height, or 0 without a window. Set by the backend.
extern double (*viewport_aspect)();
// The window's size in the coordinates of the mouse events; false without a
// window. Set by the backend.
extern bool (*viewport_size)(double& width, double& height);

}  // namespace scene
