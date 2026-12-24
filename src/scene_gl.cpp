#ifdef OPENGL
#include "scene_gl.h"
#include "scene_core.h"
#include "scene_font.h"
#include "scene_ktx2.h"
#include "scene_picture.h"
#include "errors.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#define NOMINMAX
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl.h>
#ifndef APIENTRY
#define APIENTRY
#endif
#else
#include <GL/gl.h>
#endif
#if defined(_WIN32) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unordered_map>
#include <vector>

// The one place where SCENE.* talks to GL, and the one place for the
// differences between desktop GL 3.3 and WebGL2 (__EMSCRIPTEN__).

// Defined in opengl.cpp.
extern bool gl_is_active();
extern bool gl_drawing_size(int& width, int& height);
extern bool gl_mouse_size(int& width, int& height);
extern uint64_t gl_context_generation();
extern void gfx_destroy_window(SDL_Window* window);

#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER    0x8B31
#define GL_FRAGMENT_SHADER  0x8B30
#define GL_COMPILE_STATUS   0x8B81
#define GL_LINK_STATUS      0x8B82
#define GL_INFO_LOG_LENGTH  0x8B84
#define GL_ARRAY_BUFFER     0x8892
#define GL_STATIC_DRAW      0x88E4
#define GL_DYNAMIC_DRAW     0x88E8
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW      0x88E0
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER           0x8D40
#define GL_RENDERBUFFER          0x8D41
#define GL_COLOR_ATTACHMENT0     0x8CE0
#define GL_DEPTH_ATTACHMENT      0x8D00
#define GL_FRAMEBUFFER_COMPLETE  0x8CD5
#define GL_MAX_RENDERBUFFER_SIZE 0x84E8
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_ACTIVE_TEXTURE
#define GL_ACTIVE_TEXTURE 0x84E0
#endif
#ifndef GL_SAMPLER_BINDING
#define GL_SAMPLER_BINDING 0x8919
#define GL_CURRENT_PROGRAM 0x8B8D
#define GL_VERTEX_ARRAY_BINDING 0x85B5
#define GL_ARRAY_BUFFER_BINDING 0x8894
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_RENDERBUFFER_BINDING 0x8CA7
#define GL_BLEND_SRC_RGB 0x80C9
#define GL_BLEND_DST_RGB 0x80C8
#define GL_BLEND_SRC_ALPHA 0x80CB
#define GL_BLEND_DST_ALPHA 0x80CA
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_FUNC_ADD
#define GL_FUNC_ADD 0x8006
#endif
#ifndef GL_MAX
#define GL_MAX 0x8008
#endif
#ifndef GL_MAX_TEXTURE_IMAGE_UNITS
#define GL_MAX_TEXTURE_IMAGE_UNITS 0x8872
#endif
#ifndef GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS
#define GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS 0x8B4D
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_TIME_ELAPSED
#define GL_TIME_ELAPSED 0x88BF
#define GL_QUERY_RESULT 0x8866
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_SAMPLES
#define GL_SAMPLES 0x80A9
#endif
#ifndef GL_MAX_SAMPLES
#define GL_MAX_SAMPLES 0x8D57
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_RGB32F
#define GL_RGB32F 0x8815
#endif
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#define GL_TEXTURE_BINDING_CUBE_MAP 0x8514
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#endif
#ifndef GL_TEXTURE_CUBE_MAP_SEAMLESS
#define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884F
#endif
#ifndef GL_TEXTURE_WRAP_R
#define GL_TEXTURE_WRAP_R 0x8072
#endif
#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL 0x813C
#endif

namespace scene {

namespace {

typedef char      ShaderChar;
typedef ptrdiff_t BufferSize;

struct GlFunctions {
    GLuint (APIENTRY *CreateShader)(GLenum);
    void   (APIENTRY *ShaderSource)(GLuint, GLsizei, const ShaderChar* const*, const GLint*);
    void   (APIENTRY *CompileShader)(GLuint);
    void   (APIENTRY *GetShaderiv)(GLuint, GLenum, GLint*);
    void   (APIENTRY *GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, ShaderChar*);
    void   (APIENTRY *DeleteShader)(GLuint);
    void   (APIENTRY *DeleteProgram)(GLuint);
    GLuint (APIENTRY *CreateProgram)(void);
    void   (APIENTRY *AttachShader)(GLuint, GLuint);
    void   (APIENTRY *LinkProgram)(GLuint);
    void   (APIENTRY *GetProgramiv)(GLuint, GLenum, GLint*);
    void   (APIENTRY *GetProgramInfoLog)(GLuint, GLsizei, GLsizei*, ShaderChar*);
    void   (APIENTRY *UseProgram)(GLuint);
    void   (APIENTRY *GenBuffers)(GLsizei, GLuint*);
    void   (APIENTRY *DeleteBuffers)(GLsizei, const GLuint*);
    void   (APIENTRY *BindBuffer)(GLenum, GLuint);
    void   (APIENTRY *BufferData)(GLenum, BufferSize, const void*, GLenum);
    void   (APIENTRY *GenVertexArrays)(GLsizei, GLuint*);
    void   (APIENTRY *DeleteVertexArrays)(GLsizei, const GLuint*);
    void   (APIENTRY *BindVertexArray)(GLuint);
    void   (APIENTRY *VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    void   (APIENTRY *EnableVertexAttribArray)(GLuint);
    void   (APIENTRY *DisableVertexAttribArray)(GLuint);
    GLint  (APIENTRY *GetUniformLocation)(GLuint, const ShaderChar*);
    void   (APIENTRY *Uniform1i)(GLint, GLint);
    void   (APIENTRY *Uniform3f)(GLint, GLfloat, GLfloat, GLfloat);
    void   (APIENTRY *Uniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
    void   (APIENTRY *Uniform2fv)(GLint, GLsizei, const GLfloat*);
    void   (APIENTRY *Uniform3fv)(GLint, GLsizei, const GLfloat*);
    void   (APIENTRY *GenerateMipmap)(GLenum);
    void   (APIENTRY *UniformMatrix3fv)(GLint, GLsizei, GLboolean, const GLfloat*);
    void   (APIENTRY *UniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat*);
    void   (APIENTRY *GenFramebuffers)(GLsizei, GLuint*);
    void   (APIENTRY *DeleteFramebuffers)(GLsizei, const GLuint*);
    void   (APIENTRY *BindFramebuffer)(GLenum, GLuint);
    void   (APIENTRY *GenRenderbuffers)(GLsizei, GLuint*);
    void   (APIENTRY *DeleteRenderbuffers)(GLsizei, const GLuint*);
    void   (APIENTRY *BindRenderbuffer)(GLenum, GLuint);
    void   (APIENTRY *RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
    void   (APIENTRY *FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
    GLenum (APIENTRY *CheckFramebufferStatus)(GLenum);
    void   (APIENTRY *ActiveTexture)(GLenum);
    void   (APIENTRY *GenSamplers)(GLsizei, GLuint*);
    void   (APIENTRY *BindSampler)(GLuint, GLuint);
    void   (APIENTRY *SamplerParameteri)(GLuint, GLenum, GLint);
    void   (APIENTRY *BlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum);
    void   (APIENTRY *BlendEquationSeparate)(GLenum, GLenum);
    void   (APIENTRY *Uniform1fv)(GLint, GLsizei, const GLfloat*);
    void   (APIENTRY *Uniform4fv)(GLint, GLsizei, const GLfloat*);
    void   (APIENTRY *Uniform1f)(GLint, GLfloat);
    void   (APIENTRY *BufferSubData)(GLenum, BufferSize, BufferSize, const void*);
    void   (APIENTRY *VertexAttribDivisor)(GLuint, GLuint);
    void   (APIENTRY *DrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei);
    void   (APIENTRY *FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    // The timer query is not in every context; these four may be null.
    void   (APIENTRY *GenQueries)(GLsizei, GLuint*);
    void   (APIENTRY *BeginQuery)(GLenum, GLuint);
    void   (APIENTRY *EndQuery)(GLenum);
    void   (APIENTRY *GetQueryObjectui64v)(GLuint, GLenum, uint64_t*);
    // Drawing with samples; without them "msaa" falls back to "fxaa".
    void   (APIENTRY *RenderbufferStorageMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    void   (APIENTRY *Uniform4i)(GLint, GLint, GLint, GLint, GLint);
    void   (APIENTRY *BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
};

GlFunctions gl;

struct GpuGeometry {
    GLuint vao = 0, vbo = 0;
    GLsizei vertex_count = 0;
    uint64_t revision = 0;
    bool colored = false;
    GLuint outline_vbo = 0;  // for each corner the smoothed normal and the weight of the line, made when first drawn
    GLuint skin_vbo = 0;     // for each corner four places in the bones and their shares, with a skin
};

// The instances of one mesh as a buffer of kInstanceFloats floats for each.
struct GpuInstances {
    GLuint buffer = 0;
    uint64_t revision = 0;
    int64_t count = 0;
    bool tinted = false;
    bool glows = false;
};

// For each instance three rows of its matrix, its colour and the tint of its glow.
const size_t kInstanceFloats = 18;

// The triangles of a mesh with "sortfaces" in the order they were last drawn:
// the middle of each triangle in the space of the mesh, made from a geometry
// and its revision, and the element buffer of the corners, sorted for `row`.
struct GpuSortedFaces {
    GLuint buffer = 0;
    int64_t geometry = 0;
    uint64_t revision = ~(uint64_t)0;
    GLsizei corners = 0;
    GLfloat row[4] = {0, 0, 0, 0};
    bool sorted = false;
    std::vector<float> middles;     // 3 for each triangle
    std::vector<float> depths;      // 1 for each triangle
    std::vector<uint32_t> order;    // the triangles, farthest first
    std::vector<uint32_t> elements; // 3 for each triangle
};
const int64_t kMostDrawnTriangles = 50000000;

const int kMostShadows = 4;

// The texture units: the pictures of a material from 0, the depth pictures
// of the lights from kMapSlots, then the morph map, the skin map and the environment.
const int kEnvUnit = kMapSlots + kMostShadows + 2;
// The depth pictures of the lights once more from kDepthUnit, read as depths
// without the comparison, for the search of a light with a size.
const int kDepthUnit = kEnvUnit + 1;
// The colour pictures of the see-through casters of the lights from
// kTintUnit: past the 16 units every GL 3.3 context has, so they are used
// only where the context offers kTintUnit + kMostShadows units.
const int kTintUnit = kDepthUnit + kMostShadows;
// The most pixels of the depth picture the size of a light widens the soft
// edge by, to each side.
const double kMostSizePixels = 32.0;

// A picture file as a texture. One that could not be loaded keeps the reason.
struct GpuTexture {
    GLuint id = 0;
    int64_t bytes = 0;
    std::string why_not;
    uint64_t last_frame = 0;
    bool mips = false;
    bool no_room = false;  // refused for the limit; tried again in a later drawing
    int width = 0, height = 0;
};

// The picture of a "texture" the engine draws. There are two: one is shown
// while the other is drawn, so a surface in the picture can show the picture.
struct GpuTarget {
    GpuTexture shown;
    GLuint pictures[2] = {0, 0}, framebuffer = 0, depth = 0;
    int width = 0, height = 0;
    bool drawn = false;
    uint64_t edit = 0;  // the state of the texture it was drawn for
};

// The picture of the surroundings as a cube map: level 0 mirrors it sharp,
// level `top` as the roughest surface does. `matt` holds what a matt surface
// gets, nine numbers for each colour. One that could not be made keeps the reason.
struct GpuEnvironment {
    GLuint id = 0;
    int top = 0;
    GLfloat matt[27];
    int64_t bytes = 0;
    std::string why_not;
    uint64_t last_frame = 0;
    bool no_room = false;
};

// The program that draws the environment behind everything.
struct BackdropProgram {
    GLuint id = 0, vao = 0;
    GLint u_inverse = -1, u_env = -1, u_env_map = -1;
};

// The morph targets of a geometry as a picture of floats, 3 for each texel:
// first for each corner of the triangles the number of its vertex, then one
// block of a texel for each vertex for the moves of each target, then such
// blocks for the normals of the targets that have them.
struct GpuMorph {
    GLuint texture = 0;
    uint64_t revision = 0;
    bool made = false;
    int width = 0, first = 0, vertices = 0;
    std::vector<int> normal_block;  // for each target the block of its normals, or -1
    std::string why_not;
};

// Where a program takes the mix of morph targets, and whether its last draw mixed.
struct MorphSlots {
    GLint u_morph = -1, u_targets = -1, u_map = -1;
    bool on = false;
    // the same for the bones of a skin
    GLint u_skin = -1, u_skin_map = -1;
    bool skin_on = false;
};

// The matrices of the bones of one mesh in a drawing: 12 numbers for each,
// the three upper rows. Empty when the mesh is drawn without its skin.
struct GpuSkin {
    uint64_t frame = 0;
    std::vector<GLfloat> rows;
};

// A program for a lit material and where its uniforms are.
struct LitProgram {
    GLuint id = 0;
    uint64_t lights_serial = 0;  // the drawing whose lights it holds
    GLint u_mvp = -1, u_world = -1, u_world_normal_matrix = -1, u_color = -1, u_emissive = -1, u_specular = -1;
    GLint u_params = -1, u_camera = -1, u_ambient = -1, u_hemi_sky = -1, u_hemi_ground = -1;
    GLint u_sampler[kMapSlots] = {-1, -1, -1, -1, -1}, u_uv[kMapSlots] = {-1, -1, -1, -1, -1};
    GLint u_alpha = -1, u_fog = -1, u_fog_color = -1, u_depth_row = -1, u_normal_scale = -1, u_triplanar = -1, u_instanced = -1, u_blend = -1;
    uint64_t last_frame = 0;  // the drawing that last used it
    GLint u_dir_to_light = -1, u_dir_color = -1, u_point_place = -1, u_point_color = -1, u_point_range = -1;
    GLint u_spot_place = -1, u_spot_along = -1, u_spot_color = -1, u_spot_range = -1, u_spot_cone = -1;
    GLint u_most = -1;
    GLint u_dir_shadow = -1, u_spot_shadow = -1, u_shadow_matrix = -1, u_shadow_params = -1, u_receive = -1;
    GLint u_shadow_map[kMostShadows] = {-1, -1, -1, -1};
    GLint u_point_shadow = -1, u_cascade_box = -1, u_cascade_how = -1, u_cascade_view = -1;
    GLint u_shadow_light = -1, u_shadow_depth[kMostShadows] = {-1, -1, -1, -1};
    GLint u_shadow_tint[kMostShadows] = {-1, -1, -1, -1};
    MorphSlots morph;
    GLint u_toon = -1, u_toon_shade = -1, u_toon_rim = -1, u_toon_spot = -1, u_toon_up = -1;
    GLint u_env = -1, u_env_map = -1, u_env_matt = -1;
    GLint u_through = -1;
    GLint u_time = -1;
    std::vector<GLint> u_values;  // of a "surface", in the order of its "values"
    std::string why_not;          // why the "surface" is not drawn; id is 0 then
};

// The program that draws the line around a mesh: the plain program with the
// vertices moved outwards on the screen.
struct OutlineProgram {
    GLuint id = 0;
    GLint u_mvp = -1, u_normal_matrix = -1, u_mode = -1, u_color = -1, u_map = -1, u_has_map = -1, u_map_uv = -1;
    GLint u_alpha = -1, u_fog = -1, u_fog_color = -1, u_depth_row = -1, u_instanced = -1, u_blend = -1;
    GLint u_projection = -1, u_outline = -1;
    MorphSlots morph;
};

// The picture of depths one casting light draws into: one view, the six
// faces of a point light or the cascades of a directional light side by side.
struct ShadowTarget {
    GLuint framebuffer = 0, texture = 0;
    int width = 0, height = 0;
    // The colour picture of the see-through casters, drawn with the depth
    // picture as its depth: the light they let through, and 1 minus the
    // depth of the nearest of them.
    GLuint tint_framebuffer = 0, tint = 0, tint_depth = 0;
};

// The program that draws see-through casters into a colour picture.
struct TintProgram {
    GLuint id = 0;
    GLint u_mvp = -1, u_color = -1, u_map = -1, u_has_map = -1, u_map_uv = -1, u_alpha = -1, u_instanced = -1;
    MorphSlots morph;
};

const int kLensLevels = 6;

struct LensStep {
    GLuint framebuffer = 0, texture = 0;
    int width = 0, height = 0;
};

struct LensTarget {
    LensStep scene, sharp, down[kLensLevels], up[kLensLevels];
    GLuint depth = 0, vao = 0, blur = 0, smaller = 0, wider = 0, last = 0, fxaa = 0;
    int width = 0, height = 0, levels = 0;
    bool floats = false, ready = false;
    // The picture after the last step in 8 bits, which FXAA reads.
    LensStep shown;
    // The picture with samples that "msaa" draws into, resolved into `scene`.
    GLuint many = 0, many_color = 0, many_depth = 0;
    int many_width = 0, many_height = 0, many_samples = 0, many_drawn = 0;
    bool many_floats = false;
    // The drawn look: the last step with steps of colour, the step of dots,
    // lines and grain, and the picture after FXAA that this step reads.
    GLuint last_steps = 0, look = 0;
    LensStep smoothed;
    // Ambient occlusion: its programs, the amounts, the amounts blurred along
    // x, and the picture darkened by them that the later steps read; all three
    // pictures in half floats where `scene` has them.
    GLuint shade = 0, shade_blur = 0, shade_apply = 0;
    LensStep amounts, amounts_wide, shaded;
    bool shaded_floats = false;
    // Depth of field: how far the surfaces of each tile spread, and the same
    // with the neighbours of the tile, which bounds the search of the blur.
    GLuint reach_program = 0, reach_wide_program = 0;
    LensStep reach, reach_wide;
};

// The records of an emitter's particles: the burst first, then the stream,
// the particle k of it in the slot k modulo stream_slots.
struct GpuEmitter {
    GLuint vao = 0, buffer = 0;
    int64_t slots = 0, stream_slots = 0, first = 0, last = -1;
    std::vector<double> made_for;
};

struct ParticleProgram {
    GLuint id = 0;
    GLint u_world = -1, u_view = -1, u_proj = -1, u_now = -1, u_gravity = -1, u_from = -1, u_to = -1, u_how = -1;
    GLint u_move = -1, u_turn = -1;
    GLint u_fog = -1, u_fog_color = -1, u_map = -1;
};

// One glyph of an atlas: its step, and where its picture is.
struct LabelGlyph {
    bool drawn = false;          // has a picture in the atlas
    double advance = 0;          // in parts of the em
    float box[4] = {0, 0, 0, 0};   // left, bottom, right, top in parts of the em
    float cell[4] = {0, 0, 0, 0};  // the same corners in pixels of the atlas
    std::string why_not;         // why a glyph with an outline has no picture
};

// The distance pictures of the glyphs of one font file at one resolution,
// 1 byte for each pixel, row 0 at the bottom.
struct GlyphAtlas {
    GLuint texture = 0;
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    int shelf_x = 0, shelf_y = 0, shelf_h = 0;
    std::unordered_map<uint32_t, LabelGlyph> glyphs;
    // Glyphs that found no room since the atlas was emptied, with their steps.
    std::unordered_map<uint32_t, double> no_room;
    uint64_t generation = 0, last_frame = 0, emptied_frame = 0;
};

// The letters of a label as one record for each: box and cell.
struct GpuLabel {
    GLuint vao = 0, buffer = 0;
    std::string made_for;
    uint64_t generation = 0;
    GLsizei count = 0;
    bool unfinished = false;  // letters wait for a later drawing
    std::vector<std::string> warnings;
};

struct LabelProgram {
    GLuint id = 0;
    GLint u_model_view = -1, u_proj = -1, u_how = -1, u_atlas = -1, u_color = -1, u_fog = -1, u_fog_color = -1, u_map = -1;
};

// The records of a "lines" or "points" node in one buffer, each instance a
// view of it.
struct GpuMarks {
    GLuint vao = 0, buffer = 0;
    bool lines = false, made = false;
    uint64_t revision = 0;
    std::vector<double> seen;  // the view the lengths of pixel dashes were measured in, or none
    GLsizei count = 0;         // instances
    int64_t drawn = 0;         // segments or dots among them
};

struct SpriteProgram {
    GLuint id = 0, vao = 0;
    GLint u_proj = -1, u_at = -1, u_box = -1, u_pixel = -1, u_how = -1, u_uv = -1, u_part = -1, u_texels = -1, u_color = -1;
    GLint u_fog = -1, u_fog_color = -1, u_map = -1;
};

struct MarksProgram {
    GLuint id = 0;
    GLint u_mvp = -1, u_port = -1, u_size = -1, u_depth_row = -1, u_dash = -1, u_color = -1, u_how = -1;
    GLint u_fog = -1, u_fog_color = -1;
};

// A font file that could not be read, and the drawing that tried it.
struct FontFailure {
    uint64_t frame = 0;
    std::string why;
};

// What lives in one GL context. It is rebuilt when another context is current.
struct Context {
    SDL_GLContext owner = nullptr;
    uint64_t generation = 0;
    GLuint program = 0;
    GLint u_mvp = -1, u_normal_matrix = -1, u_world_normal_matrix = -1, u_mode = -1, u_color = -1;
    GLint u_map = -1, u_has_map = -1, u_map_uv = -1, u_alpha = -1, u_fog = -1, u_fog_color = -1, u_depth_row = -1;
    GLint u_instanced = -1, u_blend = -1;
    std::unordered_map<uint64_t, LitProgram> lit;
    // A number for each text of a "surface" with the kinds of its "values".
    std::unordered_map<std::string, uint64_t> surfaces;
    uint64_t surfaces_made = 0;
    TintProgram tint_program;
    // Whether see-through casters can colour the light: 0 not yet asked,
    // 1 yes, -1 no, with the reason in tint_why_not.
    int tint_ready = 0;
    std::string tint_why_not;
    std::unordered_map<int64_t, GpuGeometry> geometries;
    std::unordered_map<std::string, GpuTexture> textures;
    std::unordered_map<int64_t, GpuTarget> targets;  // by "texture"
    // Why a picture file that is not in `textures` cannot be loaded, "" for one that looks sound.
    std::unordered_map<std::string, std::string> looked_at;
    std::unordered_map<std::string, GpuEnvironment> environments;  // by the file, or the six files
    BackdropProgram backdrop;
    std::unordered_map<int, GLuint> samplers;
    ShadowTarget shadow[kMostShadows];
    LensTarget lens;
    std::unordered_map<int64_t, GpuEmitter> emitters;
    std::unordered_map<int64_t, GpuInstances> instances;
    std::unordered_map<int64_t, GpuSortedFaces> sorted;  // by mesh
    ParticleProgram particles;
    std::unordered_map<std::string, GlyphAtlas> atlases;  // by font file and resolution
    std::unordered_map<int64_t, GpuLabel> labels;
    std::unordered_map<std::string, FontFailure> font_failures;
    LabelProgram label_program;
    std::unordered_map<int64_t, GpuMarks> marks;  // by node
    MarksProgram line_program, point_program;
    SpriteProgram sprite_program;
    std::unordered_map<int64_t, GpuMorph> morphs;  // by geometry
    std::unordered_map<int64_t, GpuSkin> skins;    // by mesh
    GLuint skin_texture = 0;
    int64_t skin_holds = 0;         // the mesh whose bones the texture holds
    uint64_t skin_frame = 0;        // and the drawing it holds them for
    MorphSlots morph;
    OutlineProgram outline;
    GLuint checker = 0;
    GLuint timer = 0;
    bool timer_waits = false;
};

Context g_context;

// The context SCENE.SNAPSHOT and SCENE.SHEET draw in while no GL.WINDOW is open.
SDL_Window*   g_hidden_window  = nullptr;
SDL_GLContext g_hidden_context = nullptr;
bool          g_hidden_holds_video = false;

#ifdef __EMSCRIPTEN__
const char* kShaderHeader = "#version 300 es\nprecision highp float;\n";
#else
const char* kShaderHeader = "#version 330 core\n";
#endif

// The skin, for every vertex shader that draws a mesh. uSkin: the number of
// bones (0: no skin). uSkinMap: three texels for each bone, the upper rows
// of its matrix. gSkinTurn turns a direction as the bones turned the vertex.
#define SCENE_SKIN_GLSL \
    "layout(location = 8) in vec4 aJoints;\n" \
    "layout(location = 9) in vec4 aShares;\n" \
    "uniform int uSkin;\n" \
    "uniform highp sampler2D uSkinMap;\n" \
    "mat3 gSkinTurn = mat3(1.0);\n" \
    "void sceneSkin(inout vec3 position, inout vec3 normal) {\n" \
    "    if (uSkin == 0) return;\n" \
    "    vec4 r0 = vec4(0.0), r1 = vec4(0.0), r2 = vec4(0.0);\n" \
    "    for (int k = 0; k < 4; k++) {\n" \
    "        float share = aShares[k];\n" \
    "        if (share <= 0.0) continue;\n" \
    "        int at = min(int(aJoints[k] + 0.5), uSkin - 1) * 3;\n" \
    "        r0 += share * texelFetch(uSkinMap, ivec2(at, 0), 0);\n" \
    "        r1 += share * texelFetch(uSkinMap, ivec2(at + 1, 0), 0);\n" \
    "        r2 += share * texelFetch(uSkinMap, ivec2(at + 2, 0), 0);\n" \
    "    }\n" \
    "    vec4 p = vec4(position, 1.0);\n" \
    "    position = vec3(dot(r0, p), dot(r1, p), dot(r2, p));\n" \
    "    gSkinTurn = mat3(cross(r1.xyz, r2.xyz), cross(r2.xyz, r0.xyz), cross(r0.xyz, r1.xyz));\n" \
    "    normal = normal * gSkinTurn;\n" \
    "}\n"

// The mix of morph targets, for every vertex shader that draws a mesh.
// uMorph: the number of targets (0: nothing is mixed), the width of the map,
// the texels before the first block, the vertices. uMorphTargets: for each
// target its weight and the block of its normals, or -1.
#define SCENE_MORPH_GLSL \
    "uniform ivec4 uMorph;\n" \
    "uniform vec2 uMorphTargets[64];\n" \
    "uniform highp sampler2D uMorphMap;\n" \
    "vec3 morphTexel(int at) {\n" \
    "    return texelFetch(uMorphMap, ivec2(at % uMorph.y, at / uMorph.y), 0).xyz;\n" \
    "}\n" \
    "void sceneMorph(inout vec3 position, inout vec3 normal) {\n" \
    "    if (uMorph.x == 0) return;\n" \
    "    int vertex = int(morphTexel(gl_VertexID).x + 0.5);\n" \
    "    for (int i = 0; i < uMorph.x; i++) {\n" \
    "        vec2 target = uMorphTargets[i];\n" \
    "        if (target.x == 0.0) continue;\n" \
    "        position += target.x * morphTexel(uMorph.z + i * uMorph.w + vertex);\n" \
    "        if (target.y >= 0.0) normal += target.x * morphTexel(uMorph.z + int(target.y + 0.5) * uMorph.w + vertex);\n" \
    "    }\n" \
    "}\n" \
    SCENE_SKIN_GLSL

// The corner of a triangle is taken from the vertex number, so the wireframe
// needs triangles that are not indexed.
const char* kVertexShader =
    "layout(location = 0) in vec3 aPosition;\n"
    "layout(location = 1) in vec3 aNormal;\n"
    "layout(location = 2) in vec2 aUv;\n"
    "uniform mat4 uMvp;\n"
    "uniform mat3 uNormalMatrix;\n"
    "uniform mat3 uWorldNormalMatrix;\n"
    "uniform vec4 uDepthRow;\n"
    "out float vDepth;\n"
    "out vec3 vNormal;\n"
    "out vec3 vWorldNormal;\n"
    "out vec2 vUv;\n"
    "out vec3 vCorner;\n"
    "layout(location = 3) in vec4 aRow0;\n"
    "layout(location = 4) in vec4 aRow1;\n"
    "layout(location = 5) in vec4 aRow2;\n"
    "layout(location = 6) in vec3 aTint;\n"
    "layout(location = 7) in vec3 aColor;\n"
    "uniform vec4 uInstanced;\n"
    "out vec3 vTint;\n"
    "#ifdef OUTLINE\n"
    "layout(location = 15) in vec4 aOutline;\n"
    "uniform mat4 uProjection;\n"
    "uniform vec4 uOutline;\n"
    "#endif\n"
    SCENE_MORPH_GLSL
    "void main() {\n"
    "    vec3 basePlace = aPosition;\n"
    "    vec3 baseNormal = aNormal;\n"
    // morph mix
    "    sceneMorph(basePlace, baseNormal);\n"
    "    sceneSkin(basePlace, baseNormal);\n"
    "    vec3 place = basePlace;\n"
    "    vec3 normal = baseNormal;\n"
    "    // object-space position final\n"
    "    vTint = vec3(1.0);\n"
    "    if (uInstanced.x > 0.5) {\n"
    "        vec4 p = vec4(basePlace, 1.0);\n"
    "        place = vec3(dot(aRow0, p), dot(aRow1, p), dot(aRow2, p));\n"
    "        normal = vec3(dot(cross(aRow1.xyz, aRow2.xyz), baseNormal), dot(cross(aRow2.xyz, aRow0.xyz), baseNormal),\n"
    "                      dot(cross(aRow0.xyz, aRow1.xyz), baseNormal));\n"
    "        if (uInstanced.y > 0.5) vTint = aTint;\n"
    "    }\n"
    "    if (uInstanced.z > 0.5) vTint *= aColor;\n"
    "    vNormal = uNormalMatrix * normal;\n"
    "    vWorldNormal = uWorldNormalMatrix * normal;\n"
    "    vUv = aUv;\n"
    "    vDepth = dot(uDepthRow, vec4(place, 1.0));\n"
    "    int corner = gl_VertexID % 3;\n"
    "    vCorner = vec3(corner == 0 ? 1.0 : 0.0, corner == 1 ? 1.0 : 0.0, corner == 2 ? 1.0 : 0.0);\n"
    "    gl_Position = uMvp * vec4(place, 1.0);\n"
    // The line: the vertex goes along its smoothed normal as the screen shows
    // it. A normal that lies across the view moves it by uOutline.x pixels
    // times its weight and times the length the normal was given, one that
    // points at the camera not at all. uOutline.yz is half the picture in
    // pixels. The depth of the vertex stays. The line takes no tint.
    "#ifdef OUTLINE\n"
    "    vTint = vec3(1.0);\n"
    "    float reach = length(aOutline.xyz);\n"
    "    vec3 away = aOutline.xyz * gSkinTurn;\n"
    "    if (uInstanced.x > 0.5)\n"
    "        away = vec3(dot(cross(aRow1.xyz, aRow2.xyz), aOutline.xyz), dot(cross(aRow2.xyz, aRow0.xyz), aOutline.xyz),\n"
    "                    dot(cross(aRow0.xyz, aRow1.xyz), aOutline.xyz));\n"
    "    away = uNormalMatrix * away;\n"
    "    float turned = length(away);\n"
    "    if (reach > 0.0 && turned > 0.0 && gl_Position.w > 0.0) {\n"
    "        vec4 leans = uProjection * vec4(away * (reach / turned), 0.0);\n"
    "        vec2 across = (leans.xy * gl_Position.w - gl_Position.xy * leans.w) * uOutline.yz /\n"
    "                      (gl_Position.w * uProjection[1][1] * uOutline.z);\n"
    "        float far = length(across);\n"
    "        if (far > reach) across *= reach / far;\n"
    "        gl_Position.xy += across * (uOutline.x * aOutline.w * gl_Position.w) / uOutline.yz;\n"
    "    }\n"
    "#endif\n"
    "}\n";

// uMode 0: one colour. 1: the view-space normal as a colour. 2: the uv checker.
// 3: triangle edges only. 4: the same faint white for every surface.
// 5: the world-space normal as a colour.
const char* kFragmentShader =
    "#ifndef N_SHADOW\n"
    "#define N_SHADOW 0\n"
    "#endif\n"
    "#ifndef N_DIR\n"
    "#define N_DIR 0\n"
    "#endif\n"
    "#ifndef N_SPOT\n"
    "#define N_SPOT 0\n"
    "#endif\n"
    "in vec3 vNormal;\n"
    "in vec3 vWorldNormal;\n"
    "in vec2 vUv;\n"
    "in vec3 vCorner;\n"
    "in vec3 vTint;\n"
    "uniform float uBlend;\n"
    "uniform int uMode;\n"
    "uniform vec3 uColor;\n"
    "uniform sampler2D uMap;\n"
    "uniform int uHasMap;\n"
    "uniform vec4 uMapUv;\n"
    "uniform vec4 uAlpha;\n"
    "uniform vec4 uFog;\n"
    "uniform vec3 uFogColor;\n"
    "in float vDepth;\n"
    "#if N_SHADOW > 0\n"
    "#ifdef GL_ES\n"
    "precision highp sampler2DShadow;\n"
    "#endif\n"
    "uniform sampler2DShadow uShadowMap0;\n"
    "#if N_SHADOW > 1\n"
    "uniform sampler2DShadow uShadowMap1;\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "uniform sampler2DShadow uShadowMap2;\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "uniform sampler2DShadow uShadowMap3;\n"
    "#endif\n"
    "uniform mat4 uShadowMatrix[N_SHADOW];\n"
    "uniform vec3 uShadowParams[N_SHADOW];\n"
    "uniform float uReceive;\n"
    "#if N_DIR > 0\n"
    "uniform float uDirShadow[N_DIR];\n"
    "#endif\n"
    "#if N_SPOT > 0\n"
    "uniform float uSpotShadow[N_SPOT];\n"
    "#endif\n"
    "#endif\n"
    "out vec4 fragColor;\n"
    "#if N_SHADOW > 0\n"
    "float shadowTap(int which, vec3 at) {\n"
    "#if N_SHADOW > 1\n"
    "    if (which == 1) return texture(uShadowMap1, at);\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "    if (which == 2) return texture(uShadowMap2, at);\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "    if (which == 3) return texture(uShadowMap3, at);\n"
    "#endif\n"
    "    return texture(uShadowMap0, at);\n"
    "}\n"
    "float arrives(float which) {\n"
    "    if (which < 0.0 || uReceive < 0.5) return 1.0;\n"
    "    int i = int(which + 0.5);\n"
    "    vec4 seen = uShadowMatrix[i] * vec4(vWorldPlace, 1.0);\n"
    "    if (seen.w <= 0.0) return 1.0;\n"
    "    vec3 at = seen.xyz / seen.w * 0.5 + 0.5;\n"
    "    if (at.x < 0.0 || at.x > 1.0 || at.y < 0.0 || at.y > 1.0 || at.z < 0.0 || at.z > 1.0) return 1.0;\n"
    "    float nearer = uShadowParams[i].x;\n"
    "    if (uShadowParams[i].z > 0.0) nearer *= uShadowParams[i].z / (seen.w * seen.w);\n"
    "    at.z -= nearer;\n"
    "    float wide = uShadowParams[i].y;\n"
    "    if (wide <= 0.0) return shadowTap(i, at);\n"
    "    float sum = 0.0;\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "        for (int y = -1; y <= 1; y++) sum += shadowTap(i, at + vec3(float(x) * wide, float(y) * wide, 0.0));\n"
    "    return sum / 9.0;\n"
    "}\n"
    "#endif\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    "void main() {\n"
    "    if (uMode == 1) {\n"
    "        fragColor = vec4(normalize(vNormal) * 0.5 + 0.5, 1.0);\n"
    "    } else if (uMode == 2) {\n"
    "        vec2 field = floor(vUv * 8.0);\n"
    "        float shade = mod(field.x + field.y, 2.0) < 0.5 ? 0.55 : 1.0;\n"
    "        fragColor = vec4(vec3(0.15 + 0.85 * vUv.x, 0.15 + 0.85 * vUv.y, 0.25) * shade, 1.0);\n"
    "    } else if (uMode == 3) {\n"
    "        vec3 across = vCorner / max(fwidth(vCorner), vec3(1e-6));\n"
    "        if (min(across.x, min(across.y, across.z)) > 1.0) discard;\n"
    "        fragColor = vec4(1.0);\n"
    "    } else if (uMode == 4) {\n"
    "        fragColor = vec4(vec3(0.125), 1.0);\n"
    "    } else if (uMode == 5) {\n"
    "        fragColor = vec4(normalize(vWorldNormal) * 0.5 + 0.5, 1.0);\n"
    "    } else {\n"
    "        vec3 base = uColor * vTint;\n"
    "        float alpha = uAlpha.x;\n"
    "        float cover = uAlpha.w;\n"
    "        if (uHasMap == 1) {\n"
    "            vec4 texel = texture(uMap, vUv * uMapUv.xy + uMapUv.zw);\n"
    "            base *= texel.rgb;\n"
    "            cover *= texel.a;\n"
    "            alpha *= mix(1.0, texel.a, uAlpha.y);\n"
    "        }\n"
    // The line takes the alpha of the map for the test and none of its colour.
    "#ifdef OUTLINE\n"
    "        base = uColor;\n"
    "#endif\n"
    "        if (cover < uAlpha.z) discard;\n"
    "        float fogged = fogShare(vDepth);\n"
    "        if (uBlend > 1.5) fragColor = vec4(mix(mix(vec3(1.0), base, alpha), vec3(1.0), fogged), 1.0);\n"
    "        else if (uBlend > 0.5) fragColor = vec4(base * (1.0 - fogged), alpha);\n"
    "        else fragColor = vec4(mix(base, uFogColor, fogged), alpha);\n"
    "    }\n"
    "}\n";

[[noreturn]] void fail(const char* fn, const std::string& what) {
    throw jdError(ErrCode::RUNTIME_ERROR, std::string(fn) + ": " + what);
}

void load_functions(const char* fn) {
    #define LOAD(name) \
        gl.name = (decltype(gl.name))SDL_GL_GetProcAddress("gl" #name); \
        if (!gl.name) fail(fn, "the GL context lacks gl" #name);
    LOAD(CreateShader) LOAD(ShaderSource) LOAD(CompileShader) LOAD(GetShaderiv)
    LOAD(GetShaderInfoLog) LOAD(DeleteShader) LOAD(DeleteProgram) LOAD(CreateProgram) LOAD(AttachShader)
    LOAD(LinkProgram) LOAD(GetProgramiv) LOAD(GetProgramInfoLog) LOAD(UseProgram)
    LOAD(GenBuffers) LOAD(DeleteBuffers) LOAD(BindBuffer) LOAD(BufferData)
    LOAD(GenVertexArrays) LOAD(DeleteVertexArrays) LOAD(BindVertexArray)
    LOAD(VertexAttribPointer) LOAD(EnableVertexAttribArray) LOAD(GetUniformLocation)
    LOAD(Uniform1i) LOAD(Uniform3f) LOAD(UniformMatrix3fv) LOAD(UniformMatrix4fv)
    LOAD(Uniform4f) LOAD(Uniform2fv) LOAD(Uniform3fv) LOAD(GenerateMipmap)
    LOAD(GenFramebuffers) LOAD(DeleteFramebuffers) LOAD(BindFramebuffer)
    LOAD(GenRenderbuffers) LOAD(DeleteRenderbuffers) LOAD(BindRenderbuffer)
    LOAD(RenderbufferStorage) LOAD(FramebufferRenderbuffer) LOAD(CheckFramebufferStatus)
    LOAD(ActiveTexture) LOAD(GenSamplers) LOAD(BindSampler) LOAD(SamplerParameteri) LOAD(BlendFuncSeparate)
    LOAD(BlendEquationSeparate)
    LOAD(Uniform1fv) LOAD(Uniform1f) LOAD(FramebufferTexture2D)
    LOAD(BufferSubData) LOAD(VertexAttribDivisor) LOAD(DrawArraysInstanced) LOAD(DisableVertexAttribArray)
    LOAD(Uniform4i) LOAD(Uniform4fv)
    #undef LOAD
    #define LOAD_IF_THERE(name) gl.name = (decltype(gl.name))SDL_GL_GetProcAddress("gl" #name);
    LOAD_IF_THERE(GenQueries) LOAD_IF_THERE(BeginQuery) LOAD_IF_THERE(EndQuery) LOAD_IF_THERE(GetQueryObjectui64v)
    LOAD_IF_THERE(RenderbufferStorageMultisample) LOAD_IF_THERE(BlitFramebuffer)
    #undef LOAD_IF_THERE
}

// The compiler's log, followed by the source line its first message points
// at. Drivers write the place as 0(12) or as 0:12.
std::string log_with_line(const std::string& log, const std::string& source) {
    size_t at = std::string::npos;
    for (const char* mark : {"0(", "0:"}) {
        size_t found = log.find(mark);
        if (found != std::string::npos && found + 2 < log.size() &&
            log[found + 2] >= '0' && log[found + 2] <= '9' && found < at)
            at = found;
    }
    if (at == std::string::npos) return log;
    long wanted = 0;
    for (size_t i = at + 2; i < log.size() && log[i] >= '0' && log[i] <= '9' && wanted < 100000; i++)
        wanted = wanted * 10 + (log[i] - '0');
    size_t start = 0;
    for (long line = 1; line < wanted; line++) {
        start = source.find('\n', start);
        if (start == std::string::npos) return log;
        start++;
    }
    size_t end = source.find('\n', start);
    if (end == std::string::npos) end = source.size();
    return log + "\n  line " + std::to_string(wanted) + ": " + source.substr(start, end - start);
}

// The number of a "surface" as a source text, and what the last compiler or linker said.
const int kSurfaceText = 7;
std::string g_shader_log;

GLuint compile_shader(GLenum type, const char* body, const char* fn) {
    GLuint shader = gl.CreateShader(type);
    const std::string source = std::string(kShaderHeader) + body;
    const ShaderChar* parts[1] = {source.c_str()};
    gl.ShaderSource(shader, 1, parts, nullptr);
    gl.CompileShader(shader);
    GLint ok = 0;
    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint len = 0;
        gl.GetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        std::vector<char> log((size_t)(len > 0 ? len : 0) + 1, '\0');
        gl.GetShaderInfoLog(shader, len, nullptr, log.data());
        gl.DeleteShader(shader);
        g_shader_log = log.data();
        fail(fn, "shader compile failed: " + log_with_line(log.data(), source));
    }
    return shader;
}

GLuint link_program(const std::string& vertex, const std::string& fragment, const char* fn) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex.c_str(), fn);
    GLuint fs = 0;
    try {
        fs = compile_shader(GL_FRAGMENT_SHADER, fragment.c_str(), fn);
    } catch (...) {
        gl.DeleteShader(vs);
        throw;
    }
    GLuint program = gl.CreateProgram();
    gl.AttachShader(program, vs);
    gl.AttachShader(program, fs);
    gl.LinkProgram(program);
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    GLint ok = 0;
    gl.GetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        GLint len = 0;
        gl.GetProgramiv(program, GL_INFO_LOG_LENGTH, &len);
        std::vector<char> log((size_t)(len > 0 ? len : 0) + 1, '\0');
        gl.GetProgramInfoLog(program, len, nullptr, log.data());
        gl.DeleteProgram(program);
        g_shader_log = log.data();
        fail(fn, std::string("shader link failed: ") + log.data());
    }
    return program;
}

void build_program(const char* fn) {
    GLuint program = link_program(kVertexShader, kFragmentShader, fn);
    g_context.program = program;
    g_context.u_mvp = gl.GetUniformLocation(program, "uMvp");
    g_context.u_normal_matrix = gl.GetUniformLocation(program, "uNormalMatrix");
    g_context.u_world_normal_matrix = gl.GetUniformLocation(program, "uWorldNormalMatrix");
    g_context.u_mode = gl.GetUniformLocation(program, "uMode");
    g_context.u_color = gl.GetUniformLocation(program, "uColor");
    g_context.u_map = gl.GetUniformLocation(program, "uMap");
    g_context.u_has_map = gl.GetUniformLocation(program, "uHasMap");
    g_context.u_map_uv = gl.GetUniformLocation(program, "uMapUv");
    g_context.u_alpha = gl.GetUniformLocation(program, "uAlpha");
    g_context.u_fog = gl.GetUniformLocation(program, "uFog");
    g_context.u_fog_color = gl.GetUniformLocation(program, "uFogColor");
    g_context.u_depth_row = gl.GetUniformLocation(program, "uDepthRow");
    g_context.u_instanced = gl.GetUniformLocation(program, "uInstanced");
    g_context.u_blend = gl.GetUniformLocation(program, "uBlend");
    g_context.morph.u_morph = gl.GetUniformLocation(program, "uMorph");
    g_context.morph.u_targets = gl.GetUniformLocation(program, "uMorphTargets");
    g_context.morph.u_map = gl.GetUniformLocation(program, "uMorphMap");
    g_context.morph.u_skin = gl.GetUniformLocation(program, "uSkin");
    g_context.morph.u_skin_map = gl.GetUniformLocation(program, "uSkinMap");
}

bool g_keep_video = false;

void drop_hidden_context() {
    bool video = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (!video) { g_hidden_context = nullptr; g_hidden_window = nullptr; }
    if (g_context.owner == g_hidden_context) g_context = Context();
    if (g_hidden_context) SDL_GL_DestroyContext(g_hidden_context);
    if (g_hidden_window) gfx_destroy_window(g_hidden_window);
    g_hidden_context = nullptr;
    g_hidden_window = nullptr;
    if (video && g_hidden_holds_video && !g_keep_video) SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
    g_hidden_holds_video = false;
}

// The window of the hidden context. In the browser it has a canvas of its own
// outside the visible page: two windows on one canvas share its size and its
// context, and closing one takes both from the other.
SDL_Window* make_hidden_window() {
#ifdef __EMSCRIPTEN__
    EM_ASM({
        if (document.getElementById("jdb-hidden-canvas")) return;
        const canvas = document.createElement("canvas");
        canvas.id = "jdb-hidden-canvas";
        canvas.style.cssText = "position:fixed;left:-100px;top:0;width:16px;height:16px;pointer-events:none";
        document.body.appendChild(canvas);
    });
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 16);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 16);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_EMSCRIPTEN_CANVAS_ID_STRING, "#jdb-hidden-canvas");
    SDL_Window* window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return window;
#else
    return SDL_CreateWindow("", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
#endif
}

void use_hidden_context(const char* fn) {
    // SDL video was shut down under the hidden window: it is gone with it.
    if (g_hidden_context && !SDL_WasInit(SDL_INIT_VIDEO)) {
        if (g_context.owner == g_hidden_context) g_context = Context();
        g_hidden_context = nullptr;
        g_hidden_window = nullptr;
        g_hidden_holds_video = false;
    }
    if (g_hidden_context) {
        if (!SDL_GL_MakeCurrent(g_hidden_window, g_hidden_context))
            fail(fn, std::string("no GL context: ") + SDL_GetError());
        return;
    }
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
        fail(fn, std::string("no GL context: ") + SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    g_hidden_holds_video = true;
    g_hidden_window = make_hidden_window();
    if (g_hidden_window) g_hidden_context = SDL_GL_CreateContext(g_hidden_window);
    if (!g_hidden_context) {
        std::string why = SDL_GetError();
        drop_hidden_context();
        fail(fn, "no GL context: " + why);
    }
    SDL_GL_MakeCurrent(g_hidden_window, g_hidden_context);
    g_context = Context();
    static bool at_exit_set = false;
    if (!at_exit_set) { std::atexit(drop_hidden_context); at_exit_set = true; }
}

// Makes g_context describe the context that is current. The ids of a context
// that is gone are dropped, not deleted. A GL.WINDOW replaces the hidden context.
void sync_context(const char* fn) {
    SDL_GLContext current = SDL_GL_GetCurrentContext();
    if (g_hidden_context && current != g_hidden_context) {
        SDL_Window* window = SDL_GL_GetCurrentWindow();
        // The window that took over lives on the video the hidden one started.
        g_keep_video = true;
        drop_hidden_context();
        g_keep_video = false;
        SDL_GL_MakeCurrent(window, current);
    }
    uint64_t generation = gl_context_generation();
    bool same = g_context.owner == current && g_context.program != 0 &&
                (current == g_hidden_context || g_context.generation == generation);
    if (same) return;
    g_context = Context();
    g_context.owner = current;
    g_context.generation = generation;
    load_functions(fn);
    build_program(fn);
}

const int kVertexFloats = 8;

// The triangles laid out corner by corner, three vertices for each: the
// wireframe view tells the corners of a triangle apart by gl_VertexID.
std::vector<float> corner_data(const Shape& shape) {
    std::vector<float> out;
    const bool colored = shape.colors.size() == shape.positions.size() && !shape.colors.empty();
    out.reserve(shape.indices.size() * (kVertexFloats + (colored ? 3 : 0)));
    for (uint32_t i : shape.indices) {
        for (int axis = 0; axis < 3; axis++) out.push_back((float)shape.positions[i * 3 + axis]);
        out.insert(out.end(), &shape.normals[i * 3], &shape.normals[i * 3] + 3);
        out.insert(out.end(), &shape.uvs[i * 2], &shape.uvs[i * 2] + 2);
        if (colored) out.insert(out.end(), &shape.colors[i * 3], &shape.colors[i * 3] + 3);
    }
    return out;
}

void delete_geometry(GpuGeometry& g) {
    if (g.outline_vbo) gl.DeleteBuffers(1, &g.outline_vbo);
    if (g.skin_vbo) gl.DeleteBuffers(1, &g.skin_vbo);
    if (g.vbo) gl.DeleteBuffers(1, &g.vbo);
    if (g.vao) gl.DeleteVertexArrays(1, &g.vao);
    g = GpuGeometry();
}

GpuGeometry& gpu_geometry(int64_t handle, const Object& geometry) {
    GpuGeometry& g = g_context.geometries[handle];
    if (g.vao != 0 && g.revision == geometry.revision) return g;
    delete_geometry(g);
    const Shape& shape = shape_of(geometry);
    std::vector<float> data = corner_data(shape);
    g.colored = shape.colors.size() == shape.positions.size() && !shape.colors.empty();
    const int floats = kVertexFloats + (g.colored ? 3 : 0);
    gl.GenVertexArrays(1, &g.vao);
    gl.BindVertexArray(g.vao);
    gl.GenBuffers(1, &g.vbo);
    gl.BindBuffer(GL_ARRAY_BUFFER, g.vbo);
    gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
    const GLsizei stride = floats * sizeof(float);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)0);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (const void*)(3 * sizeof(float)));
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (const void*)(6 * sizeof(float)));
    gl.EnableVertexAttribArray(2);
    if (g.colored) {
        gl.VertexAttribPointer(7, 3, GL_FLOAT, GL_FALSE, stride, (const void*)(8 * sizeof(float)));
        gl.EnableVertexAttribArray(7);
    }
    g.vertex_count = (GLsizei)(data.size() / floats);
    g.revision = geometry.revision;
    // A skin: for each corner the four places in the bones and their shares.
    const size_t vertices = shape.positions.size() / 3;
    if (geometry.kind == Kind::Geometry && vertices > 0 && geometry.joints.size() == vertices * 4 &&
        geometry.jointweights.size() == vertices * 4) {
        std::vector<float> skin;
        skin.reserve(shape.indices.size() * 8);
        for (uint32_t i : shape.indices) {
            for (size_t k = 0; k < 4; k++) skin.push_back((float)geometry.joints[(size_t)i * 4 + k]);
            for (size_t k = 0; k < 4; k++) skin.push_back((float)geometry.jointweights[(size_t)i * 4 + k]);
        }
        gl.GenBuffers(1, &g.skin_vbo);
        gl.BindBuffer(GL_ARRAY_BUFFER, g.skin_vbo);
        gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(skin.size() * sizeof(float)), skin.data(), GL_STATIC_DRAW);
        gl.VertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (const void*)0);
        gl.EnableVertexAttribArray(8);
        gl.VertexAttribPointer(9, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (const void*)(4 * sizeof(float)));
        gl.EnableVertexAttribArray(9);
    }
    return g;
}

void delete_target(GpuTarget& t);

void drop_freed_geometries() {
    for (auto it = g_context.targets.begin(); it != g_context.targets.end();) {
        const Object* o = find(it->first);
        if (o && o->kind == Kind::Texture && (o->picture_camera != 0 || o->picture_mirror != 0)) { ++it; continue; }
        delete_target(it->second);
        it = g_context.targets.erase(it);
    }
    for (auto it = g_context.morphs.begin(); it != g_context.morphs.end();) {
        const Object* o = find(it->first);
        if (o && !o->morphs.empty()) { ++it; continue; }
        if (it->second.texture) glDeleteTextures(1, &it->second.texture);
        it = g_context.morphs.erase(it);
    }
    for (auto it = g_context.skins.begin(); it != g_context.skins.end();) {
        const Object* o = find(it->first);
        if (o && !o->bones.empty()) { ++it; continue; }
        it = g_context.skins.erase(it);
    }
    for (auto it = g_context.geometries.begin(); it != g_context.geometries.end();) {
        const Object* o = find(it->first);
        if (o && is_geometry(o->kind)) { ++it; continue; }
        delete_geometry(it->second);
        it = g_context.geometries.erase(it);
    }
    for (auto it = g_context.instances.begin(); it != g_context.instances.end();) {
        const Object* o = find(it->first);
        if (o && o->kind == Kind::Mesh && !o->instances.empty()) { ++it; continue; }
        gl.DeleteBuffers(1, &it->second.buffer);
        it = g_context.instances.erase(it);
    }
    for (auto it = g_context.sorted.begin(); it != g_context.sorted.end();) {
        const Object* o = find(it->first);
        if (o && o->kind == Kind::Mesh && o->sortfaces) { ++it; continue; }
        if (it->second.buffer) gl.DeleteBuffers(1, &it->second.buffer);
        it = g_context.sorted.erase(it);
    }
    for (auto it = g_context.emitters.begin(); it != g_context.emitters.end();) {
        const Object* o = find(it->first);
        if (o && o->kind == Kind::Emitter) { ++it; continue; }
        gl.DeleteVertexArrays(1, &it->second.vao);
        gl.DeleteBuffers(1, &it->second.buffer);
        it = g_context.emitters.erase(it);
    }
    for (auto it = g_context.marks.begin(); it != g_context.marks.end();) {
        const Object* o = find(it->first);
        if (o && (o->kind == Kind::Lines || o->kind == Kind::Points)) { ++it; continue; }
        gl.DeleteVertexArrays(1, &it->second.vao);
        gl.DeleteBuffers(1, &it->second.buffer);
        it = g_context.marks.erase(it);
    }
    for (auto it = g_context.labels.begin(); it != g_context.labels.end();) {
        const Object* o = find(it->first);
        if (o && o->kind == Kind::Label) { ++it; continue; }
        gl.DeleteVertexArrays(1, &it->second.vao);
        gl.DeleteBuffers(1, &it->second.buffer);
        it = g_context.labels.erase(it);
    }
}

Stats g_stats;
uint64_t g_frame = 0;
// The builtin a drawing runs for, for the errors raised while it draws.
const char* g_drawing_fn = "SCENE";
const size_t kMostWarnings = 32;

// The same warning is kept once per drawing.
void warn(const std::string& text) {
    for (const std::string& kept : g_stats.warnings)
        if (kept == text) return;
    g_stats.warning_count++;
    if (g_stats.warnings.size() < kMostWarnings) g_stats.warnings.push_back(text);
}

// Fills the bound texture from rows without padding and leaves the unpack
// alignment as the program had it.
void upload_rgba(int w, int h, const unsigned char* texels) {
    GLint alignment_before = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment_before);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment_before);
}

// 8 x 8 fields of magenta and black, what a picture that is missing looks like.
GLuint checker_texture() {
    if (g_context.checker) return g_context.checker;
    unsigned char texels[8 * 8 * 4];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            unsigned char* t = texels + (y * 8 + x) * 4;
            bool lit = (x + y) % 2 == 0;
            t[0] = lit ? 255 : 0; t[1] = 0; t[2] = lit ? 255 : 0; t[3] = 255;
        }
    glGenTextures(1, &g_context.checker);
    glBindTexture(GL_TEXTURE_2D, g_context.checker);
    upload_rgba(8, 8, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return g_context.checker;
}

// The most pixels along one side and in all that a picture file may have.
const int64_t kMostSide = 16384;
const int64_t kMostPixels = 8192LL * 8192LL;

// Reads the size a PNG or JPG file states in its header. false for any other
// file.
bool header_size(SDL_IOStream* io, int64_t& w, int64_t& h) {
    unsigned char head[24];
    if (SDL_ReadIO(io, head, 2) != 2) return false;
    if (head[0] == 0x89 && head[1] == 'P') {
        static const unsigned char rest[6] = {'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        if (SDL_ReadIO(io, head + 2, 22) != 22) return false;
        if (std::memcmp(head + 2, rest, 6) != 0 || std::memcmp(head + 12, "IHDR", 4) != 0) return false;
        w = ((int64_t)head[16] << 24) | (head[17] << 16) | (head[18] << 8) | head[19];
        h = ((int64_t)head[20] << 24) | (head[21] << 16) | (head[22] << 8) | head[23];
        return true;
    }
    if (head[0] != 0xFF || head[1] != 0xD8) return false;
    for (int segment = 0; segment < 4096; segment++) {
        unsigned char mark[2];
        if (SDL_ReadIO(io, mark, 2) != 2 || mark[0] != 0xFF) return false;
        while (mark[1] == 0xFF)
            if (SDL_ReadIO(io, mark + 1, 1) != 1) return false;
        const unsigned char m = mark[1];
        if (m == 0xD9 || m == 0xDA) return false;
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
        unsigned char len[2];
        if (SDL_ReadIO(io, len, 2) != 2) return false;
        const int length = (len[0] << 8) | len[1];
        if (length < 2) return false;
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            unsigned char frame[5];
            if (length < 7 || SDL_ReadIO(io, frame, 5) != 5) return false;
            h = (frame[1] << 8) | frame[2];
            w = (frame[3] << 8) | frame[4];
            return true;
        }
        if (SDL_SeekIO(io, length - 2, SDL_IO_SEEK_CUR) < 0) return false;
    }
    return false;
}

// Where the bytes of a picture come from: a file, or a picture held in memory.
struct PictureSource {
    const std::string& path;
    const scene::HeldPicture* held = nullptr;
    PictureSource(const std::string& file) : path(file) {}
    PictureSource(const std::string& file, const std::shared_ptr<const scene::HeldPicture>& in_memory)
        : path(file), held(in_memory.get()) {}
    SDL_IOStream* open() const {
        return held ? SDL_IOFromConstMem(held->bytes.data(), held->bytes.size()) : SDL_IOFromFile(path.c_str(), "rb");
    }
    // What the picture is kept by, and what a warning calls it.
    const std::string& key() const { return held ? held->key : path; }
    const std::string& name() const { return held ? held->label : path; }
};

// Opens a PNG or JPG file and reads its size from the header, or answers
// nullptr with the reason in `why`.
SDL_IOStream* open_picture(const PictureSource& from, int64_t& w, int64_t& h, std::string& why) {
    SDL_IOStream* io = from.open();
    if (!io) { why = SDL_GetError(); return nullptr; }
    if (!header_size(io, w, h)) {
        SDL_CloseIO(io);
        why = "it is not a PNG or JPG picture";
        return nullptr;
    }
    if (w < 1 || h < 1 || w > kMostSide || h > kMostSide || w * h > kMostPixels) {
        SDL_CloseIO(io);
        why = "the picture is " + std::to_string(w) + " x " + std::to_string(h) + ", a picture has up to " +
              std::to_string(kMostSide) + " pixels on a side and " + std::to_string(kMostPixels) + " in all";
        return nullptr;
    }
    return io;
}

// A PNG or JPG file as RGBA rows, or nullptr with the reason in `why`. The
// size is checked before the picture is decoded.
SDL_Surface* load_picture(const PictureSource& from, std::string& why, bool (*has_room)(int64_t) = nullptr) {
    int64_t w = 0, h = 0;
    SDL_IOStream* io = open_picture(from, w, h, why);
    if (!io) return nullptr;
    if (has_room && !has_room(w * h * 4)) {
        SDL_CloseIO(io);
        why.clear();
        return nullptr;
    }
    if (SDL_SeekIO(io, 0, SDL_IO_SEEK_SET) < 0) {
        SDL_CloseIO(io);
        why = SDL_GetError();
        return nullptr;
    }
    SDL_Surface* loaded = IMG_Load_IO(io, true);
    if (!loaded) { why = SDL_GetError(); return nullptr; }
    if (loaded->format == SDL_PIXELFORMAT_RGBA32) return loaded;
    SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (!rgba) why = SDL_GetError();
    return rgba;
}

int64_t g_texture_limit = 1073741824;
bool g_no_room = false;

// Makes room for a picture of `bytes`: lets go of pictures this drawing has
// not used, the longest unused first. FALSE when that is not enough.
bool room_for_picture(int64_t bytes) {
    int64_t held = 0;
    for (const auto& entry : g_context.textures) held += entry.second.bytes;
    for (const auto& entry : g_context.environments) held += entry.second.bytes;
    for (const auto& entry : g_context.targets) held += entry.second.shown.bytes;
    while (held + bytes > g_texture_limit) {
        auto oldest = g_context.textures.end();
        for (auto it = g_context.textures.begin(); it != g_context.textures.end(); ++it)
            if (it->second.id && it->second.last_frame != g_frame &&
                (oldest == g_context.textures.end() || it->second.last_frame < oldest->second.last_frame))
                oldest = it;
        if (oldest != g_context.textures.end()) {
            held -= oldest->second.bytes;
            glDeleteTextures(1, &oldest->second.id);
            g_context.textures.erase(oldest);
            continue;
        }
        auto unused = g_context.environments.end();
        for (auto it = g_context.environments.begin(); it != g_context.environments.end(); ++it)
            if (it->second.id && it->second.last_frame != g_frame &&
                (unused == g_context.environments.end() || it->second.last_frame < unused->second.last_frame))
                unused = it;
        if (unused == g_context.environments.end()) {
            g_no_room = true;
            return false;
        }
        held -= unused->second.bytes;
        glDeleteTextures(1, &unused->second.id);
        g_context.environments.erase(unused);
    }
    return true;
}

// ── KTX2 pictures ────────────────────────────────────────────────────

// The most bytes a KTX2 file may have: all levels of the largest picture.
const int64_t kMostKtx2Bytes = kMostPixels * 4 * 2;

// Reads a KTX2 file: 0 when the file is not one (or cannot be opened, which
// the PNG reader then reports), 1 with the file and its header read, -1 with
// the reason in `why`.
int read_ktx2(const PictureSource& from, std::vector<unsigned char>& file, scene::Ktx2& k, std::string& why) {
    SDL_IOStream* io = from.open();
    if (!io) return 0;
    unsigned char head[12];
    if (SDL_ReadIO(io, head, 12) != 12 || !scene::is_ktx2(head, 12)) {
        SDL_CloseIO(io);
        return 0;
    }
    const Sint64 size = SDL_GetIOSize(io);
    if (size < 0 || size > kMostKtx2Bytes) {
        SDL_CloseIO(io);
        why = "the KTX2 file has " + std::to_string((long long)size) + " bytes, up to " + std::to_string(kMostKtx2Bytes) +
              " are read";
        return -1;
    }
    try {
        file.resize((size_t)size);
    } catch (...) {
        SDL_CloseIO(io);
        why = "not enough memory";
        return -1;
    }
    std::memcpy(file.data(), head, 12);
    const size_t rest = (size_t)size - 12;
    const bool whole = rest == 0 || SDL_ReadIO(io, file.data() + 12, rest) == rest;
    SDL_CloseIO(io);
    if (!whole) { why = "the KTX2 file cannot be read to its end"; return -1; }
    return scene::ktx2_parse(file.data(), file.size(), kMostSide, kMostPixels, k, why) ? 1 : -1;
}

bool gl_has_extension(const char* name) {
    typedef const GLubyte*(APIENTRY * GetStringiFn)(GLenum, GLuint);
    const GetStringiFn get = (GetStringiFn)SDL_GL_GetProcAddress("glGetStringi");
    if (!get) return false;
    GLint count = 0;
    glGetIntegerv(0x821D, &count);  // GL_NUM_EXTENSIONS
    for (GLint i = 0; i < count; i++) {
        const GLubyte* e = get(GL_EXTENSIONS, (GLuint)i);
        if (e && std::strcmp((const char*)e, name) == 0) return true;
    }
    return false;
}

// Puts the levels of a KTX2 picture into a new texture of `t`, upside down
// unless the file stores the bottom row first; leaves the reason in t.why_not.
void upload_ktx2(const scene::Ktx2& k, std::vector<unsigned char>& file, GpuTexture& t) {
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (k.w > limit || k.h > limit) {
        t.why_not = "the picture is " + std::to_string(k.w) + " x " + std::to_string(k.h) +
                    ", this GL context takes up to " + std::to_string(limit);
        return;
    }
    typedef void(APIENTRY * CompressedTexImage2DFn)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*);
    CompressedTexImage2DFn compressed = nullptr;
    GLenum internal = 0;
    if (k.format != scene::Ktx2::Rgba8) {
        const bool bc7 = k.format == scene::Ktx2::Bc7;
        const char* ext = bc7 ? "GL_ARB_texture_compression_bptc" : "GL_EXT_texture_compression_s3tc";
        compressed = (CompressedTexImage2DFn)SDL_GL_GetProcAddress("glCompressedTexImage2D");
        if (!compressed || !gl_has_extension(ext)) {
            t.why_not = std::string("this GL context cannot hold ") + (bc7 ? "BC7" : "BC1/BC3") + " pictures (it lacks " +
                        ext + ")";
            return;
        }
        internal = k.format == scene::Ktx2::Bc1 ? 0x83F0          // GL_COMPRESSED_RGB_S3TC_DXT1_EXT
                   : k.format == scene::Ktx2::Bc1Alpha ? 0x83F1   // GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
                   : k.format == scene::Ktx2::Bc3 ? 0x83F3        // GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
                                                  : 0x8E8C;       // GL_COMPRESSED_RGBA_BPTC_UNORM
    }
    size_t used = 0;
    for (const scene::Ktx2Level& l : k.levels) {
        if (k.bottom_first) { used++; continue; }
        if (!scene::ktx2_flip(k.format, file.data() + l.offset, l.w, l.h)) break;
        used++;
    }
    if (used == 0) {
        t.why_not = k.format == scene::Ktx2::Bc7
                        ? "a BC7 picture is read only when the file stores the bottom row first (KTXorientation \"ru\")"
                        : "a block-compressed picture needs a height that is a multiple of 4, or the bottom row first";
        return;
    }
    glGenTextures(1, &t.id);
    glBindTexture(GL_TEXTURE_2D, t.id);
    GLint alignment_before = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment_before);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    while (glGetError() != GL_NO_ERROR) {
    }
    int64_t bytes = 0;
    for (size_t i = 0; i < used; i++) {
        const scene::Ktx2Level& l = k.levels[i];
        if (compressed)
            compressed(GL_TEXTURE_2D, (GLint)i, internal, l.w, l.h, 0, (GLsizei)l.length, file.data() + l.offset);
        else
            glTexImage2D(GL_TEXTURE_2D, (GLint)i, GL_RGBA8, l.w, l.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, file.data() + l.offset);
        bytes += (int64_t)l.length;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment_before);
    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &t.id);
        t.id = 0;
        t.why_not = "the GL context refused the levels of the KTX2 picture";
        return;
    }
    glTexParameteri(GL_TEXTURE_2D, 0x813C, 0);                    // GL_TEXTURE_BASE_LEVEL
    glTexParameteri(GL_TEXTURE_2D, 0x813D, (GLint)used - 1);      // GL_TEXTURE_MAX_LEVEL
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    // The levels of the file are the mipmaps; only one level of RGBA8 that
    // asks for them gets them made.
    t.mips = !(k.make_mips && !compressed && used == 1);
    if (!t.mips) glTexParameteri(GL_TEXTURE_2D, 0x813D, 1000);
    t.bytes = bytes;
}

// Loads the file once per context. The first row of the texture is the
// bottom row of the picture, so v grows upwards.
void delete_target(GpuTarget& t) {
    for (GLuint& id : t.pictures) if (id) glDeleteTextures(1, &id);
    if (t.framebuffer) gl.DeleteFramebuffers(1, &t.framebuffer);
    if (t.depth) gl.DeleteRenderbuffers(1, &t.depth);
    t = GpuTarget();
}

// The pictures of a "texture" the engine draws, black until the first
// drawing. shown.id is 0, with the reason, when there is no room for them.
GpuTarget& gpu_target(int64_t handle) {
    const Object& o = *find(handle);
    GpuTarget& t = g_context.targets[handle];
    if (t.width == o.picture_width && t.height == o.picture_height &&
        (t.shown.id || !t.shown.no_room || t.shown.last_frame == g_frame))
        return t;
    delete_target(t);
    t.width = o.picture_width;
    t.height = o.picture_height;
    t.shown.last_frame = g_frame;
    GLint limit = 0, side = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &side);
    limit = std::min(limit, side);
    if (t.width > limit || t.height > limit) {
        t.shown.why_not = "this GL context draws pictures up to " + std::to_string(limit) + " pixels a side";
        return t;
    }
    const int64_t bytes = (int64_t)t.width * t.height * 8;
    g_no_room = false;
    if (!room_for_picture(bytes)) {
        t.shown.no_room = true;
        t.shown.why_not = "the pictures of this drawing need more than the " + std::to_string(g_texture_limit) +
                          " bytes of SCENE.LIMIT(\"texture_bytes\")";
        return t;
    }
    GLint texture_before = 0, renderbuffer_before = 0, framebuffer_before = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_before);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer_before);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer_before);
    gl.GenRenderbuffers(1, &t.depth);
    gl.BindRenderbuffer(GL_RENDERBUFFER, t.depth);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t.width, t.height);
    gl.BindRenderbuffer(GL_RENDERBUFFER, (GLuint)renderbuffer_before);
    gl.GenFramebuffers(1, &t.framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
    glGenTextures(2, t.pictures);
    bool complete = true;
    glClearColor(0, 0, 0, 1);
    for (GLuint id : t.pictures) {
        glBindTexture(GL_TEXTURE_2D, id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, id, 0);
        complete = complete && gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture_before);
    gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)framebuffer_before);
    if (!complete) {
        const int w = t.width, h = t.height;
        delete_target(t);
        t.width = w;
        t.height = h;
        t.shown.why_not = "the GL context cannot draw into a texture of " + std::to_string(w) + " x " + std::to_string(h);
        return t;
    }
    t.shown.id = t.pictures[0];
    t.shown.bytes = bytes;
    t.shown.width = t.width;
    t.shown.height = t.height;
    return t;
}

GpuTexture& gpu_texture(const Lookup& look) {
    if (look.drawn != 0) return gpu_target(look.drawn).shown;
    const PictureSource from(look.file, look.held);
    const std::string& key = from.key();
    auto found = g_context.textures.find(key);
    if (found != g_context.textures.end()) {
        if (!found->second.no_room || found->second.last_frame == g_frame) return found->second;
        g_context.textures.erase(found);
    }
    g_context.looked_at.erase(key);
    {
        std::vector<unsigned char> file;
        scene::Ktx2 k;
        std::string why;
        const int ktx2 = read_ktx2(from, file, k, why);
        if (ktx2 != 0) {
            g_no_room = false;
            const bool room = ktx2 > 0 && room_for_picture((int64_t)k.bytes);
            // The reference is taken after room_for_picture, which erases entries.
            GpuTexture& t = g_context.textures[key];
            t.last_frame = g_frame;
            if (ktx2 < 0) t.why_not = why;
            else if (!room) {
                t.no_room = g_no_room;
                t.why_not = "the pictures of this drawing need more than the " + std::to_string(g_texture_limit) +
                            " bytes of SCENE.LIMIT(\"texture_bytes\")";
            } else {
                t.width = k.w;
                t.height = k.h;
                upload_ktx2(k, file, t);
            }
            return t;
        }
    }
    // The reference is taken after room_for_picture, which erases entries.
    std::string why;
    g_no_room = false;
    SDL_Surface* rgba = load_picture(from, why, room_for_picture);
    GpuTexture& t = g_context.textures[key];
    t.last_frame = g_frame;
    if (!rgba) {
        t.no_room = g_no_room;
        t.why_not = t.no_room ? "the pictures of this drawing need more than the " + std::to_string(g_texture_limit) +
                                " bytes of SCENE.LIMIT(\"texture_bytes\")"
                              : why;
        return t;
    }
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    const int w = rgba->w, h = rgba->h;
    if (w < 1 || h < 1 || w > limit || h > limit) {
        SDL_DestroySurface(rgba);
        t.why_not = "the picture is " + std::to_string(w) + " x " + std::to_string(h) +
                    ", this GL context takes up to " + std::to_string(limit);
        return t;
    }
    std::vector<unsigned char> texels;
    try {
        texels.resize((size_t)w * (size_t)h * 4u);
    } catch (...) {
        SDL_DestroySurface(rgba);
        t.why_not = "not enough memory for " + std::to_string(w) + " x " + std::to_string(h) + " pixels";
        return t;
    }
    for (int y = 0; y < h; y++)
        std::memcpy(texels.data() + (size_t)(h - 1 - y) * (size_t)w * 4u,
                    (const unsigned char*)rgba->pixels + (size_t)y * (size_t)rgba->pitch, (size_t)w * 4u);
    SDL_DestroySurface(rgba);

    glGenTextures(1, &t.id);
    glBindTexture(GL_TEXTURE_2D, t.id);
    upload_rgba(w, h, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    t.bytes = (int64_t)w * (int64_t)h * 4;
    t.width = w;
    t.height = h;
    return t;
}

// The sampler for one way of laying a picture on; it makes the mipmaps of
// the bound texture when this is the first use that asks for them.
GLuint sampler_of(const Lookup& look, GpuTexture& t) {
    const bool mips = look.mipmaps && gl.GenerateMipmap != nullptr;
    if (mips && !t.mips) {
        gl.GenerateMipmap(GL_TEXTURE_2D);
        t.mips = true;
    }
    const int key = look.wraps * 100 + look.wrapt * 10 + (look.nearest ? 2 : 0) + (mips ? 1 : 0);
    GLuint& sampler = g_context.samplers[key];
    if (sampler) return sampler;
    static const GLint wraps[3] = {GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT};
    gl.GenSamplers(1, &sampler);
    gl.SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER,
                         look.nearest ? (mips ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST)
                                      : (mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR));
    gl.SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, look.nearest ? GL_NEAREST : GL_LINEAR);
    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, wraps[look.wraps]);
    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, wraps[look.wrapt]);
    return sampler;
}

// The sampler that reads a depth picture as depths, without the comparison.
GLuint depth_sampler() {
    GLuint& sampler = g_context.samplers[-1];
    if (sampler) return sampler;
    gl.GenSamplers(1, &sampler);
    gl.SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.SamplerParameteri(sampler, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    return sampler;
}

// ── the picture of the surroundings ──────────────────────────────────

#ifdef __EMSCRIPTEN__
const int kLargestEnvironmentSide = 128;
#else
const int kLargestEnvironmentSide = 256;
#endif
const int kSmallestEnvironmentSide = 32;
// The side of the roughest level.
const int kLastEnvironmentSide = 8;
// What a Radiance picture gives at most; a half float holds it with room to add up.
const float kMostRadiance = 16384.0f;
const double kPiEnv = 3.14159265358979323846;

// A picture as light, 3 floats for each pixel, the top row first. The rows
// that arrive are averaged into at most most_w x most_h pixels.
struct LightPicture {
    int w = 0, h = 0, from_w = 0, from_h = 0;
    std::vector<float> rgb;
    std::vector<int> column, across, down;

    bool start(int given_w, int given_h, int most_w, int most_h) {
        from_w = given_w;
        from_h = given_h;
        w = std::min(given_w, most_w);
        h = std::min(given_h, most_h);
        try {
            rgb.assign((size_t)w * (size_t)h * 3u, 0.0f);
            column.resize((size_t)from_w);
            across.assign((size_t)w, 0);
            down.assign((size_t)h, 0);
        } catch (...) {
            return false;
        }
        for (int x = 0; x < from_w; x++) {
            column[(size_t)x] = (int)((int64_t)x * w / from_w);
            across[(size_t)column[(size_t)x]]++;
        }
        for (int y = 0; y < from_h; y++) down[(size_t)((int64_t)y * h / from_h)]++;
        return true;
    }
    // texels: 3 floats for each of the from_w pixels of the row y.
    void row(int y, const float* texels) {
        float* into = rgb.data() + (size_t)((int64_t)y * h / from_h) * (size_t)w * 3u;
        for (int x = 0; x < from_w; x++) {
            float* to = into + (size_t)column[(size_t)x] * 3u;
            to[0] += texels[x * 3]; to[1] += texels[x * 3 + 1]; to[2] += texels[x * 3 + 2];
        }
    }
    void finish() {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float part = 1.0f / (float)((int64_t)across[(size_t)x] * down[(size_t)y]);
                float* at = rgb.data() + ((size_t)y * (size_t)w + (size_t)x) * 3u;
                at[0] *= part; at[1] *= part; at[2] *= part;
            }
        column.clear();
    }
    // The light at x, y, counted in pixels from the top left corner, mixed
    // from the four pixels around it. With `around` the left edge follows the right one.
    void at(double x, double y, bool around, float out[3]) const {
        x -= 0.5;
        y -= 0.5;
        const double fx = std::floor(x), fy = std::floor(y);
        const float tx = (float)(x - fx), ty = (float)(y - fy);
        int x0 = (int)fx, x1 = x0 + 1, y0 = (int)fy, y1 = y0 + 1;
        if (around) {
            x0 = ((x0 % w) + w) % w;
            x1 = ((x1 % w) + w) % w;
        } else {
            x0 = std::min(std::max(x0, 0), w - 1);
            x1 = std::min(std::max(x1, 0), w - 1);
        }
        y0 = std::min(std::max(y0, 0), h - 1);
        y1 = std::min(std::max(y1, 0), h - 1);
        const float* a = rgb.data() + ((size_t)y0 * (size_t)w + (size_t)x0) * 3u;
        const float* b = rgb.data() + ((size_t)y0 * (size_t)w + (size_t)x1) * 3u;
        const float* c = rgb.data() + ((size_t)y1 * (size_t)w + (size_t)x0) * 3u;
        const float* d = rgb.data() + ((size_t)y1 * (size_t)w + (size_t)x1) * 3u;
        for (int i = 0; i < 3; i++)
            out[i] = (a[i] * (1 - tx) + b[i] * tx) * (1 - ty) + (c[i] * (1 - tx) + d[i] * tx) * ty;
    }
};

// The bytes of a file, one after the other; `ended` once it gave fewer than asked for.
struct ByteSource {
    SDL_IOStream* io = nullptr;
    unsigned char held[16384];
    size_t have = 0, at = 0;
    bool ended = false;

    bool take(unsigned char* out, size_t count) {
        while (count > 0) {
            if (at == have) {
                if (ended) return false;
                have = SDL_ReadIO(io, held, sizeof(held));
                at = 0;
                if (have == 0) { ended = true; return false; }
            }
            const size_t part = std::min(count, have - at);
            std::memcpy(out, held + at, part);
            out += part;
            at += part;
            count -= part;
        }
        return true;
    }
};

// Text from a file as a warning shows it: what is no plain letter as ?, and not too long.
std::string shown_text(const std::string& text) {
    std::string out = text.substr(0, 40);
    for (char& c : out)
        if (c < 32 || c > 126 || c == '"') c = '?';
    return out;
}

// A line of the head of a Radiance picture, without its end. FALSE with the reason.
bool radiance_line(ByteSource& from, std::string& line, std::string& why) {
    const size_t kLongestLine = 1024;
    line.clear();
    for (;;) {
        unsigned char c = 0;
        if (!from.take(&c, 1)) { why = "the file ends inside its head"; return false; }
        if (c == '\n') break;
        if (line.size() >= kLongestLine) {
            why = "a line of its head has more than " + std::to_string(kLongestLine) + " bytes";
            return false;
        }
        line += (char)c;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return true;
}

// Reads the head of a Radiance picture up to its rows and answers its size.
bool radiance_head(ByteSource& from, int64_t& w, int64_t& h, std::string& why) {
    std::string line;
    if (!radiance_line(from, line, why)) return false;
    if (line.compare(0, 10, "#?RADIANCE") != 0 && line.compare(0, 6, "#?RGBE") != 0) {
        why = "its first line is not #?RADIANCE";
        return false;
    }
    bool format = false;
    for (int lines = 0;; lines++) {
        if (lines > 1000) { why = "its head has more than 1000 lines"; return false; }
        if (!radiance_line(from, line, why)) return false;
        if (line.empty()) break;
        if (line.compare(0, 7, "FORMAT=") != 0) continue;
        if (line.compare(7, std::string::npos, "32-bit_rle_rgbe") != 0) {
            why = "its format is \"" + shown_text(line.substr(7)) + "\", only 32-bit_rle_rgbe is read";
            return false;
        }
        format = true;
    }
    if (!format) { why = "its head names no FORMAT"; return false; }
    if (!radiance_line(from, line, why)) return false;
    // -Y h +X w, each a whole number of up to 9 digits.
    size_t at = 0;
    auto number = [&](const char* mark, int64_t& out) {
        if (line.compare(at, 3, mark) != 0) return false;
        at += 3;
        const size_t first = at;
        out = 0;
        while (at < line.size() && line[at] >= '0' && line[at] <= '9' && at - first < 10) out = out * 10 + (line[at++] - '0');
        return at > first && at - first <= 9;
    };
    if (!number("-Y ", h) || line.compare(at, 1, " ") != 0 || (at++, !number("+X ", w)) || at != line.size()) {
        why = "its rows are given as \"" + shown_text(line) + "\", only -Y h +X w is read";
        return false;
    }
    return true;
}

// Reads the rows of a Radiance picture of w x h pixels into `into`.
bool radiance_rows(ByteSource& from, int w, int h, LightPicture& into, std::string& why) {
    std::vector<unsigned char> coded;
    std::vector<float> light;
    try {
        coded.resize((size_t)w * 4u);
        light.resize((size_t)w * 3u);
    } catch (...) {
        why = "not enough memory for a row of " + std::to_string(w) + " pixels";
        return false;
    }
    float scale[256];
    scale[0] = 0.0f;
    for (int e = 1; e < 256; e++) scale[e] = (float)std::ldexp(1.0, e - 136);
    auto cut_off = [&](int y) {
        why = "the file ends inside row " + std::to_string(y) + " of " + std::to_string(h);
        return false;
    };
    for (int y = 0; y < h; y++) {
        unsigned char first[4];
        if (!from.take(first, 4)) return cut_off(y);
        const bool runs = w >= 8 && w <= 32767 && first[0] == 2 && first[1] == 2 && (first[2] & 0x80) == 0;
        if (!runs) {
            std::memcpy(coded.data(), first, 4);
            if (w > 1 && !from.take(coded.data() + 4, (size_t)(w - 1) * 4u)) return cut_off(y);
        } else {
            const int said = (first[2] << 8) | first[3];
            if (said != w) {
                why = "row " + std::to_string(y) + " says it has " + std::to_string(said) + " pixels, the picture is " +
                      std::to_string(w) + " wide";
                return false;
            }
            // The four parts of the pixels one after the other, each in runs.
            for (int part = 0; part < 4; part++) {
                int x = 0;
                while (x < w) {
                    unsigned char count = 0, value = 0;
                    if (!from.take(&count, 1)) return cut_off(y);
                    const bool same = count > 128;
                    const int length = same ? count - 128 : count;
                    if (length == 0) {
                        why = "row " + std::to_string(y) + " has a run of length 0";
                        return false;
                    }
                    if (length > w - x) {
                        why = "a run of row " + std::to_string(y) + " goes beyond the row";
                        return false;
                    }
                    if (same) {
                        if (!from.take(&value, 1)) return cut_off(y);
                        for (int i = 0; i < length; i++) coded[(size_t)(x + i) * 4u + (size_t)part] = value;
                    } else {
                        unsigned char plain[128];
                        if (!from.take(plain, (size_t)length)) return cut_off(y);
                        for (int i = 0; i < length; i++) coded[(size_t)(x + i) * 4u + (size_t)part] = plain[i];
                    }
                    x += length;
                }
            }
        }
        for (int x = 0; x < w; x++) {
            const unsigned char* c = coded.data() + (size_t)x * 4u;
            const float s = scale[c[3]];
            for (int i = 0; i < 3; i++) light[(size_t)x * 3u + (size_t)i] = std::min((float)c[i] * s, kMostRadiance);
        }
        into.row(y, light.data());
    }
    return true;
}

// The side of the cube map made from a picture whose sides are `side` pixels
// apart: a power of two.
int environment_side(int64_t side) {
    int n = kSmallestEnvironmentSide;
    while (n * 2 <= kLargestEnvironmentSide && (int64_t)n * 2 <= side) n *= 2;
    return n;
}

// The bytes of a cube map of that side with all its levels, 8 for each pixel.
int64_t environment_bytes(int side) {
    int64_t pixels = 0;
    for (int s = side; s >= kLastEnvironmentSide; s /= 2) pixels += (int64_t)s * s * 6;
    return pixels * 8;
}

// What a picture file must be to be one of the pictures of an environment.
enum class EnvShape { AllDirections, Side };

// Reads a PNG, JPG or Radiance file as light. FALSE with the reason in
// `why`, which is empty when the picture found no room. `side` is the side of
// the cube map: taken from the picture, or given (not 0) for a further side.
bool load_light(const PictureSource& from_where, EnvShape shape, int& side, int64_t& source_side, LightPicture& into,
                std::string& why) {
    SDL_IOStream* io = from_where.open();
    if (!io) { why = SDL_GetError(); return false; }
    unsigned char mark[2] = {0, 0};
    const bool radiance = SDL_ReadIO(io, mark, 2) == 2 && mark[0] == '#' && mark[1] == '?';
    auto fits = [&](int64_t w, int64_t h) {
        if (w < 1 || h < 1 || w > kMostSide || h > kMostSide || w * h > kMostPixels) {
            why = "the picture is " + std::to_string(w) + " x " + std::to_string(h) + ", a picture has up to " +
                  std::to_string(kMostSide) + " pixels on a side and " + std::to_string(kMostPixels) + " in all";
            return false;
        }
        if (shape == EnvShape::AllDirections && w != h * 2) {
            why = "the picture is " + std::to_string(w) + " x " + std::to_string(h) +
                  ", a picture of all directions is twice as wide as high";
            return false;
        }
        if (shape == EnvShape::Side && w != h) {
            why = "the picture is " + std::to_string(w) + " x " + std::to_string(h) + ", a side of a cube map is square";
            return false;
        }
        if (shape == EnvShape::Side && source_side != 0 && w != source_side) {
            why = "the picture is " + std::to_string(w) + " x " + std::to_string(h) + ", the first side is " +
                  std::to_string(source_side) + " x " + std::to_string(source_side);
            return false;
        }
        if (side == 0) {
            side = environment_side(shape == EnvShape::AllDirections ? h / 2 : h);
            if (!room_for_picture(environment_bytes(side))) { why.clear(); return false; }
        }
        source_side = h;
        const int most_w = shape == EnvShape::AllDirections ? side * 4 : side;
        const int most_h = shape == EnvShape::AllDirections ? side * 2 : side;
        if (!into.start((int)w, (int)h, most_w, most_h)) {
            why = "not enough memory for " + std::to_string(w) + " x " + std::to_string(h) + " pixels";
            return false;
        }
        return true;
    };
    if (radiance) {
        ByteSource from;
        from.io = io;
        from.held[0] = mark[0]; from.held[1] = mark[1];
        from.have = 2;
        int64_t w = 0, h = 0;
        const bool ok = radiance_head(from, w, h, why) && fits(w, h) && radiance_rows(from, (int)w, (int)h, into, why);
        SDL_CloseIO(io);
        if (ok) into.finish();
        return ok;
    }
    SDL_CloseIO(io);
    SDL_Surface* rgba = load_picture(from_where, why);
    if (!rgba) {
        if (why == "it is not a PNG or JPG picture") why = "it is not a PNG, JPG or Radiance picture";
        return false;
    }
    if (!fits(rgba->w, rgba->h)) { SDL_DestroySurface(rgba); return false; }
    std::vector<float> light((size_t)rgba->w * 3u);
    for (int y = 0; y < rgba->h; y++) {
        const unsigned char* from = (const unsigned char*)rgba->pixels + (size_t)y * (size_t)rgba->pitch;
        for (int x = 0; x < rgba->w; x++)
            for (int i = 0; i < 3; i++) light[(size_t)x * 3u + (size_t)i] = (float)from[x * 4 + i] / 255.0f;
        into.row(y, light.data());
    }
    SDL_DestroySurface(rgba);
    into.finish();
    return true;
}

// One level of a cube map: six sides of size x size pixels, 3 floats each,
// laid out as GL takes them.
struct CubeLevel {
    int size = 0;
    std::vector<float> light;
    explicit CubeLevel(int s = 0) : size(s), light((size_t)s * (size_t)s * 18u, 0.0f) {}
    float* at(int side, int x, int y) { return light.data() + (((size_t)side * (size_t)size + (size_t)y) * (size_t)size + (size_t)x) * 3u; }
    const float* at(int side, int x, int y) const {
        return light.data() + (((size_t)side * (size_t)size + (size_t)y) * (size_t)size + (size_t)x) * 3u;
    }
};

// The direction of the place s, t (0 to 1) on a side of a cube map, not of length 1.
void cube_direction(int side, double s, double t, double out[3]) {
    const double a = 2 * s - 1, b = 2 * t - 1;
    switch (side) {
        case 0: out[0] = 1;  out[1] = -b; out[2] = -a; break;
        case 1: out[0] = -1; out[1] = -b; out[2] = a;  break;
        case 2: out[0] = a;  out[1] = 1;  out[2] = b;  break;
        case 3: out[0] = a;  out[1] = -1; out[2] = -b; break;
        case 4: out[0] = a;  out[1] = -b; out[2] = 1;  break;
        default: out[0] = -a; out[1] = -b; out[2] = -1; break;
    }
}

// The light a level holds in a direction, mixed from four pixels of one side.
void cube_light(const CubeLevel& level, const double d[3], float out[3]) {
    const double ax = std::fabs(d[0]), ay = std::fabs(d[1]), az = std::fabs(d[2]);
    int side;
    double sc, tc, ma;
    if (ax >= ay && ax >= az) { side = d[0] > 0 ? 0 : 1; sc = d[0] > 0 ? -d[2] : d[2]; tc = -d[1]; ma = ax; }
    else if (ay >= az)        { side = d[1] > 0 ? 2 : 3; sc = d[0]; tc = d[1] > 0 ? d[2] : -d[2]; ma = ay; }
    else                      { side = d[2] > 0 ? 4 : 5; sc = d[2] > 0 ? d[0] : -d[0]; tc = -d[1]; ma = az; }
    const int n = level.size;
    double x = (sc / ma + 1) * 0.5 * n - 0.5, y = (tc / ma + 1) * 0.5 * n - 0.5;
    x = std::min(std::max(x, 0.0), (double)(n - 1));
    y = std::min(std::max(y, 0.0), (double)(n - 1));
    const int x0 = (int)x, y0 = (int)y, x1 = std::min(x0 + 1, n - 1), y1 = std::min(y0 + 1, n - 1);
    const float tx = (float)(x - x0), ty = (float)(y - y0);
    const float* a = level.at(side, x0, y0);
    const float* b = level.at(side, x1, y0);
    const float* c = level.at(side, x0, y1);
    const float* e = level.at(side, x1, y1);
    for (int i = 0; i < 3; i++) out[i] = (a[i] * (1 - tx) + b[i] * tx) * (1 - ty) + (c[i] * (1 - tx) + e[i] * tx) * ty;
}

// Forward, right and up of the camera that draws each of the six files.
const double kSideCameras[6][3][3] = {
    {{1, 0, 0},  {0, 0, 1},  {0, 1, 0}},
    {{-1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
    {{0, 1, 0},  {1, 0, 0},  {0, 0, 1}},
    {{0, -1, 0}, {1, 0, 0},  {0, 0, -1}},
    {{0, 0, 1},  {-1, 0, 0}, {0, 1, 0}},
    {{0, 0, -1}, {1, 0, 0},  {0, 1, 0}},
};

// The light the pictures give from a direction of length 1: one picture of
// all directions, or six sides.
void source_light(const std::vector<LightPicture>& pictures, const double d[3], float out[3]) {
    if (pictures.size() == 1) {
        const LightPicture& p = pictures[0];
        const double u = std::atan2(d[0], -d[2]) / (2 * kPiEnv) + 0.5;
        const double v = std::acos(std::min(std::max(d[1], -1.0), 1.0)) / kPiEnv;
        p.at(u * p.w, v * p.h, true, out);
        return;
    }
    const double ax = std::fabs(d[0]), ay = std::fabs(d[1]), az = std::fabs(d[2]);
    const int side = ax >= ay && ax >= az ? (d[0] > 0 ? 0 : 1) : ay >= az ? (d[1] > 0 ? 2 : 3) : (d[2] > 0 ? 4 : 5);
    const double (*cam)[3] = kSideCameras[side];
    const double ahead = d[0] * cam[0][0] + d[1] * cam[0][1] + d[2] * cam[0][2];
    const double right = (d[0] * cam[1][0] + d[1] * cam[1][1] + d[2] * cam[1][2]) / ahead;
    const double up = (d[0] * cam[2][0] + d[1] * cam[2][1] + d[2] * cam[2][2]) / ahead;
    const LightPicture& p = pictures[(size_t)side];
    p.at((right + 1) * 0.5 * p.w, (1 - up) * 0.5 * p.h, false, out);
}

// The levels of the cube map and the nine numbers of the matt light.
struct BuiltEnvironment {
    std::vector<CubeLevel> levels;
    GLfloat matt[27];
};

// Makes the cube map of `side` pixels from the pictures: level 0 as they
// are, each further level blurred as a rougher surface mirrors (GGX, the
// roughness of level k of `top` is k / top), down to kLastEnvironmentSide.
void build_environment(const std::vector<LightPicture>& pictures, int side, BuiltEnvironment& out) {
    // The pictures as a cube and its halves down to one pixel, each the mean of four.
    std::vector<CubeLevel> plain;
    plain.emplace_back(side);
    for (int s = 0; s < 6; s++)
        for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++) {
                double d[3];
                cube_direction(s, (x + 0.5) / side, (y + 0.5) / side, d);
                const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (double& c : d) c /= length;
                source_light(pictures, d, plain[0].at(s, x, y));
            }
    for (int size = side / 2; size >= 1; size /= 2) {
        const CubeLevel& from = plain.back();
        CubeLevel half(size);
        for (int s = 0; s < 6; s++)
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    for (int i = 0; i < 3; i++)
                        half.at(s, x, y)[i] = 0.25f * (from.at(s, 2 * x, 2 * y)[i] + from.at(s, 2 * x + 1, 2 * y)[i] +
                                                       from.at(s, 2 * x, 2 * y + 1)[i] + from.at(s, 2 * x + 1, 2 * y + 1)[i]);
        plain.push_back(std::move(half));
    }

    int top = 0;
    while ((side >> (top + 1)) >= kLastEnvironmentSide) top++;
    out.levels.clear();
    out.levels.push_back(plain[0]);
    struct Tap { double x, y, z; int level; };
    for (int k = 1; k <= top; k++) {
        const int size = side >> k;
        const double rough = (double)k / top, a = rough * rough, a2 = a * a;
        // The directions the surface mirrors from when it faces +z, the same
        // for every pixel: a fixed, even row of points (Hammersley), the
        // more of them the fewer pixels the level has.
        const int count = size >= 128 ? 16 : size >= 64 ? 32 : size >= 32 ? 64 : size >= 16 ? 128 : 256;
        std::vector<Tap> taps;
        for (int i = 0; i < count; i++) {
            uint32_t bits = (uint32_t)i;
            bits = (bits << 16) | (bits >> 16);
            bits = ((bits & 0x55555555u) << 1) | ((bits & 0xAAAAAAAAu) >> 1);
            bits = ((bits & 0x33333333u) << 2) | ((bits & 0xCCCCCCCCu) >> 2);
            bits = ((bits & 0x0F0F0F0Fu) << 4) | ((bits & 0xF0F0F0F0u) >> 4);
            bits = ((bits & 0x00FF00FFu) << 8) | ((bits & 0xFF00FF00u) >> 8);
            const double u1 = (i + 0.5) / count, u2 = (double)bits / 4294967296.0;
            const double cos2 = (1 - u2) / (1 + (a2 - 1) * u2);
            const double hz = std::sqrt(cos2), hr = std::sqrt(std::max(0.0, 1 - cos2));
            const double hx = hr * std::cos(2 * kPiEnv * u1), hy = hr * std::sin(2 * kPiEnv * u1);
            Tap tap;
            tap.x = 2 * hz * hx; tap.y = 2 * hz * hy; tap.z = 2 * hz * hz - 1;
            if (tap.z <= 0) continue;
            // The plain level whose pixels are as wide as the share of the
            // sphere this direction stands for.
            const double spread = a2 / (kPiEnv * (cos2 * (a2 - 1) + 1) * (cos2 * (a2 - 1) + 1));
            const double stands_for = 4.0 / (count * spread), pixel = 4 * kPiEnv / (6.0 * side * side);
            const double level = 0.5 * std::log2(stands_for / pixel) + 1;
            tap.level = (int)std::min(std::max(std::floor(level + 0.5), 0.0), (double)(plain.size() - 1));
            taps.push_back(tap);
        }
        CubeLevel made(size);
        for (int s = 0; s < 6; s++)
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++) {
                    double n[3];
                    cube_direction(s, (x + 0.5) / size, (y + 0.5) / size, n);
                    const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    for (double& c : n) c /= length;
                    double t[3], b[3];
                    if (std::fabs(n[1]) < 0.999) { t[0] = n[2]; t[1] = 0; t[2] = -n[0]; }
                    else { t[0] = 0; t[1] = -n[2]; t[2] = n[1]; }
                    const double tl = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                    for (double& c : t) c /= tl;
                    b[0] = n[1] * t[2] - n[2] * t[1]; b[1] = n[2] * t[0] - n[0] * t[2]; b[2] = n[0] * t[1] - n[1] * t[0];
                    double sum[3] = {0, 0, 0}, weight = 0;
                    for (const Tap& tap : taps) {
                        const double d[3] = {t[0] * tap.x + b[0] * tap.y + n[0] * tap.z, t[1] * tap.x + b[1] * tap.y + n[1] * tap.z,
                                             t[2] * tap.x + b[2] * tap.y + n[2] * tap.z};
                        float got[3];
                        cube_light(plain[(size_t)tap.level], d, got);
                        for (int i = 0; i < 3; i++) sum[i] += got[i] * tap.z;
                        weight += tap.z;
                    }
                    float* into = made.at(s, x, y);
                    for (int i = 0; i < 3; i++) into[i] = weight > 0 ? (float)(sum[i] / weight) : 0.0f;
                }
        out.levels.push_back(std::move(made));
    }

    // The matt light as spherical harmonics up to the second order, from a
    // plain level of at most 32 pixels a side; each pixel counts with the
    // share of the sphere it covers.
    const CubeLevel* from = &plain[0];
    for (const CubeLevel& level : plain)
        if (level.size <= 32) { from = &level; break; }
    double sums[9][3] = {{0}}, covered = 0;
    for (int s = 0; s < 6; s++)
        for (int y = 0; y < from->size; y++)
            for (int x = 0; x < from->size; x++) {
                double d[3];
                cube_direction(s, (x + 0.5) / from->size, (y + 0.5) / from->size, d);
                const double square = d[0] * d[0] + d[1] * d[1] + d[2] * d[2], length = std::sqrt(square);
                const double share = 1.0 / (square * length);
                for (double& c : d) c /= length;
                const double basis[9] = {1, d[1], d[2], d[0], d[0] * d[1], d[1] * d[2], 3 * d[2] * d[2] - 1, d[0] * d[2],
                                         d[0] * d[0] - d[1] * d[1]};
                const float* light = from->at(s, x, y);
                for (int k = 0; k < 9; k++)
                    for (int i = 0; i < 3; i++) sums[k][i] += light[i] * basis[k] * share;
                covered += share;
            }
    // The square of each basis constant, times what the cosine of a matt
    // surface leaves of its order (1, 2/3, 1/4), times the whole sphere.
    static const double kOrder[9] = {0.282095 * 0.282095, 0.488603 * 0.488603 * 2 / 3, 0.488603 * 0.488603 * 2 / 3,
                                     0.488603 * 0.488603 * 2 / 3, 1.092548 * 1.092548 / 4, 1.092548 * 1.092548 / 4,
                                     0.315392 * 0.315392 / 4, 1.092548 * 1.092548 / 4, 0.546274 * 0.546274 / 4};
    for (int k = 0; k < 9; k++)
        for (int i = 0; i < 3; i++)
            out.matt[k * 3 + i] = covered > 0 ? (GLfloat)(sums[k][i] * kOrder[k] * 4 * kPiEnv / covered) : 0.0f;
}

// The name an environment is kept and told by.
std::string environment_name(const Surroundings& from) {
    if (from.files.empty()) return PictureSource(from.file, from.held).name();
    std::string name;
    for (const std::string& file : from.files) name += (name.empty() ? "" : ", ") + file;
    return name;
}

// Makes the cube map of an environment once per context. One that cannot be
// made keeps the reason; one that found no room is tried again in a later drawing.
GpuEnvironment& gpu_environment(const Surroundings& from) {
    std::string key = from.files.empty() ? "1" : "6";
    for (const std::string& file : from.files) key += "\n" + file;
    if (from.files.empty()) key += "\n" + PictureSource(from.file, from.held).key();
    auto found = g_context.environments.find(key);
    if (found != g_context.environments.end()) {
        if (!found->second.no_room || found->second.last_frame == g_frame) return found->second;
        g_context.environments.erase(found);
    }
    std::vector<LightPicture> pictures(from.files.empty() ? 1 : 6);
    std::string why;
    int side = 0;
    int64_t source_side = 0;
    bool ok = true;
    g_no_room = false;
    for (size_t i = 0; i < pictures.size() && ok; i++) {
        const std::string& path = from.files.empty() ? from.file : from.files[i];
        ok = load_light(PictureSource(path, from.files.empty() ? from.held : nullptr),
                        from.files.empty() ? EnvShape::AllDirections : EnvShape::Side, side, source_side, pictures[i], why);
        if (!ok && !from.files.empty() && !why.empty()) why = path + ": " + why;
    }
    BuiltEnvironment built;
    if (ok) {
        try {
            build_environment(pictures, side, built);
        } catch (const std::bad_alloc&) {
            ok = false;
            why = "not enough memory for a cube map of " + std::to_string(side) + " pixels a side";
        }
    }
    // The reference is taken after room_for_picture, which erases entries.
    GpuEnvironment& e = g_context.environments[key];
    e.last_frame = g_frame;
    if (!ok) {
        e.no_room = g_no_room;
        e.why_not = e.no_room ? "the pictures of this drawing need more than the " + std::to_string(g_texture_limit) +
                                " bytes of SCENE.LIMIT(\"texture_bytes\")"
                              : why;
        return e;
    }
    GLint unit_before = GL_TEXTURE0, bound_before = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_before);
    gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kEnvUnit));
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &bound_before);
    glGenTextures(1, &e.id);
    glBindTexture(GL_TEXTURE_CUBE_MAP, e.id);
    std::vector<float> texels;
    for (size_t k = 0; k < built.levels.size(); k++) {
        const CubeLevel& level = built.levels[k];
        const size_t pixels = (size_t)level.size * (size_t)level.size;
        texels.resize(pixels * 4u);
        for (int s = 0; s < 6; s++) {
            const float* light = level.at(s, 0, 0);
            for (size_t p = 0; p < pixels; p++) {
                for (int i = 0; i < 3; i++) texels[p * 4u + (size_t)i] = std::min(std::max(light[p * 3u + (size_t)i], 0.0f), kMostRadiance);
                texels[p * 4u + 3u] = 1.0f;
            }
            glTexImage2D((GLenum)(GL_TEXTURE_CUBE_MAP_POSITIVE_X + s), (GLint)k, GL_RGBA16F, level.size, level.size, 0, GL_RGBA,
                         GL_FLOAT, texels.data());
        }
    }
    e.top = (int)built.levels.size() - 1;
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, e.top);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, e.top > 0 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_CUBE_MAP, (GLuint)bound_before);
    gl.ActiveTexture((GLenum)unit_before);
    std::memcpy(e.matt, built.matt, sizeof(e.matt));
    e.bytes = environment_bytes(side);
    return e;
}

// Keeps the textures of this drawing and, past 64 files, lets go of the rest.
void close_textures() {
    const size_t kKept = 64;
    g_stats.texture_bytes = 0;
    for (auto it = g_context.textures.begin(); it != g_context.textures.end();) {
        if (g_context.textures.size() > kKept && it->second.last_frame != g_frame) {
            if (it->second.id) glDeleteTextures(1, &it->second.id);
            it = g_context.textures.erase(it);
            continue;
        }
        g_stats.texture_bytes += it->second.bytes;
        ++it;
    }
    for (const auto& entry : g_context.targets) g_stats.texture_bytes += entry.second.shown.bytes;
    const size_t kKeptEnvironments = 4;
    for (auto it = g_context.environments.begin(); it != g_context.environments.end();) {
        if (g_context.environments.size() > kKeptEnvironments && it->second.last_frame != g_frame) {
            if (it->second.id) glDeleteTextures(1, &it->second.id);
            it = g_context.environments.erase(it);
            continue;
        }
        g_stats.texture_bytes += it->second.bytes;
        ++it;
    }
    const size_t kKeptAtlases = 16;
    for (auto it = g_context.atlases.begin(); it != g_context.atlases.end();) {
        if (g_context.atlases.size() > kKeptAtlases && it->second.last_frame != g_frame) {
            if (it->second.texture) glDeleteTextures(1, &it->second.texture);
            it = g_context.atlases.erase(it);
            continue;
        }
        g_stats.texture_bytes += (int64_t)it->second.width * it->second.height;
        ++it;
    }
    // A failed font counts only in the drawing that tried it.
    for (auto it = g_context.font_failures.begin(); it != g_context.font_failures.end();)
        it = it->second.frame != g_frame ? g_context.font_failures.erase(it) : std::next(it);
}

// One drawing, from the first clear to the last mesh: it resets the stats,
// times the drawing and closes the books when it goes.
// Lets go of the lit programs the drawing did not use, once there are many.
void close_programs() {
    const size_t kKept = 64;
    for (auto it = g_context.lit.begin(); it != g_context.lit.end();) {
        if (g_context.lit.size() > kKept && it->second.last_frame != g_frame) {
            if (it->second.id) gl.DeleteProgram(it->second.id);
            it = g_context.lit.erase(it);
            continue;
        }
        ++it;
    }
}

// Tells which share of the time since it was made this thread has worked.
// The rest it waited: for the graphics card, or for the screen where the
// driver holds a call back until the picture before is shown. 1 where the
// system does not tell the two apart.
struct WorkClock {
#if defined(_WIN32) && (defined(_M_X64) || defined(_M_IX86))
    // Both counts are in cycles of the processor's time stamp counter.
    ULONG64 worked = 0;
    unsigned __int64 stamp = 0;
    bool known = false;
    WorkClock() {
        known = QueryThreadCycleTime(GetCurrentThread(), &worked) != 0;
        stamp = __rdtsc();
    }
    double share() const {
        ULONG64 now = 0;
        if (!known || !QueryThreadCycleTime(GetCurrentThread(), &now)) return 1.0;
        const unsigned __int64 passed = __rdtsc() - stamp;
        if (passed == 0 || now < worked) return 1.0;
        return std::min(1.0, (double)(now - worked) / (double)passed);
    }
#elif defined(CLOCK_THREAD_CPUTIME_ID) && !defined(__EMSCRIPTEN__)
    timespec worked = {0, 0}, stamp = {0, 0};
    bool known = false;
    WorkClock() {
        known = clock_gettime(CLOCK_THREAD_CPUTIME_ID, &worked) == 0 && clock_gettime(CLOCK_MONOTONIC, &stamp) == 0;
    }
    double share() const {
        timespec now, wall;
        if (!known || clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now) != 0 || clock_gettime(CLOCK_MONOTONIC, &wall) != 0)
            return 1.0;
        const double did = (double)(now.tv_sec - worked.tv_sec) + (double)(now.tv_nsec - worked.tv_nsec) / 1e9;
        const double passed = (double)(wall.tv_sec - stamp.tv_sec) + (double)(wall.tv_nsec - stamp.tv_nsec) / 1e9;
        if (!(passed > 0) || did < 0) return 1.0;
        return std::min(1.0, did / passed);
    }
#else
    double share() const { return 1.0; }
#endif
};

struct Drawing {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    WorkClock work;
    bool timed = false;

    explicit Drawing(const char* fn) {
        g_drawing_fn = fn;
        g_stats = Stats();
        g_frame++;
        int64_t first = 0;
        if (const size_t left = animations_left_out(first))
            warn("more than " + std::to_string(kMostPlayedTracks) + " tracks play at once, " + std::to_string(left) +
                 " animations do not play, the first of them on " + label_of(first));
#ifndef __EMSCRIPTEN__
        if (gl.GenQueries && gl.BeginQuery && gl.EndQuery && gl.GetQueryObjectui64v) {
            if (!g_context.timer) gl.GenQueries(1, &g_context.timer);
            if (g_context.timer) {
                gl.BeginQuery(GL_TIME_ELAPSED, g_context.timer);
                timed = true;
            }
        }
#endif
        g_context.timer_waits = false;
    }
    ~Drawing() {
        if (timed) {
            gl.EndQuery(GL_TIME_ELAPSED);
            g_context.timer_waits = true;
        }
        close_textures();
        close_programs();
        g_stats.cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() * work.share();
    }
    Drawing(const Drawing&) = delete;
    Drawing& operator=(const Drawing&) = delete;
};

double current_aspect() {
    int w = 0, h = 0;
    if (!gl_drawing_size(w, h)) return 0;
    return (double)w / (double)h;
}

// The window's size in the coordinates its mouse events carry.
bool current_size(double& width, double& height) {
    int w = 0, h = 0;
    if (!gl_mouse_size(w, h)) return false;
    width = w;
    height = h;
    return true;
}

// ── lit materials ────────────────────────────────────────────────────

const int kMostDirectional = 8, kMostPoint = 8, kMostSpot = 8, kMostHemisphere = 4;

// The lights of one drawing, in the world, colours times intensity.
struct Lights {
    GLfloat ambient[3] = {0, 0, 0};
    std::vector<GLfloat> hemi_sky, hemi_ground;
    std::vector<GLfloat> dir_to_light, dir_color;
    std::vector<GLfloat> point_place, point_color, point_range;                        // range: distance, decay, mindistance
    std::vector<GLfloat> spot_place, spot_along, spot_color, spot_range, spot_cone;    // cone: cos outer, cos inner
    std::vector<GLfloat> dir_shadow, spot_shadow, point_shadow;  // the depth picture of each light, -1 for none
    uint64_t serial = 0;
};

// What a casting light asked for in this drawing.
struct ShadowAsk {
    double eye[3], to_light[3];
    bool spot = false;
    bool around = false;  // a point light: six faces
    int cascades = 1;     // above 1: boxes that follow the camera
    double split = 0.5;
    double angle = 60, far_plane = 50, box = 10, bias = 0.002, soft = 1;
    // The size of the light: half its "lightsize" for a spot or point light,
    // tan of half its "lightangle" for a directional one; 0 for none.
    double light = 0;
    int size = 1024;
};

const int kMostCascades = 4;
// The most pixels a side of the depth picture of one light, faces or cascades included.
const int kMostShadowPicture = 4096;

// The depth pictures of one drawing: world to the light's view, and bias,
// the soft edge in parts of the picture, and a spare. For a point light the
// matrix holds the numbers of its faces instead, for a light with cascades
// the turn from the world into the light's space, with the boxes in
// cascade_box and cascade_how as the lit programs take them.
struct Shadows {
    int count = 0;
    GLfloat matrix[kMostShadows * 16];
    GLfloat params[kMostShadows * 3];
    GLfloat cascade_box[kMostShadows * kMostCascades * 8];
    GLfloat cascade_how[kMostShadows * 4];
    GLfloat cascade_view[4];
    // For each picture three rows: the size of the light, the most pixels it
    // widens the edge by, the soft edge in pixels, the pixels one unit of the
    // world spans (at distance 1 for a cone); the four numbers that turn a
    // depth into a distance from the light; the place of the light or the
    // direction towards it, and one pixel as a part of the side of the
    // picture, face or cascade.
    GLfloat light[kMostShadows * 12];
    // Whether see-through casters drew into colour pictures beside the depths.
    bool tinted = false;
    uint64_t frame = 0;
    int64_t top = 0;
    double seen[32];  // the camera the cascades were fitted to: view, projection
};

std::vector<ShadowAsk> g_asks;
Shadows g_shadows;
bool g_shadows_wanted = true;
// Whether a point light, a light with cascades or a light with a size is among g_asks.
bool g_asks_around = false, g_asks_cascades = false, g_asks_sized = false;
// The camera of the drawing: view, projection.
double g_seen[32];

Lights g_lights;
uint64_t g_light_serial = 0;
// The camera's place in the world and 1, or the direction towards an
// orthographic camera and 0.
GLfloat g_camera[4] = {0, 0, 0, 1};
GLuint g_program_in_use = 0;
GLfloat g_most = 1.0f;
// The opacity below which a see-through surface is left out; 0 draws all of it.
GLfloat g_cut = 0.0f;
// The lens asks for the depths of see-through meshes.
bool g_glassy_depths = false;
// SCENE.PRELOAD draws what is hidden and what lies outside the picture as
// well; with g_preload_lights the hidden lights shine too.
bool g_preload = false, g_preload_lights = false;
// A label of this drawing still waits for letters.
bool g_labels_wait = false;

void use_program(GLuint program) {
    if (program == g_program_in_use) return;
    gl.UseProgram(program);
    g_program_in_use = program;
}

// The environment of the scene that is being drawn: its cube map, 0 for
// none, and what a program gets of it: `how` is what its light is multiplied
// with, the cosine and the sine of its turn, and its roughest level.
struct EnvironmentUse {
    GLuint map = 0;
    GLfloat how[4] = {1, 1, 0, 0};
    GLfloat matt[27];
};
EnvironmentUse g_env;

// Takes the environment of a scene for this drawing and binds its cube map.
// A scene without one, or with one that cannot be made, is drawn without.
void use_environment(int64_t handle, const Object& scene) {
    g_env = EnvironmentUse();
    const Surroundings from = surroundings_of(scene);
    if (from.file.empty() && !from.held && from.files.empty()) return;
    GpuEnvironment& e = gpu_environment(from);
    e.last_frame = g_frame;
    if (!e.id) {
        warn(label_of(handle) + ": cannot use the environment " + environment_name(from) + " (" + e.why_not +
             "), drawn without it");
        return;
    }
    const double turn = scene.environmentrotation * 3.14159265358979323846 / 180.0;
    g_env.map = e.id;
    g_env.how[0] = (GLfloat)scene.environmentintensity;
    g_env.how[1] = (GLfloat)std::cos(turn);
    g_env.how[2] = (GLfloat)std::sin(turn);
    g_env.how[3] = (GLfloat)e.top;
    std::memcpy(g_env.matt, e.matt, sizeof(g_env.matt));
    GLint unit_before = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_before);
    gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kEnvUnit));
    glBindTexture(GL_TEXTURE_CUBE_MAP, e.id);
    gl.BindSampler((GLuint)kEnvUnit, 0);
    gl.ActiveTexture((GLenum)unit_before);
#ifndef __EMSCRIPTEN__
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
#endif
}

// One triangle over the whole picture. uInverse takes a place on the screen
// back to a direction in the world; uEnv is `how` with the most a colour may
// be in place of the roughest level.
const char* kBackdropVertexShader =
    "out vec2 vAt;\n"
    "void main() {\n"
    "    vAt = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
    "    gl_Position = vec4(vAt, 1.0, 1.0);\n"
    "}\n";

const char* kBackdropFragmentShader =
    "#ifdef GL_ES\n"
    "precision highp samplerCube;\n"
    "#endif\n"
    "in vec2 vAt;\n"
    "uniform mat4 uInverse;\n"
    "uniform vec4 uEnv;\n"
    "uniform samplerCube uEnvMap;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    vec4 front = uInverse * vec4(vAt, -1.0, 1.0);\n"
    "    vec4 back = uInverse * vec4(vAt, 1.0, 1.0);\n"
    "    vec3 d = normalize(back.xyz / back.w - front.xyz / front.w);\n"
    "    vec3 turned = vec3(uEnv.y * d.x - uEnv.z * d.z, d.y, uEnv.z * d.x + uEnv.y * d.z);\n"
    "    fragColor = vec4(min(textureLod(uEnvMap, turned, 0.0).rgb * uEnv.x, vec3(uEnv.w)), 1.0);\n"
    "}\n";

// Draws the environment of a scene whose "background" names it behind
// everything; the cleared colour stays where there is none to show.
void draw_backdrop(int64_t handle, const Object& scene, View mode, const double view[16], const double projection[16]) {
    if (!scene.background_environment || mode == View::Overdraw) return;
    use_environment(handle, scene);
    if (!g_env.map) return;
    // The camera's view without its place, so the picture is infinitely far away.
    double turned[16], both[16], inverse[16];
    std::memcpy(turned, view, sizeof(turned));
    turned[12] = turned[13] = turned[14] = 0;
    mat4_multiply(both, projection, turned);
    if (!mat4_invert(inverse, both)) return;
    GLfloat inverse_f[16];
    for (int i = 0; i < 16; i++) {
        if (!std::isfinite(inverse[i])) return;
        inverse_f[i] = (GLfloat)inverse[i];
    }
    BackdropProgram& p = g_context.backdrop;
    if (!p.id) {
        p.id = link_program(kBackdropVertexShader, kBackdropFragmentShader, g_drawing_fn);
        p.u_inverse = gl.GetUniformLocation(p.id, "uInverse");
        p.u_env = gl.GetUniformLocation(p.id, "uEnv");
        p.u_env_map = gl.GetUniformLocation(p.id, "uEnvMap");
        gl.GenVertexArrays(1, &p.vao);
    }
    const GLboolean depth_test = glIsEnabled(GL_DEPTH_TEST), cull_face = glIsEnabled(GL_CULL_FACE), blend = glIsEnabled(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    gl.UseProgram(p.id);
    g_program_in_use = p.id;
    gl.UniformMatrix4fv(p.u_inverse, 1, GL_FALSE, inverse_f);
    gl.Uniform4f(p.u_env, g_env.how[0], g_env.how[1], g_env.how[2], g_most);
    gl.Uniform1i(p.u_env_map, kEnvUnit);
    gl.BindVertexArray(p.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    gl.BindVertexArray(0);
    gl.UseProgram(0);
    g_program_in_use = 0;
    glDepthMask(GL_TRUE);
    if (depth_test) glEnable(GL_DEPTH_TEST);
    if (cull_face) glEnable(GL_CULL_FACE);
    if (blend) glEnable(GL_BLEND);
}

const char* kLitVertexShader =
    "layout(location = 0) in vec3 aPosition;\n"
    "layout(location = 1) in vec3 aNormal;\n"
    "layout(location = 2) in vec2 aUv;\n"
    "uniform mat4 uMvp;\n"
    "uniform mat4 uWorld;\n"
    "uniform mat3 uWorldNormalMatrix;\n"
    "out vec3 vWorldNormal;\n"
    "uniform vec4 uDepthRow;\n"
    "out float vDepth;\n"
    "out vec3 vWorldPlace;\n"
    "out vec2 vUv;\n"
    "layout(location = 3) in vec4 aRow0;\n"
    "layout(location = 4) in vec4 aRow1;\n"
    "layout(location = 5) in vec4 aRow2;\n"
    "layout(location = 6) in vec3 aTint;\n"
    "layout(location = 7) in vec3 aColor;\n"
    "uniform vec4 uInstanced;\n"
    "out vec3 vTint;\n"
    "#ifdef HAS_SURFACE\n"
    "out vec3 vLocalPlace;\n"
    "#endif\n"
    "#ifdef TRIPLANAR\n"
    "out vec3 vRestPlace;\n"
    "out vec3 vRestNormal;\n"
    "#endif\n"
    // The glow of the material, times the glow of the instance when uInstanced.w is 1.
    "layout(location = 10) in vec3 aGlow;\n"
    "uniform vec3 uEmissive;\n"
    "flat out vec3 vGlow;\n"
    SCENE_MORPH_GLSL
    "void main() {\n"
    "    vec3 basePlace = aPosition;\n"
    "    vec3 baseNormal = aNormal;\n"
    // morph mix
    "    sceneMorph(basePlace, baseNormal);\n"
    "    sceneSkin(basePlace, baseNormal);\n"
    "    vec3 place = basePlace;\n"
    "    vec3 normal = baseNormal;\n"
    "    // object-space position final\n"
    "#ifdef HAS_SURFACE\n"
    "    vLocalPlace = aPosition;\n"
    "#endif\n"
    "#ifdef TRIPLANAR\n"
    "    vRestPlace = aPosition;\n"
    "    vRestNormal = aNormal;\n"
    "#endif\n"
    "    vTint = vec3(1.0);\n"
    "    vGlow = uEmissive;\n"
    "    if (uInstanced.x > 0.5) {\n"
    "        vec4 p = vec4(basePlace, 1.0);\n"
    "        place = vec3(dot(aRow0, p), dot(aRow1, p), dot(aRow2, p));\n"
    "        normal = vec3(dot(cross(aRow1.xyz, aRow2.xyz), baseNormal), dot(cross(aRow2.xyz, aRow0.xyz), baseNormal),\n"
    "                      dot(cross(aRow0.xyz, aRow1.xyz), baseNormal));\n"
    "        if (uInstanced.y > 0.5) vTint = aTint;\n"
    "        if (uInstanced.w > 0.5) vGlow *= aGlow;\n"
    "    }\n"
    "    if (uInstanced.z > 0.5) vTint *= aColor;\n"
    "    vWorldNormal = uWorldNormalMatrix * normal;\n"
    "    vWorldPlace = (uWorld * vec4(place, 1.0)).xyz;\n"
    "    vDepth = dot(uDepthRow, vec4(place, 1.0));\n"
    "    vUv = aUv;\n"
    "    gl_Position = uMvp * vec4(place, 1.0);\n"
    "}\n";

// MATERIAL 4: light in tones. uToon: the number of tones, the softness of
// their borders, the strength of the rim, the strength of the highlight.
// uToonSpot: the colour of the highlight and the cosine it starts at.
// uToonUp: the y axis of the mesh in the world, and 1 for a highlight that is
// a band around it. A light counts with its tone for the colour in light and
// with the rest for the colour in shade. FLIPS 1 turns the normal of a face
// that is seen from behind.
// MATERIAL 1: matt. 2: matt with a Blinn-Phong highlight. 3: metal and
// roughness (GGX). uParams: shininess, metalness, roughness. The light
// colours stand for what a matt white surface shows when it faces the light,
// so the mirrored part carries the factor pi that the matt part leaves out.
const char* kLitFragmentShader =
    "in vec3 vWorldNormal;\n"
    "in vec3 vWorldPlace;\n"
    "in vec2 vUv;\n"
    "in vec3 vTint;\n"
    "flat in vec3 vGlow;\n"
    "uniform float uBlend;\n"
    "uniform vec3 uColor;\n"
    "uniform float uMost;\n"
    "uniform vec3 uSpecular;\n"
    "uniform vec3 uParams;\n"
    "uniform vec4 uCamera;\n"
    "uniform vec3 uAmbient;\n"
    "uniform vec4 uMapUv;\n"
    "uniform vec4 uAlpha;\n"
    "uniform vec4 uFog;\n"
    "uniform vec3 uFogColor;\n"
    "in float vDepth;\n"
    "#if HAS_EMISSIVE_MAP\n"
    "uniform sampler2D uEmissiveMap;\n"
    "uniform vec4 uEmissiveUv;\n"
    "#endif\n"
    "#if HAS_NORMAL_MAP\n"
    "uniform sampler2D uNormalMap;\n"
    "uniform vec4 uNormalUv;\n"
    "uniform vec4 uNormalScale;\n"
    "#endif\n"
    "#if HAS_ROUGH_MAP\n"
    "uniform sampler2D uRoughMap;\n"
    "uniform vec4 uRoughUv;\n"
    "#endif\n"
    "#if HAS_METAL_MAP\n"
    "uniform sampler2D uMetalMap;\n"
    "uniform vec4 uMetalUv;\n"
    "#endif\n"
    "#if HAS_MAP\n"
    "uniform sampler2D uMap;\n"
    "#endif\n"
    "#if N_HEMI > 0\n"
    "uniform vec3 uHemiSky[N_HEMI];\n"
    "uniform vec3 uHemiGround[N_HEMI];\n"
    "#endif\n"
    "#if N_DIR > 0\n"
    "uniform vec3 uDirToLight[N_DIR];\n"
    "uniform vec3 uDirColor[N_DIR];\n"
    "#endif\n"
    "#if N_POINT > 0\n"
    "uniform vec3 uPointPlace[N_POINT];\n"
    "uniform vec3 uPointColor[N_POINT];\n"
    "uniform vec3 uPointRange[N_POINT];\n"
    "#endif\n"
    "#if N_SPOT > 0\n"
    "uniform vec3 uSpotPlace[N_SPOT];\n"
    "uniform vec3 uSpotAlong[N_SPOT];\n"
    "uniform vec3 uSpotColor[N_SPOT];\n"
    "uniform vec3 uSpotRange[N_SPOT];\n"
    "uniform vec2 uSpotCone[N_SPOT];\n"
    "#endif\n"
    "#if N_SHADOW > 0\n"
    "#ifdef GL_ES\n"
    "precision highp sampler2DShadow;\n"
    "#endif\n"
    "uniform sampler2DShadow uShadowMap0;\n"
    "#if N_SHADOW > 1\n"
    "uniform sampler2DShadow uShadowMap1;\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "uniform sampler2DShadow uShadowMap2;\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "uniform sampler2DShadow uShadowMap3;\n"
    "#endif\n"
    "uniform mat4 uShadowMatrix[N_SHADOW];\n"
    "uniform vec3 uShadowParams[N_SHADOW];\n"
    "uniform float uReceive;\n"
    "#if N_DIR > 0\n"
    "uniform float uDirShadow[N_DIR];\n"
    "#endif\n"
    "#if N_SPOT > 0\n"
    "uniform float uSpotShadow[N_SPOT];\n"
    "#endif\n"
    "#if HAS_CUBE\n"
    "uniform float uPointShadow[N_POINT];\n"
    "#endif\n"
    // uCascadeBox: for each depth picture four cascades of two entries, the
    // scale from the light's space into the box with the distance from the
    // camera at which the cascade ends, and the move with the bias as a depth.
    // uCascadeHow: the number of cascades (0 for a light without), the camera's
    // near distance, a spare, one pixel as a part of a cascade.
    // uCascadeView: the row that gives the distance from the camera.
    "#if HAS_CASCADES\n"
    "uniform vec4 uCascadeBox[N_SHADOW * 8];\n"
    "uniform vec4 uCascadeHow[N_SHADOW];\n"
    "uniform vec4 uCascadeView;\n"
    "#endif\n"
    // uShadowLight: for each depth picture three rows. The size of the light
    // (half its width, or tan of half its angle), the most pixels it widens
    // the edge by, the soft edge in pixels, the pixels one unit of the world
    // spans (for a cone at distance 1). The numbers that turn a depth d into a
    // distance from the light, (x d + y) / (z d + w); z is above 0 for a cone.
    // The place of the light, or the direction towards it, and one pixel as a
    // part of the side of the picture, face or cascade.
    // uShadowDepth: the depth pictures read as depths.
    "#ifdef HAS_SIZE\n"
    "uniform vec4 uShadowLight[N_SHADOW * 3];\n"
    "uniform highp sampler2D uShadowDepth0;\n"
    "#if N_SHADOW > 1\n"
    "uniform highp sampler2D uShadowDepth1;\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "uniform highp sampler2D uShadowDepth2;\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "uniform highp sampler2D uShadowDepth3;\n"
    "#endif\n"
    "#endif\n"
    // uShadowTint: for each depth picture the light its see-through casters
    // let through, as a colour, and 1 minus the depth of the nearest of them.
    // gTintAt: where the last place asked about lies in such a picture, its
    // depth with the bias, and the number of the picture, -1 for none.
    "#ifdef HAS_TINT\n"
    "uniform highp sampler2D uShadowTint0;\n"
    "#if N_SHADOW > 1\n"
    "uniform highp sampler2D uShadowTint1;\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "uniform highp sampler2D uShadowTint2;\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "uniform highp sampler2D uShadowTint3;\n"
    "#endif\n"
    "vec4 gTintAt;\n"
    "#endif\n"
    "#endif\n"
    "out vec4 fragColor;\n"
    "#if N_SHADOW > 0\n"
    "float shadowTap(int which, vec3 at) {\n"
    "#if N_SHADOW > 1\n"
    "    if (which == 1) return texture(uShadowMap1, at);\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "    if (which == 2) return texture(uShadowMap2, at);\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "    if (which == 3) return texture(uShadowMap3, at);\n"
    "#endif\n"
    "    return texture(uShadowMap0, at);\n"
    "}\n"
    "#ifdef HAS_SIZE\n"
    // The face of the surface the place lies on, for the slant towards a light.
    "vec3 gFlat;\n"
    "float depthTap(int which, vec2 at) {\n"
    "#if N_SHADOW > 1\n"
    "    if (which == 1) return textureLod(uShadowDepth1, at, 0.0).r;\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "    if (which == 2) return textureLod(uShadowDepth2, at, 0.0).r;\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "    if (which == 3) return textureLod(uShadowDepth3, at, 0.0).r;\n"
    "#endif\n"
    "    return textureLod(uShadowDepth0, at, 0.0).r;\n"
    "}\n"
    // What a light with a size lets through at a place. at: the place in the
    // picture and its depth with the bias; pixel: one pixel of the picture;
    // low, high: the part of the picture that may be read; span: the pixels one
    // unit of the world spans at the place; depths: the numbers that turn a
    // depth into a distance from the light; toLight: the direction to the light.
    // The casters around the place are searched for at 16 points of a disc,
    // their mean distance gives the width of the edge, which is read at 32
    // points of a disc; both discs are turned by an angle from the pixel.
    "float sizedShadow(int i, vec3 at, vec2 pixel, vec2 low, vec2 high, float span, vec4 depths, vec3 toLight) {\n"
    "    vec4 how = uShadowLight[i * 3];\n"
    "    bool cone = depths.z > 0.5;\n"
    "    float here = (depths.x * at.z + depths.y) / (depths.z * at.z + depths.w);\n"
    "    float lean = abs(dot(gFlat, toLight));\n"
    "    float slant = min(sqrt(max(1.0 - lean * lean, 0.0)) / max(lean, 0.1), 10.0) / span;\n"
    "    float turn = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "    float search = clamp(cone ? how.x * 3.0 * span : how.y, 1.0, max(how.y, 1.0));\n"
    "    float found = 0.0;\n"
    "    float sum = 0.0;\n"
    "    for (int k = 0; k < 16; k++) {\n"
    "        float a = float(k) * 2.3999632 + turn;\n"
    "        vec2 o = vec2(cos(a), sin(a)) * (sqrt((float(k) + 0.5) / 16.0) * search);\n"
    "        float d = depthTap(i, clamp(at.xy + o * pixel, low, high));\n"
    "        float far = (depths.x * d + depths.y) / (depths.z * d + depths.w);\n"
    "        if (far < here - slant * length(o)) {\n"
    "            found += 1.0;\n"
    "            sum += far;\n"
    "        }\n"
    "    }\n"
    "    if (found < 0.5) return 1.0;\n"
    "    float caster = sum / found;\n"
    "    float wide = how.x * (here - caster) * span;\n"
    "    if (cone) wide /= max(caster, 1e-6);\n"
    "    float radius = how.z + clamp(wide, 0.0, how.y);\n"
    "    if (radius < 0.5) return shadowTap(i, at);\n"
    "    float rate = depths.z * at.z + depths.w;\n"
    "    rate = rate * rate / (depths.x * depths.w - depths.y * depths.z);\n"
    "    float lit = 0.0;\n"
    "    for (int k = 0; k < 32; k++) {\n"
    "        float a = float(k) * 2.3999632 + turn;\n"
    "        vec2 o = vec2(cos(a), sin(a)) * (sqrt((float(k) + 0.5) / 32.0) * radius);\n"
    "        lit += shadowTap(i, vec3(clamp(at.xy + o * pixel, low, high), at.z - slant * length(o) * rate));\n"
    "    }\n"
    "    return lit / 32.0;\n"
    "}\n"
    "#endif\n"
    "#if HAS_CASCADES\n"
    // What cascade c of picture i lets through at a place given in the light's space.
    "float cascadeTap(int i, int c, vec3 lit) {\n"
    "    vec4 scale = uCascadeBox[i * 8 + c * 2];\n"
    "    vec4 move = uCascadeBox[i * 8 + c * 2 + 1];\n"
    "    vec3 at = (lit * scale.xyz + move.xyz) * 0.5 + 0.5;\n"
    "    if (at.x < 0.0 || at.x > 1.0 || at.y < 0.0 || at.y > 1.0 || at.z < 0.0 || at.z > 1.0) return 1.0;\n"
    "    at.z -= move.w;\n"
    "    vec2 grid = vec2(2.0, uCascadeHow[i].x > 2.5 ? 2.0 : 1.0);\n"
    "    vec2 tile = vec2(mod(float(c), 2.0), floor(float(c) * 0.5));\n"
    "    vec2 low = vec2(0.5 * uCascadeHow[i].w);\n"
    "    vec2 high = vec2(1.0 - 0.5 * uCascadeHow[i].w);\n"
    "#ifdef HAS_TINT\n"
    "    gTintAt = vec4((tile + clamp(at.xy, low, high)) / grid, at.z, float(i));\n"
    "#endif\n"
    "#ifdef HAS_SIZE\n"
    "    if (uShadowLight[i * 3].x > 0.0) {\n"
    "        vec4 sun = uShadowLight[i * 3 + 2];\n"
    "        return sizedShadow(i, vec3((tile + at.xy) / grid, at.z), sun.w / grid, (tile + low) / grid, (tile + high) / grid,\n"
    "                           0.5 * scale.x / sun.w, vec4(2.0 / abs(scale.z), 0.0, 0.0, 1.0), sun.xyz);\n"
    "    }\n"
    "#endif\n"
    "    float wide = uShadowParams[i].y;\n"
    "    if (wide <= 0.0) return shadowTap(i, vec3((tile + clamp(at.xy, low, high)) / grid, at.z));\n"
    "    float sum = 0.0;\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "        for (int y = -1; y <= 1; y++)\n"
    "            sum += shadowTap(i, vec3((tile + clamp(at.xy + vec2(float(x), float(y)) * wide, low, high)) / grid, at.z));\n"
    "    return sum / 9.0;\n"
    "}\n"
    // The cascade that holds the place, mixed with the next one over the last
    // tenth of its stretch; the last one is mixed with full light.
    "float arrivesCascaded(int i) {\n"
    "    int n = int(uCascadeHow[i].x + 0.5);\n"
    "    float d = dot(uCascadeView, vec4(vWorldPlace, 1.0));\n"
    "    vec3 lit = (uShadowMatrix[i] * vec4(vWorldPlace, 1.0)).xyz;\n"
    "    float from = uCascadeHow[i].y;\n"
    "    for (int c = 0; c < 4; c++) {\n"
    "        if (c >= n) break;\n"
    "        float to = uCascadeBox[i * 8 + c * 2].w;\n"
    "        if (d <= to) {\n"
    "            float here = cascadeTap(i, c, lit);\n"
    "            float band = (to - from) * 0.1;\n"
    "            if (band <= 0.0 || d <= to - band) return here;\n"
    "            float beyond = c + 1 < n ? cascadeTap(i, c + 1, lit) : 1.0;\n"
    "            return mix(here, beyond, (d - (to - band)) / band);\n"
    "        }\n"
    "        from = to;\n"
    "    }\n"
    "    return 1.0;\n"
    "}\n"
    "#endif\n"
    // What the depth picture of a point light lets through at a place, given
    // as the way from the light to it. The picture holds six faces, three wide
    // and two high: +x, -x, +y in the lower row, -y, +z, -z above. The first
    // column of uShadowMatrix holds the two numbers that turn a distance along
    // the axis of a face into its depth and the share of a face that 90 degrees
    // fill, the second the soft edge and half a pixel as parts of the picture.
    "#if HAS_CUBE\n"
    "float arrivesAround(float which, vec3 way) {\n"
    "#ifdef HAS_TINT\n"
    "    gTintAt.w = -1.0;\n"
    "#endif\n"
    "    if (which < 0.0 || uReceive < 0.5) return 1.0;\n"
    "    int i = int(which + 0.5);\n"
    "    vec4 how = uShadowMatrix[i][0];\n"
    "    vec4 soft = uShadowMatrix[i][1];\n"
    "    vec3 size = abs(way);\n"
    "    float far;\n"
    "    vec2 st;\n"
    "    vec2 tile;\n"
    "    if (size.x >= size.y && size.x >= size.z) {\n"
    "        far = size.x;\n"
    "        st = vec2(way.x > 0.0 ? -way.z : way.z, way.y);\n"
    "        tile = vec2(way.x > 0.0 ? 0.0 : 1.0, 0.0);\n"
    "    } else if (size.y >= size.z) {\n"
    "        far = size.y;\n"
    "        st = vec2(way.x, way.y > 0.0 ? -way.z : way.z);\n"
    "        tile = way.y > 0.0 ? vec2(2.0, 0.0) : vec2(0.0, 1.0);\n"
    "    } else {\n"
    "        far = size.z;\n"
    "        st = vec2(way.z > 0.0 ? way.x : -way.x, way.y);\n"
    "        tile = vec2(way.z > 0.0 ? 1.0 : 2.0, 1.0);\n"
    "    }\n"
    "    if (far <= 0.0) return 1.0;\n"
    "    float depth = (how.y - how.x * far) / far * 0.5 + 0.5;\n"
    "    if (depth < 0.0 || depth > 1.0) return 1.0;\n"
    "    depth -= uShadowParams[i].x * uShadowParams[i].z / (far * far);\n"
    "    vec2 grid = vec2(3.0, 2.0);\n"
    "    vec2 at = (tile + 0.5 + 0.5 * how.z * st / far) / grid;\n"
    "#ifdef HAS_TINT\n"
    "    gTintAt = vec4(clamp(at, tile / grid + soft.zw, (tile + 1.0) / grid - soft.zw), depth, which);\n"
    "#endif\n"
    "#ifdef HAS_SIZE\n"
    "    if (uShadowLight[i * 3].x > 0.0)\n"
    "        return sizedShadow(i, vec3(at, depth), uShadowLight[i * 3 + 2].w / grid, tile / grid + soft.zw,\n"
    "                           (tile + 1.0) / grid - soft.zw, uShadowLight[i * 3].w / far, uShadowLight[i * 3 + 1], -way / length(way));\n"
    "#endif\n"
    "    if (soft.x <= 0.0) return shadowTap(i, vec3(at, depth));\n"
    "    vec2 low = tile / grid + soft.zw;\n"
    "    vec2 high = (tile + 1.0) / grid - soft.zw;\n"
    "    float sum = 0.0;\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "        for (int y = -1; y <= 1; y++)\n"
    "            sum += shadowTap(i, vec3(clamp(at + vec2(float(x), float(y)) * soft.xy, low, high), depth));\n"
    "    return sum / 9.0;\n"
    "}\n"
    "#endif\n"
    "float arrives(float which) {\n"
    "#ifdef HAS_TINT\n"
    "    gTintAt.w = -1.0;\n"
    "#endif\n"
    "    if (which < 0.0 || uReceive < 0.5) return 1.0;\n"
    "    int i = int(which + 0.5);\n"
    "#if HAS_CASCADES\n"
    "    if (uCascadeHow[i].x > 0.5) return arrivesCascaded(i);\n"
    "#endif\n"
    "    vec4 seen = uShadowMatrix[i] * vec4(vWorldPlace, 1.0);\n"
    "    if (seen.w <= 0.0) return 1.0;\n"
    "    vec3 at = seen.xyz / seen.w * 0.5 + 0.5;\n"
    "    if (at.x < 0.0 || at.x > 1.0 || at.y < 0.0 || at.y > 1.0 || at.z < 0.0 || at.z > 1.0) return 1.0;\n"
    "    float nearer = uShadowParams[i].x;\n"
    "    if (uShadowParams[i].z > 0.0) nearer *= uShadowParams[i].z / (seen.w * seen.w);\n"
    "    at.z -= nearer;\n"
    "#ifdef HAS_TINT\n"
    "    gTintAt = vec4(at, which);\n"
    "#endif\n"
    "#ifdef HAS_SIZE\n"
    "    if (uShadowLight[i * 3].x > 0.0) {\n"
    "        vec4 lamp = uShadowLight[i * 3 + 2];\n"
    "        vec4 depths = uShadowLight[i * 3 + 1];\n"
    "        bool cone = depths.z > 0.5;\n"
    "        return sizedShadow(i, at, vec2(lamp.w), vec2(0.0), vec2(1.0), cone ? uShadowLight[i * 3].w / seen.w : uShadowLight[i * 3].w,\n"
    "                           depths, cone ? normalize(lamp.xyz - vWorldPlace) : lamp.xyz);\n"
    "    }\n"
    "#endif\n"
    "    float wide = uShadowParams[i].y;\n"
    "    if (wide <= 0.0) return shadowTap(i, at);\n"
    "    float sum = 0.0;\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "        for (int y = -1; y <= 1; y++) sum += shadowTap(i, at + vec3(float(x) * wide, float(y) * wide, 0.0));\n"
    "    return sum / 9.0;\n"
    "}\n"
    // The colour the see-through casters leave of the light at the place the
    // last call of arrives or arrivesAround looked at; white when the place
    // lies nearer to the light than the nearest of them.
    "#ifdef HAS_TINT\n"
    "vec4 tintTap(int which, vec2 at) {\n"
    "#if N_SHADOW > 1\n"
    "    if (which == 1) return textureLod(uShadowTint1, at, 0.0);\n"
    "#endif\n"
    "#if N_SHADOW > 2\n"
    "    if (which == 2) return textureLod(uShadowTint2, at, 0.0);\n"
    "#endif\n"
    "#if N_SHADOW > 3\n"
    "    if (which == 3) return textureLod(uShadowTint3, at, 0.0);\n"
    "#endif\n"
    "    return textureLod(uShadowTint0, at, 0.0);\n"
    "}\n"
    "vec3 shadowTint() {\n"
    "    if (gTintAt.w < -0.5) return vec3(1.0);\n"
    "    vec4 t = tintTap(int(gTintAt.w + 0.5), gTintAt.xy);\n"
    "    return 1.0 - gTintAt.z < t.a ? t.rgb : vec3(1.0);\n"
    "}\n"
    "vec3 arrivesTinted(float which) {\n"
    "    float share = arrives(which);\n"
    "    return share * shadowTint();\n"
    "}\n"
    "#if HAS_CUBE\n"
    "vec3 aroundTinted(float which, vec3 way) {\n"
    "    float share = arrivesAround(which, way);\n"
    "    return share * shadowTint();\n"
    "}\n"
    "#endif\n"
    "#endif\n"
    "#endif\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    // The environment. uEnv: what its light is multiplied with, the cosine
    // and the sine of its turn around +y, the roughest level of the cube map.
    // uEnvMatt: the matt light as nine numbers for each colour.
    "#if HAS_ENV\n"
    "#ifdef GL_ES\n"
    "precision highp samplerCube;\n"
    "#endif\n"
    "uniform samplerCube uEnvMap;\n"
    "uniform vec3 uEnvMatt[9];\n"
    "uniform vec4 uEnv;\n"
    "vec3 envTurned(vec3 d) {\n"
    "    return vec3(uEnv.y * d.x - uEnv.z * d.z, d.y, uEnv.z * d.x + uEnv.y * d.z);\n"
    "}\n"
    "vec3 envMatt(vec3 facing) {\n"
    "    vec3 d = envTurned(facing);\n"
    "    vec3 sum = uEnvMatt[0] + uEnvMatt[1] * d.y + uEnvMatt[2] * d.z + uEnvMatt[3] * d.x + uEnvMatt[4] * (d.x * d.y) +\n"
    "               uEnvMatt[5] * (d.y * d.z) + uEnvMatt[6] * (3.0 * d.z * d.z - 1.0) + uEnvMatt[7] * (d.x * d.z) +\n"
    "               uEnvMatt[8] * (d.x * d.x - d.y * d.y);\n"
    "    return max(sum, vec3(0.0)) * uEnv.x;\n"
    "}\n"
    "#endif\n"
    "vec3 gNormal;\n"
    "vec3 gToCamera;\n"
    "vec3 gMirror0;\n"
    "vec3 gMatt;\n"
    "vec3 gMirrored;\n"
    "float gAlpha;\n"
    // The light through a surface. uThrough: "translucency" times
    // "translucentcolor". gFacing: the side the camera sees, without the normal
    // map; gThrough: the light that falls on the other side.
    "#if TRANSLUCENT\n"
    "uniform vec3 uThrough;\n"
    "vec3 gFacing;\n"
    "vec3 gThrough;\n"
    "void through(vec3 toLight, vec3 light) {\n"
    "    gThrough += light * max(-dot(gFacing, toLight), 0.0);\n"
    "}\n"
    "#if MATERIAL != 4\n"
    "vec3 throughAround() {\n"
    "    vec3 sum = vec3(0.0);\n"
    "#if N_HEMI > 0\n"
    "    for (int i = 0; i < N_HEMI; i++) sum += mix(uHemiGround[i], uHemiSky[i], -gFacing.y * 0.5 + 0.5);\n"
    "#endif\n"
    "#if HAS_ENV\n"
    "    sum += envMatt(-gFacing);\n"
    "#endif\n"
    "    return sum;\n"
    "}\n"
    "#endif\n"
    "#endif\n"
    "#if MATERIAL == 4\n"
    "uniform vec4 uToon;\n"
    "uniform vec3 uToonShade;\n"
    "uniform vec3 uToonRim;\n"
    "uniform vec4 uToonSpot;\n"
    "uniform vec4 uToonUp;\n"
    "vec3 gShaded;\n"
    "vec3 gReaches;\n"
    "float toonStep(float at, float x) {\n"
    "    return uToon.y > 0.0 ? smoothstep(at - uToon.y, at + uToon.y, x) : step(at, x);\n"
    "}\n"
    // The border k of n tones lies at (2k - 1) / (2n - 1) of what a surface
    // that faces the light gets.
    "float toonTone(float x) {\n"
    "    float n = uToon.x;\n"
    "    if (n < 1.5) return 1.0;\n"
    "    float sum = 0.0;\n"
    "    for (int k = 1; k < 4; k++) {\n"
    "        if (float(k) > n - 0.5) break;\n"
    "        sum += toonStep((2.0 * float(k) - 1.0) / (2.0 * n - 1.0), x);\n"
    "    }\n"
    "    return sum / (n - 1.0);\n"
    "}\n"
    // share: what a shadow or the edge of a cone leaves of the light.
    "void toon(vec3 toLight, vec3 light, float share) {\n"
    "#if TRANSLUCENT\n"
    "    through(toLight, light * share);\n"
    "#endif\n"
    "    float x = dot(gNormal, toLight) * share;\n"
    "    float tone = toonTone(x);\n"
    "    gMatt += light * tone;\n"
    "    gShaded += light * (1.0 - tone);\n"
    "    gReaches += light;\n"
    "    if (uToon.w <= 0.0) return;\n"
    "    float lit = uToon.x < 1.5 ? 1.0 : toonStep(1.0 / (2.0 * uToon.x - 1.0), x);\n"
    "    if (lit <= 0.0) return;\n"
    "    vec3 halfway = toLight + gToCamera;\n"
    "    if (dot(halfway, halfway) < 1e-12) return;\n"
    "    halfway = normalize(halfway);\n"
    "    float aimed = max(dot(gNormal, halfway), 0.0);\n"
    "    if (uToonUp.w > 0.5) {\n"
    "        vec3 along = uToonUp.xyz - gNormal * dot(gNormal, uToonUp.xyz);\n"
    "        float longer = dot(along, along);\n"
    "        if (longer < 1e-8) return;\n"
    "        float off = dot(along * inversesqrt(longer), halfway);\n"
    "        aimed = sqrt(max(1.0 - off * off, 0.0));\n"
    "    }\n"
    "    gMirrored += light * uToonSpot.rgb * (uToon.w * lit * toonStep(uToonSpot.a, aimed));\n"
    "}\n"
    "#endif\n"
    "void shade(vec3 toLight, vec3 light) {\n"
    "#if TRANSLUCENT\n"
    "    through(toLight, light);\n"
    "#endif\n"
    "    float ndl = max(dot(gNormal, toLight), 0.0);\n"
    "    gMatt += light * ndl;\n"
    "#if MATERIAL > 1\n"
    "    if (ndl <= 0.0) return;\n"
    "    vec3 halfway = toLight + gToCamera;\n"
    "    if (dot(halfway, halfway) < 1e-12) return;\n"
    "    halfway = normalize(halfway);\n"
    "    float ndh = max(dot(gNormal, halfway), 0.0);\n"
    "#endif\n"
    "#if MATERIAL == 2\n"
    "    gMirrored += light * uSpecular * pow(max(ndh, 1e-4), uParams.x);\n"
    "#endif\n"
    "#if MATERIAL == 3\n"
    "    float ndv = max(dot(gNormal, gToCamera), 1e-4);\n"
    "    float vdh = max(dot(gToCamera, halfway), 0.0);\n"
    "    float a2 = gAlpha * gAlpha;\n"
    "    float d = ndh * ndh * (a2 - 1.0) + 1.0;\n"
    "    float spread = a2 / (3.14159265 * d * d);\n"
    "    float seen = 0.5 / (ndl * sqrt(ndv * ndv * (1.0 - a2) + a2) + ndv * sqrt(ndl * ndl * (1.0 - a2) + a2));\n"
    "    vec3 fresnel = gMirror0 + (1.0 - gMirror0) * pow(1.0 - vdh, 5.0);\n"
    "    gMirrored += light * (ndl * 3.14159265 * spread * seen) * fresnel;\n"
    "#endif\n"
    "}\n"
    "float reach(float far, vec3 range) {\n"
    "    float fade = pow(max(far, range.z), -range.y);\n"
    "    if (range.x > 0.0) {\n"
    "        float part = far / range.x;\n"
    "        float window = 1.0 - part * part * part * part;\n"
    "        fade *= part >= 1.0 ? 0.0 : window * window;\n"
    "    }\n"
    "    return fade;\n"
    "}\n"
    "#ifdef TRIPLANAR\n"
    "uniform float uTriplanar;\n"
    "in vec3 vRestPlace;\n"
    "in vec3 vRestNormal;\n"
    "vec3 gShare;\n"
    "vec2 gAlongX;\n"
    "vec2 gAlongY;\n"
    "vec2 gAlongZ;\n"
    "void planes() {\n"
    "    vec3 n = vRestNormal * vRestNormal;\n"
    "    n *= n;\n"
    "    float all = n.x + n.y + n.z;\n"
    "    gShare = all > 0.0 ? n / all : vec3(0.0, 0.0, 1.0);\n"
    "    vec3 at = vRestPlace * uTriplanar;\n"
    "    gAlongX = vec2(vRestNormal.x < 0.0 ? at.z : -at.z, at.y);\n"
    "    gAlongY = vec2(at.x, vRestNormal.y < 0.0 ? at.z : -at.z);\n"
    "    gAlongZ = vec2(vRestNormal.z < 0.0 ? -at.x : at.x, at.y);\n"
    "}\n"
    "vec4 laid(sampler2D picture, vec4 how) {\n"
    "    return texture(picture, gAlongX * how.xy + how.zw) * gShare.x + texture(picture, gAlongY * how.xy + how.zw) * gShare.y +\n"
    "           texture(picture, gAlongZ * how.xy + how.zw) * gShare.z;\n"
    "}\n"
    "#else\n"
    "vec4 laid(sampler2D picture, vec4 how) {\n"
    "    return texture(picture, vUv * how.xy + how.zw);\n"
    "}\n"
    "#endif\n"
    "#if HAS_NORMAL_MAP\n"
    "vec3 bentBy(vec3 n, vec2 at) {\n"
    "    vec3 q0 = dFdx(vWorldPlace);\n"
    "    vec3 q1 = dFdy(vWorldPlace);\n"
    "    vec2 st0 = dFdx(at);\n"
    "    vec2 st1 = dFdy(at);\n"
    "    vec3 q1perp = cross(q1, n);\n"
    "    vec3 q0perp = cross(n, q0);\n"
    "    vec3 alongU = q1perp * st0.x + q0perp * st1.x;\n"
    "    vec3 alongV = q1perp * st0.y + q0perp * st1.y;\n"
    "    float longest = max(dot(alongU, alongU), dot(alongV, alongV));\n"
    "    float unit = longest == 0.0 ? 0.0 : inversesqrt(longest);\n"
    "    vec3 bend = texture(uNormalMap, at).xyz * 2.0 - 1.0;\n"
    "    bend.xy *= uNormalScale.x;\n"
    "    return normalize(alongU * (bend.x * unit) + alongV * (bend.y * unit) + n * bend.z);\n"
    "}\n"
    "#endif\n"
    "void main() {\n"
    "#ifdef TRIPLANAR\n"
    "    planes();\n"
    "#endif\n"
    "    vec3 base = uColor * vTint;\n"
    "    float alpha = uAlpha.x;\n"
    "    float cover = uAlpha.w;\n"
    "#if HAS_MAP\n"
    "    vec4 texel = laid(uMap, uMapUv);\n"
    "    base *= texel.rgb;\n"
    "    cover *= texel.a;\n"
    "    alpha *= mix(1.0, texel.a, uAlpha.y);\n"
    "#endif\n"
    "    gNormal = normalize(vWorldNormal);\n"
    "#ifdef HAS_SIZE\n"
    "    vec3 flatAcross = cross(dFdx(vWorldPlace), dFdy(vWorldPlace));\n"
    "    gFlat = dot(flatAcross, flatAcross) > 0.0 ? normalize(flatAcross) : gNormal;\n"
    "#endif\n"
    "#if FLIPS\n"
    "    if (!gl_FrontFacing) gNormal = -gNormal;\n"
    "#endif\n"
    "#if TRANSLUCENT\n"
    "    gFacing = gNormal;\n"
    "    gThrough = vec3(0.0);\n"
    "#endif\n"
    "#if HAS_NORMAL_MAP\n"
    "#ifdef TRIPLANAR\n"
    "    vec3 flatNormal = gNormal;\n"
    "    gNormal = vec3(0.0);\n"
    "    if (gShare.x > 0.0) gNormal += bentBy(flatNormal, gAlongX * uNormalUv.xy + uNormalUv.zw) * gShare.x;\n"
    "    if (gShare.y > 0.0) gNormal += bentBy(flatNormal, gAlongY * uNormalUv.xy + uNormalUv.zw) * gShare.y;\n"
    "    if (gShare.z > 0.0) gNormal += bentBy(flatNormal, gAlongZ * uNormalUv.xy + uNormalUv.zw) * gShare.z;\n"
    "    gNormal = dot(gNormal, gNormal) > 0.0 ? normalize(gNormal) : flatNormal;\n"
    "#else\n"
    "    gNormal = bentBy(gNormal, vUv * uNormalUv.xy + uNormalUv.zw);\n"
    "#endif\n"
    "#endif\n"
    "    gToCamera = uCamera.w > 0.5 ? normalize(uCamera.xyz - vWorldPlace) : normalize(uCamera.xyz);\n"
    "    gMatt = uAmbient;\n"
    "    gMirrored = vec3(0.0);\n"
    "    float rough = uParams.z;\n"
    "    float metal = uParams.y;\n"
    "#if HAS_ROUGH_MAP\n"
    "    rough *= laid(uRoughMap, uRoughUv).g;\n"
    "#endif\n"
    "#if HAS_METAL_MAP\n"
    "    metal *= laid(uMetalMap, uMetalUv).b;\n"
    "#endif\n"
    "#ifdef HAS_SURFACE\n"
    "    Surface own;\n"
    "    own.color = base;\n"
    "    own.alpha = cover;\n"
    "    own.emissive = vGlow;\n"
    "#if HAS_EMISSIVE_MAP\n"
    "    own.emissive *= laid(uEmissiveMap, uEmissiveUv).rgb;\n"
    "#endif\n"
    "    own.roughness = rough;\n"
    "    own.metalness = metal;\n"
    "    own.normal = gNormal;\n"
    "    own.uv = vUv;\n"
    "    own.place = vWorldPlace;\n"
    "    own.local = vLocalPlace;\n"
    "    own.toCamera = gToCamera;\n"
    "    surface(own);\n"
    "    base = max(own.color, vec3(0.0));\n"
    "    cover = clamp(own.alpha, 0.0, 1.0);\n"
    "    alpha = mix(1.0, cover, uAlpha.y);\n"
    "    rough = clamp(own.roughness, 0.0, 1.0);\n"
    "    metal = clamp(own.metalness, 0.0, 1.0);\n"
    "    if (dot(own.normal, own.normal) > 0.0) gNormal = normalize(own.normal);\n"
    "#endif\n"
    "    gAlpha = max(rough * rough, 0.002);\n"
    "    gMirror0 = mix(vec3(0.04), base, metal);\n"
    // The tones: a hemisphere gives the mean of its two colours, a directional
    // light its shadow as a tone, a spot its cone with a hard edge.
    "#if MATERIAL == 4\n"
    "    gShaded = vec3(0.0);\n"
    "#if N_HEMI > 0\n"
    "    for (int i = 0; i < N_HEMI; i++) gMatt += 0.5 * (uHemiGround[i] + uHemiSky[i]);\n"
    "#endif\n"
    "#if HAS_ENV\n"
    "    gMatt += max(uEnvMatt[0], vec3(0.0)) * uEnv.x;\n"
    "#endif\n"
    "    gReaches = gMatt;\n"
    "#if N_DIR > 0\n"
    "    for (int i = 0; i < N_DIR; i++) {\n"
    "#if N_SHADOW > 0\n"
    "#ifdef HAS_TINT\n"
    "        float share = arrives(uDirShadow[i]);\n"
    "        toon(uDirToLight[i], uDirColor[i] * shadowTint(), share);\n"
    "#else\n"
    "        toon(uDirToLight[i], uDirColor[i], arrives(uDirShadow[i]));\n"
    "#endif\n"
    "#else\n"
    "        toon(uDirToLight[i], uDirColor[i], 1.0);\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#if N_POINT > 0\n"
    "    for (int i = 0; i < N_POINT; i++) {\n"
    "        vec3 way = uPointPlace[i] - vWorldPlace;\n"
    "        float far = length(way);\n"
    "        if (far < 1e-6) continue;\n"
    "#if HAS_CUBE\n"
    "#ifdef HAS_TINT\n"
    "        float share = arrivesAround(uPointShadow[i], -way);\n"
    "        toon(way / far, uPointColor[i] * reach(far, uPointRange[i]) * shadowTint(), share);\n"
    "#else\n"
    "        toon(way / far, uPointColor[i] * reach(far, uPointRange[i]), arrivesAround(uPointShadow[i], -way));\n"
    "#endif\n"
    "#else\n"
    "        toon(way / far, uPointColor[i] * reach(far, uPointRange[i]), 1.0);\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#if N_SPOT > 0\n"
    "    for (int i = 0; i < N_SPOT; i++) {\n"
    "        vec3 way = uSpotPlace[i] - vWorldPlace;\n"
    "        float far = length(way);\n"
    "        if (far < 1e-6) continue;\n"
    "        float off = dot(-way / far, uSpotAlong[i]);\n"
    "        float cone = uSpotCone[i].y > uSpotCone[i].x ? toonStep(0.5, smoothstep(uSpotCone[i].x, uSpotCone[i].y, off))\n"
    "                                                     : step(uSpotCone[i].x, off);\n"
    "        float share = 1.0;\n"
    "#if N_SHADOW > 0\n"
    "        share = arrives(uSpotShadow[i]);\n"
    "#endif\n"
    "#ifdef HAS_TINT\n"
    "        toon(way / far, uSpotColor[i] * (cone * reach(far, uSpotRange[i])) * shadowTint(), share);\n"
    "#else\n"
    "        toon(way / far, uSpotColor[i] * (cone * reach(far, uSpotRange[i])), share);\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#else\n"
    "#if N_HEMI > 0\n"
    "    for (int i = 0; i < N_HEMI; i++) gMatt += mix(uHemiGround[i], uHemiSky[i], gNormal.y * 0.5 + 0.5);\n"
    "#endif\n"
    // The mirrored part of the environment: the level of the cube map that
    // fits the roughness, times a fit of how much a surface of that roughness
    // mirrors at this angle (scale and offset to its colour straight ahead).
    "#if HAS_ENV\n"
    "    gMatt += envMatt(gNormal);\n"
    "#if MATERIAL == 3\n"
    "    {\n"
    "        float rougher = clamp(rough, 0.0, 1.0);\n"
    "        float ndv = max(dot(gNormal, gToCamera), 0.0);\n"
    "        vec4 r = rougher * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);\n"
    "        float a004 = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;\n"
    "        vec2 fit = vec2(-1.04, 1.04) * a004 + r.zw;\n"
    "        vec3 seen = textureLod(uEnvMap, envTurned(reflect(-gToCamera, gNormal)), rougher * uEnv.w).rgb;\n"
    "        gMirrored += seen * (gMirror0 * fit.x + fit.y) * uEnv.x;\n"
    "    }\n"
    "#endif\n"
    "#endif\n"
    "#if N_DIR > 0\n"
    "    for (int i = 0; i < N_DIR; i++) {\n"
    "#if N_SHADOW > 0\n"
    "#ifdef HAS_TINT\n"
    "        shade(uDirToLight[i], uDirColor[i] * arrivesTinted(uDirShadow[i]));\n"
    "#else\n"
    "        shade(uDirToLight[i], uDirColor[i] * arrives(uDirShadow[i]));\n"
    "#endif\n"
    "#else\n"
    "        shade(uDirToLight[i], uDirColor[i]);\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#if N_POINT > 0\n"
    "    for (int i = 0; i < N_POINT; i++) {\n"
    "        vec3 way = uPointPlace[i] - vWorldPlace;\n"
    "        float far = length(way);\n"
    "        if (far < 1e-6) continue;\n"
    "#if HAS_CUBE\n"
    "#ifdef HAS_TINT\n"
    "        shade(way / far, uPointColor[i] * (reach(far, uPointRange[i]) * aroundTinted(uPointShadow[i], -way)));\n"
    "#else\n"
    "        shade(way / far, uPointColor[i] * (reach(far, uPointRange[i]) * arrivesAround(uPointShadow[i], -way)));\n"
    "#endif\n"
    "#else\n"
    "        shade(way / far, uPointColor[i] * reach(far, uPointRange[i]));\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#if N_SPOT > 0\n"
    "    for (int i = 0; i < N_SPOT; i++) {\n"
    "        vec3 way = uSpotPlace[i] - vWorldPlace;\n"
    "        float far = length(way);\n"
    "        if (far < 1e-6) continue;\n"
    "        float off = dot(-way / far, uSpotAlong[i]);\n"
    "        float cone = uSpotCone[i].y > uSpotCone[i].x ? smoothstep(uSpotCone[i].x, uSpotCone[i].y, off)\n"
    "                                                     : step(uSpotCone[i].x, off);\n"
    "#ifdef HAS_TINT\n"
    "        shade(way / far, uSpotColor[i] * arrivesTinted(uSpotShadow[i]) * (cone * reach(far, uSpotRange[i])));\n"
    "#else\n"
    "#if N_SHADOW > 0\n"
    "        cone *= arrives(uSpotShadow[i]);\n"
    "#endif\n"
    "        shade(way / far, uSpotColor[i] * (cone * reach(far, uSpotRange[i])));\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#endif\n"
    "#if TRANSLUCENT && MATERIAL != 4\n"
    "    gThrough += throughAround();\n"
    "#endif\n"
    "#if MATERIAL == 3\n"
    "    base *= 1.0 - metal;\n"
    "#endif\n"
    "#if TRANSLUCENT\n"
    "    gMatt += gThrough * uThrough;\n"
    "#endif\n"
    "#ifdef HAS_SURFACE\n"
    "    vec3 glow = max(own.emissive, vec3(0.0));\n"
    "#else\n"
    "    vec3 glow = vGlow;\n"
    "#endif\n"
    "#if HAS_EMISSIVE_MAP && !defined(HAS_SURFACE)\n"
    "    glow *= laid(uEmissiveMap, uEmissiveUv).rgb;\n"
    "#endif\n"
    "#if MATERIAL == 4\n"
    "    vec3 shadeBase = uToonShade * vTint;\n"
    "#if HAS_MAP\n"
    "    shadeBase *= texel.rgb;\n"
    "#endif\n"
    "    float turned = 1.0 - max(dot(gNormal, gToCamera), 0.0);\n"
    "    vec3 rim = uToonRim * min(gReaches, vec3(1.0)) * (uToon.z * toonStep(0.6, turned));\n"
    "    vec3 shown = min(base * gMatt + shadeBase * gShaded + gMirrored + rim + glow, vec3(uMost));\n"
    "#else\n"
    "    vec3 shown = min(base * gMatt + gMirrored + glow, vec3(uMost));\n"
    "#endif\n"
    "    if (cover < uAlpha.z) discard;\n"
    "    float fogged = fogShare(vDepth);\n"
    "    if (uBlend > 1.5) fragColor = vec4(mix(mix(vec3(1.0), shown, alpha), vec3(1.0), fogged), 1.0);\n"
    "    else if (uBlend > 0.5) fragColor = vec4(shown * (1.0 - fogged), alpha);\n"
    "    else fragColor = vec4(mix(shown, uFogColor, fogged), alpha);\n"
    "}\n";

// The program for one material kind, a map or none, and the numbers of lights.
// A "surface" of the program. Its functions stand behind those of the engine;
// the names the engine uses for itself are given other ones there.
const char* const kSurfaceHead =
    "#define HAS_SURFACE\n"
    "struct Surface {\n"
    "    vec3 color;\n"
    "    float alpha;\n"
    "    vec3 emissive;\n"
    "    float roughness;\n"
    "    float metalness;\n"
    "    vec3 normal;\n"
    "    vec2 uv;\n"
    "    vec3 place;\n"
    "    vec3 local;\n"
    "    vec3 toCamera;\n"
    "};\n"
    "void surface(inout Surface s);\n"
    "in vec3 vLocalPlace;\n"
    "uniform float uTime;\n";
const char* const kSurfacePicture =
    "vec4 picture(vec2 uv) {\n"
    "#if HAS_MAP\n"
    "    return texture(uMap, uv * uMapUv.xy + uMapUv.zw);\n"
    "#else\n"
    "    return vec4(1.0);\n"
    "#endif\n"
    "}\n"
    "#define time uTime\n";

// The text behind the engine's: the values, other names for the engine's own functions, the text itself.
std::string surface_source(const Object& material) {
    std::string source = kSurfacePicture;
    static const std::vector<std::string> own = [] {
        std::vector<std::string> names;
        const std::string text = kLitFragmentShader;
        const auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
        for (const char* kind : {"float ", "vec2 ", "vec3 ", "vec4 ", "void ", "mat3 "})
            for (size_t at = text.find(kind); at != std::string::npos; at = text.find(kind, at + 1)) {
                if (at > 0 && text[at - 1] != '\n') continue;
                size_t from = at + std::strlen(kind), to = from;
                while (to < text.size() && word(text[to])) to++;
                const std::string name = text.substr(from, to - from);
                if (to < text.size() && text[to] == '(' && name != "main" && std::find(names.begin(), names.end(), name) == names.end())
                    names.push_back(name);
            }
        return names;
    }();
    static const char* const types[4] = {"float", "vec2", "vec3", "vec4"};
    for (const std::string& name : own) source += "#undef " + name + "\n#define " + name + " own_" + name + "\n";
    for (const ShaderValue& v : material.values) {
        source += "#undef " + v.name + "\n#define " + v.name + " value_" + v.name + "\nuniform " +
                  types[v.numbers.size() - 1] + " value_" + v.name + ";\n";
    }
    return source + "#line 1 " + std::to_string(kSurfaceText) + "\n" + material.surface + "\n";
}

// What the compiler says about the text of a "surface": the first message that
// names a place in it, with the line, or the first line of the log.
std::string surface_complaint(const std::string& log, const std::string& text) {
    const std::string mark = std::to_string(kSurfaceText);
    for (size_t at = log.find(mark); at != std::string::npos; at = log.find(mark, at + 1)) {
        const size_t digits = at + mark.size() + 1;
        if ((at > 0 && std::isalnum((unsigned char)log[at - 1])) || digits >= log.size() ||
            (log[digits - 1] != ':' && log[digits - 1] != '(') || !std::isdigit((unsigned char)log[digits])) continue;
        long line = 0;
        size_t rest = digits;
        while (rest < log.size() && std::isdigit((unsigned char)log[rest]) && line < 1000000) line = line * 10 + (log[rest++] - '0');
        size_t end = std::min(log.find('\n', rest), log.size());
        while (rest < end && (log[rest] == ')' || log[rest] == ':' || log[rest] == ' ')) rest++;
        if (rest < end && log[rest] == '(') {  // the column
            const size_t close = log.find(')', rest);
            if (close != std::string::npos && close < end) rest = close + 1;
            while (rest < end && (log[rest] == ':' || log[rest] == ' ')) rest++;
        }
        std::string says = log.substr(rest, end - rest);
        while (!says.empty() && (says.back() == '\r' || says.back() == '\0' || says.back() == ' ')) says.pop_back();
        size_t from = 0;
        for (long k = 1; k < line && from != std::string::npos; k++) {
            from = text.find('\n', from);
            if (from != std::string::npos) from++;
        }
        std::string shown;
        if (from != std::string::npos && from < text.size()) {
            shown = text.substr(from, std::min(text.find('\n', from), text.size()) - from);
            shown.erase(0, std::min(shown.find_first_not_of(" \t"), shown.size()));
        }
        return "line " + std::to_string(line) + ": " + says + (shown.empty() ? "" : " - " + shown);
    }
    const std::string first = log.substr(0, log.find('\n'));
    if (text.find("surface") == std::string::npos) return "the text has no void surface(inout Surface s)";
    return first;
}

LitProgram& lit_program(const Object& surface, const GLuint bound[kMapSlots], const char* fn, bool flips = false,
                        bool through = false) {
    const bool has_map = bound[ColorMap] != 0;
    const int n_hemi = (int)g_lights.hemi_sky.size() / 3, n_dir = (int)g_lights.dir_color.size() / 3;
    const int n_point = (int)g_lights.point_color.size() / 3, n_spot = (int)g_lights.spot_color.size() / 3;
    const Kind material = surface.kind;
    const bool own = material == Kind::Shader && !surface.surface.empty();
    const int kind = material == Kind::Lambert ? 1 : material == Kind::Phong ? 2 : material == Kind::Toon ? 4 : 3;
    // The two lowest bits hold the kind, 0 for toon; bit 26 a program that turns the normals of back faces,
    // bit 27 one that takes the light of an environment, bit 28 one that reads the six faces of a point light,
    // bit 29 one that reads cascades, bit 30 one that searches for the casters of a light with a size,
    // bit 31 one that adds the light through the surface, bit 32 one that reads the colour pictures of
    // see-through casters, bit 33 one that lays the pictures along the three axes.
    const bool triplanar = surface.triplanar > 0;
    const bool tinted = g_shadows.count > 0 && g_shadows.tinted;
    uint64_t key = (uint64_t)(uint32_t)((uint32_t)(kind & 3) | (uint32_t)n_dir << 7 | (uint32_t)n_point << 11 |
                                        (uint32_t)n_spot << 15 | (uint32_t)n_hemi << 19 |
                                        (uint32_t)g_asks.size() << 23 | (flips ? 1u << 26 : 0u) |
                                        (g_env.map ? 1u << 27 : 0u) | (g_asks_around ? 1u << 28 : 0u) |
                                        (g_asks_cascades ? 1u << 29 : 0u) | (g_asks_sized ? 1u << 30 : 0u) |
                                        (through ? 1u << 31 : 0u)) |
                   (tinted ? 1ull << 32 : 0ull) | (triplanar ? 1ull << 33 : 0ull);
    if (own) {
        // Bits 34 up hold the number of the "surface".
        std::string text;
        for (const ShaderValue& v : surface.values) text += v.name + ' ' + std::to_string(v.numbers.size()) + ' ';
        text += '\n' + surface.surface;
        if (g_context.surfaces.size() > 1000) g_context.surfaces.clear();
        uint64_t& number = g_context.surfaces[text];
        if (number == 0) number = ++g_context.surfaces_made;
        key |= number << 34;
    }
    for (int slot = 0; slot < kMapSlots; slot++) if (bound[slot]) key |= 4ull << slot;
    LitProgram& p = g_context.lit[key];
    if (p.id != 0 || !p.why_not.empty()) return p;
    const std::string planes = triplanar ? "#define TRIPLANAR\n" : "";
    const std::string defines =
        planes + "#define MATERIAL " + std::to_string(kind) + "\n#define HAS_MAP " + (has_map ? "1" : "0") +
        "\n#define HAS_EMISSIVE_MAP " + (bound[EmissiveMap] ? "1" : "0") +
        "\n#define HAS_NORMAL_MAP " + (bound[NormalMap] ? "1" : "0") +
        "\n#define HAS_ROUGH_MAP " + (bound[RoughnessMap] ? "1" : "0") +
        "\n#define HAS_METAL_MAP " + (bound[MetalnessMap] ? "1" : "0") +
        "\n#define N_HEMI " + std::to_string(n_hemi) + "\n#define N_DIR " + std::to_string(n_dir) +
        "\n#define N_POINT " + std::to_string(n_point) + "\n#define N_SPOT " + std::to_string(n_spot) +
        "\n#define N_SHADOW " + std::to_string(g_asks.size()) + "\n#define FLIPS " + (flips ? "1" : "0") +
        "\n#define HAS_ENV " + (g_env.map ? "1" : "0") + "\n#define HAS_CUBE " + (g_asks_around ? "1" : "0") +
        "\n#define HAS_CASCADES " + (g_asks_cascades ? "1" : "0") + "\n#define TRANSLUCENT " + (through ? "1" : "0") +
        "\n" + (g_asks_sized ? "#define HAS_SIZE\n" : "") + (tinted ? "#define HAS_TINT\n" : "");
    GLuint id = 0;
    try {
        id = own ? link_program(planes + "#define HAS_SURFACE\n" + kLitVertexShader,
                                defines + kSurfaceHead + kLitFragmentShader + surface_source(surface), fn)
                 : link_program(planes + kLitVertexShader, defines + kLitFragmentShader, fn);
    } catch (...) {
        if (own) {
            p.why_not = surface_complaint(g_shader_log, surface.surface);
            return p;
        }
        g_context.lit.erase(key);
        throw;
    }
    p.id = id;
    #define AT(field, name) p.field = gl.GetUniformLocation(id, name);
    AT(u_instanced, "uInstanced") AT(u_blend, "uBlend")
    AT(u_mvp, "uMvp") AT(u_world, "uWorld") AT(u_world_normal_matrix, "uWorldNormalMatrix")
    AT(u_color, "uColor") AT(u_emissive, "uEmissive") AT(u_specular, "uSpecular") AT(u_params, "uParams")
    AT(u_camera, "uCamera") AT(u_sampler[ColorMap], "uMap") AT(u_ambient, "uAmbient")
    AT(u_sampler[EmissiveMap], "uEmissiveMap") AT(u_sampler[NormalMap], "uNormalMap")
    AT(u_sampler[RoughnessMap], "uRoughMap") AT(u_sampler[MetalnessMap], "uMetalMap")
    AT(u_uv[ColorMap], "uMapUv") AT(u_uv[EmissiveMap], "uEmissiveUv") AT(u_uv[NormalMap], "uNormalUv")
    AT(u_uv[RoughnessMap], "uRoughUv") AT(u_uv[MetalnessMap], "uMetalUv")
    AT(u_alpha, "uAlpha") AT(u_fog, "uFog") AT(u_fog_color, "uFogColor") AT(u_depth_row, "uDepthRow")
    AT(u_normal_scale, "uNormalScale") AT(u_triplanar, "uTriplanar")
    AT(u_hemi_sky, "uHemiSky") AT(u_hemi_ground, "uHemiGround")
    AT(u_dir_to_light, "uDirToLight") AT(u_dir_color, "uDirColor")
    AT(u_point_place, "uPointPlace") AT(u_point_color, "uPointColor") AT(u_point_range, "uPointRange")
    AT(u_spot_place, "uSpotPlace") AT(u_spot_along, "uSpotAlong") AT(u_spot_color, "uSpotColor")
    AT(u_spot_range, "uSpotRange") AT(u_spot_cone, "uSpotCone")
    AT(u_dir_shadow, "uDirShadow") AT(u_spot_shadow, "uSpotShadow") AT(u_receive, "uReceive") AT(u_most, "uMost")
    AT(u_shadow_matrix, "uShadowMatrix") AT(u_shadow_params, "uShadowParams")
    AT(u_shadow_map[0], "uShadowMap0") AT(u_shadow_map[1], "uShadowMap1")
    AT(u_shadow_map[2], "uShadowMap2") AT(u_shadow_map[3], "uShadowMap3")
    AT(u_shadow_light, "uShadowLight") AT(u_shadow_depth[0], "uShadowDepth0") AT(u_shadow_depth[1], "uShadowDepth1")
    AT(u_shadow_depth[2], "uShadowDepth2") AT(u_shadow_depth[3], "uShadowDepth3")
    AT(u_shadow_tint[0], "uShadowTint0") AT(u_shadow_tint[1], "uShadowTint1")
    AT(u_shadow_tint[2], "uShadowTint2") AT(u_shadow_tint[3], "uShadowTint3")
    AT(u_point_shadow, "uPointShadow") AT(u_cascade_box, "uCascadeBox") AT(u_cascade_how, "uCascadeHow")
    AT(u_cascade_view, "uCascadeView")
    AT(morph.u_morph, "uMorph") AT(morph.u_targets, "uMorphTargets") AT(morph.u_map, "uMorphMap")
    AT(morph.u_skin, "uSkin") AT(morph.u_skin_map, "uSkinMap")
    AT(u_toon, "uToon") AT(u_toon_shade, "uToonShade") AT(u_toon_rim, "uToonRim") AT(u_toon_spot, "uToonSpot")
    AT(u_toon_up, "uToonUp")
    AT(u_env, "uEnv") AT(u_env_map, "uEnvMap") AT(u_env_matt, "uEnvMatt")
    AT(u_through, "uThrough")
    if (own) {
        AT(u_time, "uTime")
        for (const ShaderValue& v : surface.values)
            p.u_values.push_back(gl.GetUniformLocation(id, ("value_" + v.name).c_str()));
    }
    #undef AT
    return p;
}

// Hands the lights and the camera of this drawing to a program, once.
void light_program(LitProgram& p) {
    if (p.lights_serial == g_lights.serial) return;
    p.lights_serial = g_lights.serial;
    const Lights& l = g_lights;
    gl.Uniform4f(p.u_camera, g_camera[0], g_camera[1], g_camera[2], g_camera[3]);
    gl.Uniform3f(p.u_ambient, l.ambient[0], l.ambient[1], l.ambient[2]);
    auto threes = [](GLint at, const std::vector<GLfloat>& v) {
        if (!v.empty()) gl.Uniform3fv(at, (GLsizei)(v.size() / 3), v.data());
    };
    auto twos = [](GLint at, const std::vector<GLfloat>& v) {
        if (!v.empty()) gl.Uniform2fv(at, (GLsizei)(v.size() / 2), v.data());
    };
    threes(p.u_hemi_sky, l.hemi_sky); threes(p.u_hemi_ground, l.hemi_ground);
    threes(p.u_dir_to_light, l.dir_to_light); threes(p.u_dir_color, l.dir_color);
    threes(p.u_point_place, l.point_place); threes(p.u_point_color, l.point_color); threes(p.u_point_range, l.point_range);
    threes(p.u_spot_place, l.spot_place); threes(p.u_spot_along, l.spot_along); threes(p.u_spot_color, l.spot_color);
    threes(p.u_spot_range, l.spot_range); twos(p.u_spot_cone, l.spot_cone);
    if (g_shadows.count > 0) {
        if (!l.dir_shadow.empty()) gl.Uniform1fv(p.u_dir_shadow, (GLsizei)l.dir_shadow.size(), l.dir_shadow.data());
        if (!l.spot_shadow.empty()) gl.Uniform1fv(p.u_spot_shadow, (GLsizei)l.spot_shadow.size(), l.spot_shadow.data());
        gl.UniformMatrix4fv(p.u_shadow_matrix, g_shadows.count, GL_FALSE, g_shadows.matrix);
        gl.Uniform3fv(p.u_shadow_params, g_shadows.count, g_shadows.params);
        for (int i = 0; i < g_shadows.count; i++) gl.Uniform1i(p.u_shadow_map[i], kMapSlots + i);
        if (p.u_shadow_light >= 0) {
            gl.Uniform4fv(p.u_shadow_light, g_shadows.count * 3, g_shadows.light);
            for (int i = 0; i < g_shadows.count; i++) gl.Uniform1i(p.u_shadow_depth[i], kDepthUnit + i);
        }
        if (p.u_shadow_tint[0] >= 0)
            for (int i = 0; i < g_shadows.count; i++) gl.Uniform1i(p.u_shadow_tint[i], kTintUnit + i);
        if (g_asks_around && !l.point_shadow.empty())
            gl.Uniform1fv(p.u_point_shadow, (GLsizei)l.point_shadow.size(), l.point_shadow.data());
        if (g_asks_cascades) {
            gl.Uniform4fv(p.u_cascade_box, g_shadows.count * kMostCascades * 2, g_shadows.cascade_box);
            gl.Uniform4fv(p.u_cascade_how, g_shadows.count, g_shadows.cascade_how);
            gl.Uniform4fv(p.u_cascade_view, 1, g_shadows.cascade_view);
        }
    }
    if (g_env.map) {
        gl.Uniform1i(p.u_env_map, kEnvUnit);
        gl.Uniform4f(p.u_env, g_env.how[0], g_env.how[1], g_env.how[2], g_env.how[3]);
        gl.Uniform3fv(p.u_env_matt, 9, g_env.matt);
    }
}

// The fog of the scene that is being drawn.
struct Fog {
    int mode = 0;  // 0 none, 1 linear, 2 exp2
    GLfloat color[3] = {1, 1, 1};
    GLfloat from = 1, to = 1000, density = 0;
};
Fog g_fog;

// The instances of a mesh on the GPU: for each one three rows of its matrix
// and its colour. Null when the mesh draws its geometry once.
const GpuInstances* gpu_instances(int64_t handle, const Object& mesh) {
    if (mesh.instances.empty()) return nullptr;
    GpuInstances& in = g_context.instances[handle];
    const int64_t count = (int64_t)(mesh.instances.size() / 9);
    const bool tinted = mesh.instancecolors.size() == (size_t)count * 3;
    if (!mesh.instancecolors.empty() && !tinted)
        warn(label_of(handle) + ": \"instancecolors\" has " + std::to_string(mesh.instancecolors.size() / 3) +
             " colours for " + std::to_string(count) + " instances, left out");
    const bool glows = mesh.instanceemissive.size() == (size_t)count * 3;
    if (!mesh.instanceemissive.empty() && !glows)
        warn(label_of(handle) + ": \"instanceemissive\" has " + std::to_string(mesh.instanceemissive.size() / 3) +
             " colours for " + std::to_string(count) + " instances, left out");
    if (in.buffer != 0 && in.revision == mesh.instance_revision) return &in;
    std::vector<float> data((size_t)count * kInstanceFloats);
    for (int64_t i = 0; i < count; i++) {
        double m[16];
        instance_matrix(&mesh.instances[(size_t)i * 9], m);
        float* out = &data[(size_t)i * kInstanceFloats];
        for (int row = 0; row < 3; row++)
            for (int col = 0; col < 4; col++) out[row * 4 + col] = (float)m[col * 4 + row];
        for (int c = 0; c < 3; c++) out[12 + c] = tinted ? (float)(mesh.instancecolors[(size_t)i * 3 + c] / 255.0) : 1.0f;
        for (int c = 0; c < 3; c++) out[15 + c] = glows ? (float)(mesh.instanceemissive[(size_t)i * 3 + c] / 255.0) : 1.0f;
    }
    if (in.buffer == 0) gl.GenBuffers(1, &in.buffer);
    gl.BindBuffer(GL_ARRAY_BUFFER, in.buffer);
    gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(data.size() * sizeof(float)), data.data(), GL_DYNAMIC_DRAW);
    in.revision = mesh.instance_revision;
    in.count = count;
    in.tinted = tinted;
    in.glows = glows;
    return &in;
}

// The element buffer that draws the triangles of a mesh farthest first, for
// the depth `row` (a vertex of the mesh at p lies dot(row, (p, 1)) in front
// of the camera); 0 when the geometry has no triangles as `g` holds them.
// A drawing with the same row as the one before sends nothing.
GLuint sorted_faces(int64_t handle, const Object& mesh, const GpuGeometry& g, const GLfloat row[4]) {
    const Object* geometry = find(mesh.geometry);
    if (!geometry) return 0;
    GpuSortedFaces& s = g_context.sorted[handle];
    if (s.geometry != mesh.geometry || s.revision != geometry->revision || s.corners != g.vertex_count) {
        const Shape& shape = shape_of(*geometry);
        if (shape.indices.size() != (size_t)g.vertex_count) return 0;
        const size_t triangles = shape.indices.size() / 3;
        s.middles.assign(triangles * 3, 0.0f);
        for (size_t t = 0; t < triangles; t++)
            for (int axis = 0; axis < 3; axis++) {
                double sum = 0;
                for (int k = 0; k < 3; k++) sum += shape.positions[(size_t)shape.indices[t * 3 + k] * 3 + axis];
                s.middles[t * 3 + axis] = (float)(sum / 3.0);
            }
        s.depths.assign(triangles, 0.0f);
        s.order.resize(triangles);
        s.elements.resize(triangles * 3);
        s.geometry = mesh.geometry;
        s.revision = geometry->revision;
        s.corners = g.vertex_count;
        s.sorted = false;
    }
    if (s.sorted && s.buffer && std::equal(row, row + 4, s.row)) return s.buffer;
    const size_t triangles = s.order.size();
    for (size_t t = 0; t < triangles; t++) {
        const float* m = &s.middles[t * 3];
        s.depths[t] = row[0] * m[0] + row[1] * m[1] + row[2] * m[2] + row[3];
        s.order[t] = (uint32_t)t;
    }
    const float* depths = s.depths.data();
    std::sort(s.order.begin(), s.order.end(), [depths](uint32_t a, uint32_t b) {
        return depths[a] > depths[b] || (depths[a] == depths[b] && a < b);
    });
    for (size_t i = 0; i < triangles; i++)
        for (uint32_t k = 0; k < 3; k++) s.elements[i * 3 + k] = s.order[i] * 3 + k;
    if (s.buffer == 0) gl.GenBuffers(1, &s.buffer);
    gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, s.buffer);
    gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, (BufferSize)(s.elements.size() * sizeof(uint32_t)), s.elements.data(),
                  GL_STREAM_DRAW);
    std::copy(row, row + 4, s.row);
    s.sorted = true;
    return s.buffer;
}

// Draws the geometry once, or once for each instance of the mesh, and gives
// the number drawn; 0 when they are more triangles than a mesh may draw.
// With `sort_row` a mesh without instances draws its triangles farthest
// first for that depth row (see sorted_faces).
int64_t draw_copies(GLint u_instanced, int64_t handle, const Object& mesh, const GpuGeometry& g,
                    const GLfloat* sort_row = nullptr) {
    const int64_t wanted = mesh.instances.empty() ? 1 : (int64_t)(mesh.instances.size() / 9);
    if ((int64_t)(g.vertex_count / 3) * wanted > kMostDrawnTriangles) {
        warn(label_of(handle) + ": more than " + std::to_string(kMostDrawnTriangles) + " triangles with its instances, not drawn");
        return 0;
    }
    const GpuInstances* many = gpu_instances(handle, mesh);
    gl.Uniform4f(u_instanced, many ? 1.0f : 0.0f, many && many->tinted ? 1.0f : 0.0f, g.colored ? 1.0f : 0.0f,
                 many && many->glows ? 1.0f : 0.0f);
    gl.BindVertexArray(g.vao);
    if (!many) {
        // The element buffer is bound into the vertex array while it draws, and taken out after.
        const GLuint order = sort_row ? sorted_faces(handle, mesh, g, sort_row) : 0;
        if (order) {
            gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, order);
            glDrawElements(GL_TRIANGLES, g.vertex_count, GL_UNSIGNED_INT, (const void*)0);
            gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        } else {
            glDrawArrays(GL_TRIANGLES, 0, g.vertex_count);
        }
        return 1;
    }
    const GLsizei stride = (GLsizei)(kInstanceFloats * sizeof(float));
    gl.BindBuffer(GL_ARRAY_BUFFER, many->buffer);
    for (GLuint at = 0; at < 4; at++) {
        gl.EnableVertexAttribArray(3 + at);
        gl.VertexAttribPointer(3 + at, at < 3 ? 4 : 3, GL_FLOAT, GL_FALSE, stride, (const void*)(size_t)(at * 4 * sizeof(float)));
        gl.VertexAttribDivisor(3 + at, 1);
    }
    gl.EnableVertexAttribArray(10);
    gl.VertexAttribPointer(10, 3, GL_FLOAT, GL_FALSE, stride, (const void*)(size_t)(15 * sizeof(float)));
    gl.VertexAttribDivisor(10, 1);
    gl.DrawArraysInstanced(GL_TRIANGLES, 0, g.vertex_count, (GLsizei)many->count);
    for (GLuint at = 0; at < 4; at++) gl.DisableVertexAttribArray(3 + at);
    gl.DisableVertexAttribArray(10);
    return many->count;
}

// The texture unit of the morph targets, behind the maps and the depth pictures.
const int kMorphUnit = kMapSlots + kMostShadows;

// The morph targets of a geometry on the GPU; without a texture when the
// context cannot hold them, and `why_not` says why.
GpuMorph& gpu_morph(int64_t handle, const Object& geometry) {
    GpuMorph& m = g_context.morphs[handle];
    if (m.made && m.revision == geometry.revision) return m;
    if (m.texture) glDeleteTextures(1, &m.texture);
    m = GpuMorph();
    m.made = true;
    m.revision = geometry.revision;
    const Shape& shape = shape_of(geometry);
    const size_t vertices = shape.positions.size() / 3, corners = shape.indices.size();
    size_t blocks = geometry.morphs.size();
    for (const Morph& target : geometry.morphs) {
        const bool turns = target.normals.size() == vertices * 3;
        m.normal_block.push_back(turns ? (int)blocks : -1);
        if (turns) blocks++;
    }
    GLint most = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &most);
    const size_t width = (size_t)std::min<GLint>(4096, std::max<GLint>(most, 1));
    const size_t texels = corners + blocks * vertices;
    const size_t height = std::max<size_t>(1, (texels + width - 1) / width);
    if (height > (size_t)most) {
        m.why_not = "the morph targets need a picture of " + std::to_string(width) + " x " + std::to_string(height) +
                    ", the context makes " + std::to_string(most) + " at most";
        return m;
    }
    std::vector<float> data(width * height * 3, 0.0f);
    for (size_t c = 0; c < corners; c++) data[c * 3] = (float)shape.indices[c];
    for (size_t t = 0; t < geometry.morphs.size(); t++) {
        const Morph& target = geometry.morphs[t];
        if (target.positions.size() != vertices * 3) continue;
        float* moves = &data[(corners + t * vertices) * 3];
        for (size_t i = 0; i < vertices * 3; i++) moves[i] = (float)target.positions[i];
        if (m.normal_block[t] < 0) continue;
        float* turns = &data[(corners + (size_t)m.normal_block[t] * vertices) * 3];
        for (size_t i = 0; i < vertices * 3; i++) turns[i] = (float)target.normals[i];
    }
    GLint alignment_before = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment_before);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kMorphUnit));
    glGenTextures(1, &m.texture);
    glBindTexture(GL_TEXTURE_2D, m.texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB32F, (GLsizei)width, (GLsizei)height, 0, GL_RGB, GL_FLOAT, data.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.ActiveTexture(GL_TEXTURE0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment_before);
    m.width = (int)width;
    m.first = (int)corners;
    m.vertices = (int)vertices;
    return m;
}

// The texture unit of the bones, behind the morph targets.
const int kSkinUnit = kMorphUnit + 1;

// The rows of the bones of a mesh, worked out once in a drawing. Empty when
// the mesh is drawn without its skin, which a warning then says.
const std::vector<GLfloat>& skin_rows(int64_t handle, const Object& mesh, const Object& geometry) {
    GpuSkin& skin = g_context.skins[handle];
    if (skin.frame == g_frame) return skin.rows;
    skin.frame = g_frame;
    skin.rows.clear();
    std::vector<double> matrices;
    std::string why;
    if (!skin_matrices(handle, mesh, geometry, matrices, &why)) {
        if (!why.empty()) warn(label_of(handle) + ": " + why + ", drawn without its skin");
        return skin.rows;
    }
    const size_t bones = matrices.size() / 16;
    skin.rows.resize(bones * 12);
    for (size_t b = 0; b < bones; b++)
        for (int row = 0; row < 3; row++)
            for (int col = 0; col < 4; col++) skin.rows[b * 12 + row * 4 + col] = (GLfloat)matrices[b * 16 + col * 4 + row];
    for (const GLfloat value : skin.rows) {
        if (std::isfinite(value)) continue;
        warn(label_of(handle) + ": a matrix of its bones is not finite as a 32 bit number, drawn without its skin");
        skin.rows.clear();
        break;
    }
    return skin.rows;
}

// Hands the bones of the mesh to the program in use, as use_morph does the weights.
void use_skin(MorphSlots& slots, int64_t handle, const Object& mesh, const Object& geometry) {
    static const std::vector<GLfloat> none;
    const std::vector<GLfloat>& rows = mesh.bones.empty() ? none : skin_rows(handle, mesh, geometry);
    if (rows.empty()) {
        if (slots.skin_on) gl.Uniform1i(slots.u_skin, 0);
        slots.skin_on = false;
        return;
    }
    gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kSkinUnit));
    if (g_context.skin_texture == 0) {
        glGenTextures(1, &g_context.skin_texture);
        glBindTexture(GL_TEXTURE_2D, g_context.skin_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, (GLsizei)(kMostBones * 3), 1, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        g_context.skin_holds = 0;
    } else {
        glBindTexture(GL_TEXTURE_2D, g_context.skin_texture);
    }
    if (g_context.skin_holds != handle || g_context.skin_frame != g_frame) {
        GLint alignment_before = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment_before);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)(rows.size() / 4), 1, GL_RGBA, GL_FLOAT, rows.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment_before);
        g_context.skin_holds = handle;
        g_context.skin_frame = g_frame;
    }
    gl.BindSampler((GLuint)kSkinUnit, 0);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.Uniform1i(slots.u_skin, (GLint)(rows.size() / 12));
    gl.Uniform1i(slots.u_skin_map, kSkinUnit);
    slots.skin_on = true;
}

// Hands the weights of the mesh's morph targets to the program in use. A
// mesh that mixes nothing after one that did sets the number of targets to
// 0; one after another that mixes nothing costs two comparisons.
void use_morph(MorphSlots& slots, int64_t handle, const Object& mesh, const Object& geometry) {
    use_skin(slots, handle, mesh, geometry);
    std::vector<double> weights;
    std::vector<std::string> unknown;
    const bool mixes = morph_weights(mesh, geometry, weights, &unknown);
    for (const std::string& name : unknown)
        warn(label_of(handle) + ": the weight \"" + name + "\" names no morph target of " + label_of(mesh.geometry) + ", left out");
    const GpuMorph* m = mixes ? &gpu_morph(mesh.geometry, geometry) : nullptr;
    if (m && !m->texture) {
        warn(label_of(mesh.geometry) + ": " + m->why_not + ", drawn without them");
        m = nullptr;
    }
    if (!m) {
        if (slots.on) gl.Uniform4i(slots.u_morph, 0, 0, 0, 0);
        slots.on = false;
        return;
    }
    GLfloat pairs[2 * kMostMorphs];
    const size_t targets = std::min(weights.size(), kMostMorphs);
    for (size_t t = 0; t < targets; t++) {
        pairs[t * 2] = (GLfloat)weights[t];
        if (!std::isfinite(pairs[t * 2])) pairs[t * 2] = 0.0f;
        pairs[t * 2 + 1] = (GLfloat)m->normal_block[t];
    }
    gl.Uniform4i(slots.u_morph, (GLint)targets, m->width, m->first, m->vertices);
    gl.Uniform2fv(slots.u_targets, (GLsizei)targets, pairs);
    gl.Uniform1i(slots.u_map, kMorphUnit);
    gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kMorphUnit));
    glBindTexture(GL_TEXTURE_2D, m->texture);
    gl.BindSampler((GLuint)kMorphUnit, 0);
    gl.ActiveTexture(GL_TEXTURE0);
    slots.on = true;
}

// Whether a drawing of the materials reads the picture in this slot.
bool reads_slot(const Object& material, int slot) {
    if (material.kind == Kind::Normal) return false;
    if (slot != ColorMap && !is_lit(material.kind)) return false;
    return (slot != RoughnessMap && slot != MetalnessMap) || material.kind == Kind::Standard ||
           material.kind == Kind::Shader;
}

void warn_no_picture(int64_t material, int slot, const std::string& file, const std::string& why) {
    static const char* const slot_names[kMapSlots] = {"map", "emissivemap", "normalmap", "roughnessmap", "metalnessmap"};
    warn(label_of(material) + ": cannot load the " + slot_names[slot] + " " + file + " (" + why +
         (slot == ColorMap ? "), drawn as a checker" : "), left out"));
}

std::string name_of(const Lookup& look) {
    return look.drawn != 0 ? label_of(look.drawn) : PictureSource(look.file, look.held).name();
}

// Why the picture file cannot be loaded, as far as its first bytes tell, or
// "". A file is looked at once; nothing is decoded or sent to the GL context.
const std::string& why_no_picture(const PictureSource& from) {
    static const std::string sound;
    const auto loaded = g_context.textures.find(from.key());
    if (loaded != g_context.textures.end())
        return loaded->second.id || loaded->second.no_room ? sound : loaded->second.why_not;
    const auto known = g_context.looked_at.find(from.key());
    if (known != g_context.looked_at.end()) return known->second;
    std::string why;
    int64_t w = 0, h = 0;
    if (SDL_IOStream* io = open_picture(from, w, h, why)) {
        SDL_CloseIO(io);
    } else if (SDL_IOStream* other = from.open()) {
        unsigned char head[12];
        if (SDL_ReadIO(other, head, 12) == 12 && scene::is_ktx2(head, 12)) why.clear();
        SDL_CloseIO(other);
    }
    return g_context.looked_at[from.key()] = why;
}

// Warns about the pictures of a material whose mesh is not drawn.
void check_pictures(int64_t handle) {
    const Object* material = find(handle);
    if (!material) return;
    for (int slot = 0; slot < kMapSlots; slot++) {
        const MapSlot& m = material->maps[slot];
        if ((m.texture == 0 && m.path.empty()) || !reads_slot(*material, slot)) continue;
        const Object* texture = m.texture != 0 ? find(m.texture) : nullptr;
        const PictureSource from = texture ? PictureSource(texture->file, texture->held) : PictureSource(m.path);
        if (from.path.empty() && !from.held) continue;
        const std::string& why = why_no_picture(from);
        if (!why.empty()) warn_no_picture(handle, slot, from.name(), why);
    }
}

// The mesh whose mirror picture is being drawn, or 0. Its picture has left and
// right exchanged, which turns every triangle the other way round.
int64_t g_mirror_mesh = 0;

void front_face(bool turned) { glFrontFace(turned != (g_mirror_mesh != 0) ? GL_CW : GL_CCW); }

void draw_mesh(int64_t handle, const Object& mesh, const double world[16], const double view[16],
               const double projection[16], View mode) {
    const Object* geometry = find(mesh.geometry);
    const Object* material = find(mesh.material);
    auto not_drawn = [&]() {
        if (mode == View::Materials) check_pictures(mesh.material);
    };
    if (!geometry || !material) return not_drawn();
    for (int i = 0; i < 16; i++) {
        if (std::isfinite(world[i])) continue;
        not_drawn();
        g_stats.skipped++;
        if (g_stats.warnings.size() >= kMostWarnings) { g_stats.warning_count++; return; }
        warn(label_of(handle) + ": the transform is not finite, not drawn");
        return;
    }

    double model_view[16], mvp[16], inverse[16];
    mat4_multiply(model_view, view, world);
    if (!mat4_invert(inverse, model_view)) return not_drawn();
    mat4_multiply(mvp, projection, model_view);

    double world_inverse[16];
    if (!mat4_invert(world_inverse, world)) return not_drawn();
    GLfloat mvp_f[16], normal_f[9], world_normal_f[9];
    for (int i = 0; i < 16; i++) mvp_f[i] = (GLfloat)mvp[i];
    for (int col = 0; col < 3; col++)
        for (int row = 0; row < 3; row++) {
            normal_f[col*3 + row] = (GLfloat)inverse[row*4 + col];
            world_normal_f[col*3 + row] = (GLfloat)world_inverse[row*4 + col];
        }

    // A mirrored transform turns the triangles the other way round.
    double det = world[0] * (world[5]*world[10] - world[9]*world[6])
               - world[4] * (world[1]*world[10] - world[9]*world[2])
               + world[8] * (world[1]*world[6]  - world[5]*world[2]);
    front_face(det < 0);

    int shader_mode = material->kind == Kind::Normal ? 1 : 0;
    switch (mode) {
        case View::Materials: break;
        case View::Normals:   shader_mode = 5; break;
        case View::Uv:        shader_mode = 2; break;
        case View::Wireframe: shader_mode = 3; break;
        case View::Overdraw:  shader_mode = 4; break;
    }
    const bool as_material = shader_mode == 0;
    const bool lit_kind = as_material && is_lit(material->kind);

    GLfloat color[3] = {(GLfloat)(material->color[0] / 255.0), (GLfloat)(material->color[1] / 255.0),
                        (GLfloat)(material->color[2] / 255.0)};
    GLuint bound[kMapSlots] = {0, 0, 0, 0, 0};
    GLfloat uv[kMapSlots][4];
    for (int slot = 0; slot < kMapSlots; slot++) {
        if (!as_material || !reads_slot(*material, slot)) continue;
        const Lookup look = lookup_of(*material, slot);
        if (look.nothing()) continue;
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + slot));
        GpuTexture& texture = gpu_texture(look);
        texture.last_frame = g_frame;
        if (texture.id) {
            bound[slot] = texture.id;
        } else if (slot == ColorMap) {
            bound[slot] = checker_texture();
            color[0] = color[1] = color[2] = 1.0f;
        }
        if (!texture.id) warn_no_picture(mesh.material, slot, name_of(look), texture.why_not);
        if (bound[slot]) glBindTexture(GL_TEXTURE_2D, bound[slot]);
        gl.BindSampler((GLuint)slot, texture.id ? sampler_of(look, texture) : 0);
        uv[slot][0] = (GLfloat)look.repeat[0]; uv[slot][1] = (GLfloat)look.repeat[1];
        uv[slot][2] = (GLfloat)look.offset[0]; uv[slot][3] = (GLfloat)look.offset[1];
    }
    gl.ActiveTexture(GL_TEXTURE0);

    const bool surface = as_material && material->kind != Kind::Normal;
    const bool see_through = surface && (material->transparent || material->blend != 0);
    const bool foggy = surface && g_fog.mode != 0;
    const GLfloat depth_row[4] = {-(GLfloat)model_view[2], -(GLfloat)model_view[6], -(GLfloat)model_view[10],
                                  -(GLfloat)model_view[14]};

    // The faces the material draws; the wireframe and the overdraw view draw both anyway.
    const int side = mode == View::Wireframe || mode == View::Overdraw ? 0 : material->side;
    const bool through = lit_kind && material->translucency > 0;
    LitProgram* lit = lit_kind ? &lit_program(*material, bound, g_drawing_fn, side != 0, through) : nullptr;
    if (lit && lit->id == 0) {
        lit->last_frame = g_frame;
        warn(label_of(mesh.material) + ": its \"surface\" is not drawn, " + lit->why_not);
        lit = nullptr;
        bound[ColorMap] = checker_texture();
        glBindTexture(GL_TEXTURE_2D, bound[ColorMap]);
        gl.BindSampler(0, 0);
        color[0] = color[1] = color[2] = 1.0f;
        uv[0][0] = uv[0][1] = 1.0f;
        uv[0][2] = uv[0][3] = 0.0f;
    }
    use_program(lit ? lit->id : g_context.program);
    GLint u_map = g_context.u_map, u_map_uv = g_context.u_map_uv, u_alpha = g_context.u_alpha;
    GLint u_instanced = g_context.u_instanced, u_blend = g_context.u_blend;
    GLint u_fog = g_context.u_fog, u_fog_color = g_context.u_fog_color, u_depth_row = g_context.u_depth_row;
    GLint u_color = g_context.u_color;
    if (lit) {
        lit->last_frame = g_frame;
        light_program(*lit);
        GLfloat world_f[16];
        for (int i = 0; i < 16; i++) world_f[i] = (GLfloat)world[i];
        gl.UniformMatrix4fv(lit->u_mvp, 1, GL_FALSE, mvp_f);
        gl.UniformMatrix4fv(lit->u_world, 1, GL_FALSE, world_f);
        gl.UniformMatrix3fv(lit->u_world_normal_matrix, 1, GL_FALSE, world_normal_f);
        const double glows = material->emissiveintensity / 255.0;
        gl.Uniform3f(lit->u_emissive, (GLfloat)(material->emissive[0] * glows), (GLfloat)(material->emissive[1] * glows),
                     (GLfloat)(material->emissive[2] * glows));
        gl.Uniform3f(lit->u_specular, (GLfloat)(material->specular[0] / 255.0), (GLfloat)(material->specular[1] / 255.0),
                     (GLfloat)(material->specular[2] / 255.0));
        gl.Uniform3f(lit->u_params, (GLfloat)material->shininess, (GLfloat)material->metalness,
                     (GLfloat)material->roughness);
        gl.Uniform4f(lit->u_normal_scale, (GLfloat)material->normalscale, 0, 0, 0);
        gl.Uniform1f(lit->u_triplanar, (GLfloat)material->triplanar);
        const GLfloat receives = mesh.receiveshadow ? 1.0f : 0.0f;
        gl.Uniform1fv(lit->u_receive, 1, &receives);
        gl.Uniform1fv(lit->u_most, 1, &g_most);
        if (through) {
            const double share = material->translucency / 255.0;
            gl.Uniform3f(lit->u_through, (GLfloat)(material->translucentcolor[0] * share),
                         (GLfloat)(material->translucentcolor[1] * share), (GLfloat)(material->translucentcolor[2] * share));
        }
        if (!lit->u_values.empty() || lit->u_time >= 0) {
            const GLfloat seconds = (GLfloat)clock_now();
            gl.Uniform1fv(lit->u_time, 1, &seconds);
            for (size_t i = 0; i < lit->u_values.size(); i++) {
                const std::vector<double>& numbers = material->values[i].numbers;
                GLfloat f[4] = {0, 0, 0, 0};
                for (size_t k = 0; k < numbers.size(); k++) f[k] = (GLfloat)numbers[k];
                switch (numbers.size()) {
                    case 1: gl.Uniform1fv(lit->u_values[i], 1, f); break;
                    case 2: gl.Uniform2fv(lit->u_values[i], 1, f); break;
                    case 3: gl.Uniform3fv(lit->u_values[i], 1, f); break;
                    default: gl.Uniform4fv(lit->u_values[i], 1, f);
                }
            }
        }
        if (material->kind == Kind::Toon) {
            const bool own_shade = material->shadecolor.size() == 3;
            GLfloat shade[3];
            for (int c = 0; c < 3; c++)
                shade[c] = own_shade ? (GLfloat)(material->shadecolor[c] / 255.0) : color[c] * 0.5f;
            gl.Uniform4f(lit->u_toon, (GLfloat)material->steps, (GLfloat)material->edge, (GLfloat)material->rim,
                         (GLfloat)material->highlight);
            gl.Uniform3f(lit->u_toon_shade, shade[0], shade[1], shade[2]);
            gl.Uniform3f(lit->u_toon_rim, (GLfloat)(material->rimcolor[0] / 255.0), (GLfloat)(material->rimcolor[1] / 255.0),
                         (GLfloat)(material->rimcolor[2] / 255.0));
            // The highlight reaches up to 45 degrees between the normal and the middle of light and camera.
            gl.Uniform4f(lit->u_toon_spot, (GLfloat)(material->highlightcolor[0] / 255.0),
                         (GLfloat)(material->highlightcolor[1] / 255.0), (GLfloat)(material->highlightcolor[2] / 255.0),
                         (GLfloat)std::cos(material->highlightsize * 0.78539816339744831));
            const double up = std::sqrt(world[4] * world[4] + world[5] * world[5] + world[6] * world[6]);
            const bool band = material->highlightband && up > 0;
            gl.Uniform4f(lit->u_toon_up, band ? (GLfloat)(world[4] / up) : 0.0f, band ? (GLfloat)(world[5] / up) : 1.0f,
                         band ? (GLfloat)(world[6] / up) : 0.0f, band ? 1.0f : 0.0f);
        }
        for (int slot = 1; slot < kMapSlots; slot++) {
            if (!bound[slot]) continue;
            gl.Uniform1i(lit->u_sampler[slot], slot);
            gl.Uniform4f(lit->u_uv[slot], uv[slot][0], uv[slot][1], uv[slot][2], uv[slot][3]);
        }
        u_map = lit->u_sampler[ColorMap]; u_map_uv = lit->u_uv[ColorMap]; u_alpha = lit->u_alpha;
        u_instanced = lit->u_instanced;
        u_blend = lit->u_blend;
        u_fog = lit->u_fog; u_fog_color = lit->u_fog_color; u_depth_row = lit->u_depth_row;
        u_color = lit->u_color;
    } else {
        gl.UniformMatrix4fv(g_context.u_mvp, 1, GL_FALSE, mvp_f);
        gl.UniformMatrix3fv(g_context.u_normal_matrix, 1, GL_FALSE, normal_f);
        gl.UniformMatrix3fv(g_context.u_world_normal_matrix, 1, GL_FALSE, world_normal_f);
        gl.Uniform1i(g_context.u_mode, shader_mode);
        gl.Uniform1i(g_context.u_has_map, bound[ColorMap] ? 1 : 0);
    }
    if (bound[ColorMap]) {
        gl.Uniform1i(u_map, 0);
        gl.Uniform4f(u_map_uv, uv[0][0], uv[0][1], uv[0][2], uv[0][3]);
    }
    gl.Uniform3f(u_color, color[0], color[1], color[2]);
    gl.Uniform4f(u_alpha, see_through ? (GLfloat)material->opacity : 1.0f, see_through ? 1.0f : 0.0f,
                 surface ? std::max(g_cut, (GLfloat)material->alphatest) : 0.0f, (GLfloat)material->opacity);
    gl.Uniform1f(u_blend, see_through ? (GLfloat)material->blend : 0.0f);
    gl.Uniform4f(u_fog, foggy ? (GLfloat)g_fog.mode : 0.0f, g_fog.from, g_fog.to, g_fog.density);
    gl.Uniform3f(u_fog_color, g_fog.color[0], g_fog.color[1], g_fog.color[2]);
    gl.Uniform4f(u_depth_row, depth_row[0], depth_row[1], depth_row[2], depth_row[3]);

    GpuGeometry& g = gpu_geometry(mesh.geometry, *geometry);
    if (g.vertex_count == 0) return;
    use_morph(lit ? lit->morph : g_context.morph, handle, mesh, *geometry);
    if (side == 1) glCullFace(GL_FRONT);
    if (side == 2) glDisable(GL_CULL_FACE);
    // A see-through mesh with "sortfaces" and no skin or mixed morph targets draws its triangles farthest first.
    bool sorts = see_through && mesh.sortfaces && mode == View::Materials && mesh.instances.empty() && mesh.bones.empty();
    if (sorts && !geometry->morphs.empty()) {
        std::vector<double> mixed;
        sorts = !morph_weights(mesh, *geometry, mixed);
    }
    const int64_t copies = draw_copies(u_instanced, handle, mesh, g, sorts ? depth_row : nullptr);
    if (side == 1) glCullFace(GL_BACK);
    if (side == 2) glEnable(GL_CULL_FACE);
    if (copies == 0) return;
    g_stats.draw_calls++;
    g_stats.triangles += (int64_t)(g.vertex_count / 3) * copies;
}

// The most a smoothed normal is made longer where faces meet in a sharp edge or a tip.
const double kLongestOutlineNormal = 3.0;

// For each corner of the triangles the smoothed normal and the weight of the
// line: the mean of the normals of all vertices at the same place, so the
// line does not open where a shape has an edge. A place whose normals cancel
// each other keeps the normal of each vertex.
std::vector<float> outline_data(const Object& geometry, const Shape& shape) {
    const size_t n = shape.positions.size() / 3;
    struct Place { uint32_t bits[3]; uint32_t vertex; };
    std::vector<Place> places(n);
    for (size_t v = 0; v < n; v++) {
        for (int axis = 0; axis < 3; axis++) {
            const float f = (float)shape.positions[v * 3 + axis] + 0.0f;
            std::memcpy(&places[v].bits[axis], &f, sizeof(f));
        }
        places[v].vertex = (uint32_t)v;
    }
    std::sort(places.begin(), places.end(), [](const Place& a, const Place& b) {
        for (int axis = 0; axis < 3; axis++)
            if (a.bits[axis] != b.bits[axis]) return a.bits[axis] < b.bits[axis];
        return a.vertex < b.vertex;
    });
    std::vector<float> smooth(n * 3);
    for (size_t from = 0; from < n;) {
        size_t to = from + 1;
        while (to < n && places[to].bits[0] == places[from].bits[0] && places[to].bits[1] == places[from].bits[1] &&
               places[to].bits[2] == places[from].bits[2])
            to++;
        double sum[3] = {0, 0, 0};
        for (size_t i = from; i < to; i++)
            for (int axis = 0; axis < 3; axis++) sum[axis] += shape.normals[(size_t)places[i].vertex * 3 + axis];
        const double len = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        const bool usable = len > 1e-6 && std::isfinite(len);
        // Where faces meet in an edge the mean leans away from each of them:
        // it is made longer by as much, so each face still moves out by a full width.
        double leaning = 0;
        for (size_t i = from; usable && i < to; i++) {
            const float* own = &shape.normals[(size_t)places[i].vertex * 3];
            const double own_len = std::sqrt((double)own[0] * own[0] + (double)own[1] * own[1] + (double)own[2] * own[2]);
            if (own_len > 0) leaning += (sum[0] * own[0] + sum[1] * own[1] + sum[2] * own[2]) / (len * own_len);
        }
        leaning /= (double)(to - from);
        const double longer = usable ? 1.0 / std::max(leaning, 1.0 / kLongestOutlineNormal) : 1.0;
        for (size_t i = from; i < to; i++) {
            const size_t v = places[i].vertex;
            for (int axis = 0; axis < 3; axis++)
                smooth[v * 3 + axis] = usable ? (float)(sum[axis] / len * longer) : shape.normals[v * 3 + axis];
        }
        from = to;
    }
    const bool weighted = geometry.kind == Kind::Geometry && geometry.outlineweights.size() == n;
    std::vector<float> out;
    out.reserve(shape.indices.size() * 4);
    for (uint32_t i : shape.indices) {
        out.insert(out.end(), &smooth[(size_t)i * 3], &smooth[(size_t)i * 3] + 3);
        out.push_back(weighted ? (float)geometry.outlineweights[i] : 1.0f);
    }
    return out;
}

const GLuint kOutlineAttribute = 15;

// Gives a geometry on the GPU its buffer for the line, once for each of its revisions.
void outline_buffer(GpuGeometry& g, const Object& geometry) {
    if (g.outline_vbo != 0) return;
    const std::vector<float> data = outline_data(geometry, shape_of(geometry));
    gl.BindVertexArray(g.vao);
    gl.GenBuffers(1, &g.outline_vbo);
    gl.BindBuffer(GL_ARRAY_BUFFER, g.outline_vbo);
    gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
    gl.VertexAttribPointer(kOutlineAttribute, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (const void*)0);
    gl.EnableVertexAttribArray(kOutlineAttribute);
}

OutlineProgram& outline_program(const char* fn) {
    OutlineProgram& p = g_context.outline;
    if (p.id != 0) return p;
    const std::string variant = "#define OUTLINE 1\n";
    const GLuint id = link_program(variant + kVertexShader, variant + kFragmentShader, fn);
    p.id = id;
    #define AT(field, name) p.field = gl.GetUniformLocation(id, name);
    AT(u_mvp, "uMvp") AT(u_normal_matrix, "uNormalMatrix") AT(u_mode, "uMode") AT(u_color, "uColor") AT(u_map, "uMap")
    AT(u_has_map, "uHasMap") AT(u_map_uv, "uMapUv") AT(u_alpha, "uAlpha") AT(u_fog, "uFog") AT(u_fog_color, "uFogColor")
    AT(u_depth_row, "uDepthRow") AT(u_instanced, "uInstanced") AT(u_blend, "uBlend") AT(u_projection, "uProjection")
    AT(u_outline, "uOutline")
    AT(morph.u_morph, "uMorph") AT(morph.u_targets, "uMorphTargets") AT(morph.u_map, "uMorphMap")
    AT(morph.u_skin, "uSkin") AT(morph.u_skin_map, "uSkinMap")
    #undef AT
    return p;
}

// Draws the line around a mesh into a picture of `width` x `height` pixels:
// the faces its material does not show from the front, each vertex moved
// outwards on the screen, in one colour, without light, with the fog. The
// alpha test of the material cuts the line as it cuts the surface.
void draw_outline(int64_t handle, const Object& mesh, const double world[16], const double view[16],
                  const double projection[16], int width, int height) {
    const Object* geometry = find(mesh.geometry);
    const Object* material = find(mesh.material);
    if (!geometry || !material || width < 1 || height < 1) return;
    for (int i = 0; i < 16; i++)
        if (!std::isfinite(world[i])) return;

    double model_view[16], mvp[16], inverse[16];
    mat4_multiply(model_view, view, world);
    if (!mat4_invert(inverse, model_view)) return;
    mat4_multiply(mvp, projection, model_view);
    GLfloat mvp_f[16], projection_f[16], normal_f[9];
    for (int i = 0; i < 16; i++) {
        mvp_f[i] = (GLfloat)mvp[i];
        projection_f[i] = (GLfloat)projection[i];
    }
    for (int col = 0; col < 3; col++)
        for (int row = 0; row < 3; row++) normal_f[col*3 + row] = (GLfloat)inverse[row*4 + col];
    const double det = world[0] * (world[5]*world[10] - world[9]*world[6])
                     - world[4] * (world[1]*world[10] - world[9]*world[2])
                     + world[8] * (world[1]*world[6]  - world[5]*world[2]);
    front_face(det < 0);

    OutlineProgram& p = outline_program(g_drawing_fn);
    use_program(p.id);
    gl.UniformMatrix4fv(p.u_mvp, 1, GL_FALSE, mvp_f);
    gl.UniformMatrix4fv(p.u_projection, 1, GL_FALSE, projection_f);
    gl.UniformMatrix3fv(p.u_normal_matrix, 1, GL_FALSE, normal_f);
    gl.Uniform4f(p.u_outline, (GLfloat)mesh.outline, (GLfloat)(width * 0.5), (GLfloat)(height * 0.5), 0);
    gl.Uniform1i(p.u_mode, 0);
    use_morph(p.morph, handle, mesh, *geometry);
    gl.Uniform3f(p.u_color, (GLfloat)(mesh.outlinecolor[0] / 255.0), (GLfloat)(mesh.outlinecolor[1] / 255.0),
                 (GLfloat)(mesh.outlinecolor[2] / 255.0));
    bool cut = false;
    if (material->alphatest > 0 && material->kind != Kind::Normal) {
        const Lookup look = lookup_of(*material, ColorMap);
        if (!look.nothing() && material->triplanar == 0) {
            gl.ActiveTexture(GL_TEXTURE0);
            GpuTexture& texture = gpu_texture(look);
            texture.last_frame = g_frame;
            if (texture.id) {
                glBindTexture(GL_TEXTURE_2D, texture.id);
                gl.BindSampler(0, sampler_of(look, texture));
                gl.Uniform1i(p.u_map, 0);
                gl.Uniform4f(p.u_map_uv, (GLfloat)look.repeat[0], (GLfloat)look.repeat[1], (GLfloat)look.offset[0],
                             (GLfloat)look.offset[1]);
                cut = true;
            }
        }
        gl.Uniform4f(p.u_alpha, 1.0f, 0.0f, (GLfloat)material->alphatest, (GLfloat)material->opacity);
    } else {
        gl.Uniform4f(p.u_alpha, 1.0f, 0.0f, 0.0f, 1.0f);
    }
    gl.Uniform1i(p.u_has_map, cut ? 1 : 0);
    gl.Uniform1f(p.u_blend, 0.0f);
    gl.Uniform4f(p.u_fog, (GLfloat)g_fog.mode, g_fog.from, g_fog.to, g_fog.density);
    gl.Uniform3f(p.u_fog_color, g_fog.color[0], g_fog.color[1], g_fog.color[2]);
    gl.Uniform4f(p.u_depth_row, -(GLfloat)model_view[2], -(GLfloat)model_view[6], -(GLfloat)model_view[10],
                 -(GLfloat)model_view[14]);

    GpuGeometry& g = gpu_geometry(mesh.geometry, *geometry);
    if (g.vertex_count == 0) return;
    outline_buffer(g, *geometry);
    // A material that shows its back faces draws them at the depth of the
    // line: there the line is pushed behind them.
    const bool behind = material->side != 0;
    glCullFace(GL_FRONT);
    if (behind) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset((GLfloat)mesh.outline + 1.0f, 2.0f);
    }
    const int64_t copies = draw_copies(p.u_instanced, handle, mesh, g);
    if (behind) glDisable(GL_POLYGON_OFFSET_FILL);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    if (copies == 0) return;
    g_stats.draw_calls++;
    g_stats.triangles += (int64_t)(g.vertex_count / 3) * copies;
}

struct Visit {
    int64_t handle;
    double world[16];
};

void push3(std::vector<GLfloat>& into, const double v[3], double times = 1) {
    for (int i = 0; i < 3; i++) into.push_back((GLfloat)(v[i] * times));
}

// from - to with length 1, or `otherwise` when the two are the same place.
void unit_between(const double from[3], const double to[3], const double otherwise[3], double out[3]) {
    for (int i = 0; i < 3; i++) out[i] = from[i] - to[i];
    const double len = std::sqrt(out[0]*out[0] + out[1]*out[1] + out[2]*out[2]);
    for (int i = 0; i < 3; i++) out[i] = len > 0 && std::isfinite(len) ? out[i] / len : otherwise[i];
}

// The number of the depth picture a light gets in this drawing, or -1.
GLfloat ask_shadow(int64_t handle, const Object& o, const double place[3], const double to_light[3], bool spot,
                   bool around = false) {
    if (!o.castshadow || !g_shadows_wanted) return -1.0f;
    if ((int)g_asks.size() >= kMostShadows) {
        if (g_stats.warnings.size() >= kMostWarnings) g_stats.warning_count++;
        else warn(label_of(handle) + ": more than " + std::to_string(kMostShadows) + " lights cast shadows, this one shines without");
        return -1.0f;
    }
    ShadowAsk ask;
    for (int i = 0; i < 3; i++) { ask.eye[i] = place[i]; ask.to_light[i] = to_light[i]; }
    ask.spot = spot;
    ask.angle = o.angle;
    ask.far_plane = (spot || around) && o.distance > 0 ? o.distance : o.shadowfar;
    ask.box = o.shadowbox;
    ask.bias = o.shadowbias;
    ask.soft = o.shadowsoft;
    ask.size = (int)o.shadowsize;
    if (spot || around) ask.light = o.lightsize / 2.0;
    else ask.light = std::tan(o.lightangle * 3.14159265358979323846 / 360.0);
    if (!(ask.light > 0) || !std::isfinite(ask.light)) ask.light = 0;
    ask.around = around;
    if (!spot && !around) {
        ask.cascades = std::max(1, std::min(kMostCascades, (int)o.cascades));
        ask.split = o.cascadesplit;
    }
    g_asks_around = g_asks_around || around;
    g_asks_cascades = g_asks_cascades || ask.cascades > 1;
    g_asks_sized = g_asks_sized || ask.light > 0;
    g_asks.push_back(ask);
    return (GLfloat)(g_asks.size() - 1);
}

void take_light(int64_t handle, const Object& o, const double world[16]) {
    for (int i = 0; i < 16; i++) {
        if (std::isfinite(world[i])) continue;
        if (g_stats.warnings.size() >= kMostWarnings) { g_stats.warning_count++; return; }
        warn(label_of(handle) + ": the transform is not finite, the light is left out");
        return;
    }
    Lights& l = g_lights;
    const double* place = &world[12];
    const double shine = o.intensity / 255.0;
    const double up[3] = {0, 1, 0}, down[3] = {0, -1, 0};
    auto full = [&](const std::vector<GLfloat>& colors, int most, const char* what) {
        if ((int)colors.size() / 3 < most) return false;
        if (g_stats.warnings.size() >= kMostWarnings) { g_stats.warning_count++; return true; }
        warn(label_of(handle) + ": more than " + std::to_string(most) + " " + what + " lights, left out");
        return true;
    };
    const double range[3] = {o.distance, o.decay, o.mindistance};
    switch (o.kind) {
        case Kind::Ambient:
            for (int i = 0; i < 3; i++) l.ambient[i] += (GLfloat)(o.color[i] * shine);
            break;
        case Kind::Hemisphere:
            if (full(l.hemi_sky, kMostHemisphere, "hemisphere")) return;
            push3(l.hemi_sky, o.color, shine);
            push3(l.hemi_ground, o.groundcolor, shine);
            break;
        case Kind::Directional: {
            if (full(l.dir_color, kMostDirectional, "directional")) return;
            double to_light[3];
            unit_between(place, o.target, up, to_light);
            push3(l.dir_to_light, to_light);
            push3(l.dir_color, o.color, shine);
            l.dir_shadow.push_back(ask_shadow(handle, o, place, to_light, false));
            break;
        }
        case Kind::Point:
            if (full(l.point_color, kMostPoint, "point")) return;
            push3(l.point_place, place);
            push3(l.point_color, o.color, shine);
            for (double r : range) l.point_range.push_back((GLfloat)r);
            l.point_shadow.push_back(ask_shadow(handle, o, place, up, false, true));
            break;
        case Kind::Spot: {
            if (full(l.spot_color, kMostSpot, "spot")) return;
            double along[3];
            unit_between(o.target, place, down, along);
            push3(l.spot_place, place);
            push3(l.spot_along, along);
            push3(l.spot_color, o.color, shine);
            {
                const double to_light[3] = {-along[0], -along[1], -along[2]};
                l.spot_shadow.push_back(ask_shadow(handle, o, place, to_light, true));
            }
            for (double r : range) l.spot_range.push_back((GLfloat)r);
            const double degree = 3.14159265358979323846 / 180.0;
            l.spot_cone.push_back((GLfloat)std::cos(o.angle * degree));
            l.spot_cone.push_back((GLfloat)std::cos(o.angle * (1 - o.penumbra) * degree));
            break;
        }
        default:
            return;
    }
    g_stats.lights++;
}

// The visible lights of the tree `root` hangs in, in the order of the tree,
// and where the camera is.
void collect_lights(int64_t root, const double view[16], const double projection[16]) {
    g_lights = Lights();
    g_asks.clear();
    g_asks_around = false;
    g_asks_cascades = false;
    g_asks_sized = false;
    std::memcpy(g_seen, view, sizeof(double) * 16);
    std::memcpy(g_seen + 16, projection, sizeof(double) * 16);
    g_fog = Fog();
    g_lights.serial = ++g_light_serial;
    g_stats.lights = 0;

    double eye[16];
    if (mat4_invert(eye, view)) {
        const bool flat = projection[15] == 1.0 && projection[11] == 0.0;
        for (int i = 0; i < 3; i++) g_camera[i] = (GLfloat)eye[(flat ? 8 : 12) + i];
        g_camera[3] = flat ? 0.0f : 1.0f;
    }

    int64_t top = root;
    for (int level = 0; level < 100000; level++) {
        const Object* o = find(top);
        if (!o || o->parent == 0 || !find(o->parent)) break;
        top = o->parent;
    }
    g_env = EnvironmentUse();
    if (!find(top)) return;
    const Object* scene = find(top);
    if (scene->kind == Kind::Scene && g_shadows_wanted) use_environment(top, *scene);
    if (scene->kind == Kind::Scene && scene->fog != 0) {
        if (scene->fog == 1 && (!std::isfinite(scene->fognear) || !std::isfinite(scene->fogfar) ||
                                !(scene->fogfar > scene->fognear)))
            fail(g_drawing_fn, "linear fog needs a \"fogfar\" above \"fognear\"");
        g_fog.mode = scene->fog;
        for (int i = 0; i < 3; i++) g_fog.color[i] = (GLfloat)(scene->fogcolor[i] / 255.0);
        g_fog.from = (GLfloat)scene->fognear;
        g_fog.to = (GLfloat)scene->fogfar;
        g_fog.density = (GLfloat)scene->fogdensity;
    }
    std::vector<Visit> pending;
    {
        Visit first;
        first.handle = top;
        world_matrix(top, first.world);
        pending.push_back(first);
    }
    while (!pending.empty()) {
        Visit at = pending.back();
        pending.pop_back();
        const Object* node = find(at.handle);
        if (!node || (!node->visible && !g_preload_lights)) continue;
        if (is_light(node->kind)) take_light(at.handle, *node, at.world);
        for (size_t i = node->children.size(); i-- > 0;) {
            const Object* child = find(node->children[i]);
            if (!child) continue;
            Visit next;
            next.handle = node->children[i];
            double local[16];
            local_matrix(*child, local);
            mat4_multiply(next.world, at.world, local);
            pending.push_back(next);
        }
    }
}

void clear_to(const double background[3], View mode) {
    if (mode == View::Overdraw) glClearColor(0, 0, 0, 1);
    else glClearColor((GLfloat)(background[0] / 255.0), (GLfloat)(background[1] / 255.0),
                      (GLfloat)(background[2] / 255.0), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

// A mesh on its way to the picture.
struct Item {
    int64_t handle = 0;
    double world[16];
    double depth = 0;  // from the camera along the direction it looks
    bool see_through = false;
};

// The six sides of what the camera sees, each as a plane that points inwards.
void view_planes(const double view[16], const double projection[16], double planes[6][4]) {
    double m[16];
    mat4_multiply(m, projection, view);
    for (int side = 0; side < 6; side++) {
        const int row = side / 2;
        const double sign = side % 2 == 0 ? 1.0 : -1.0;
        double* p = planes[side];
        for (int col = 0; col < 4; col++) p[col] = m[col * 4 + 3] + sign * m[col * 4 + row];
        const double len = std::sqrt(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
        if (len > 0 && std::isfinite(len)) for (int col = 0; col < 4; col++) p[col] /= len;
    }
}

// true when the sphere around the mesh lies wholly outside one of the planes.
bool outside_view(int64_t handle, const Object& mesh, const double world[16], const double planes[6][4]) {
    const Object* geometry = find(mesh.geometry);
    if (g_preload) return false;
    if (!mesh.frustumculled || !geometry || !find(mesh.material)) return false;
    const Shape& shape = shape_of(*geometry);
    if (!shape.has_bounds) return false;
    double sphere[4] = {shape.sphere[0], shape.sphere[1], shape.sphere[2], shape.sphere[3]};
    double lo[3], hi[3];
    // around all instances, or around the mix of the morph targets
    if (instance_box(mesh, mesh.geometry, *geometry, lo, hi, handle) || skin_bounds(handle, mesh, *geometry, lo, hi) ||
        mixed_bounds(mesh, *geometry, lo, hi)) {
        double across = 0;
        for (int axis = 0; axis < 3; axis++) {
            sphere[axis] = (lo[axis] + hi[axis]) * 0.5;
            across += (hi[axis] - lo[axis]) * (hi[axis] - lo[axis]);
        }
        sphere[3] = std::sqrt(across) * 0.5;
    }
    double centre[3], largest = 0;
    for (int row = 0; row < 3; row++)
        centre[row] = world[row] * sphere[0] + world[4 + row] * sphere[1] +
                      world[8 + row] * sphere[2] + world[12 + row];
    for (int col = 0; col < 3; col++) {
        const double* axis = &world[col * 4];
        largest = std::max(largest, std::sqrt(axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2]));
    }
    const double radius = sphere[3] * largest;
    if (!std::isfinite(radius) || !std::isfinite(centre[0]) || !std::isfinite(centre[1]) || !std::isfinite(centre[2]))
        return false;
    for (int side = 0; side < 6; side++) {
        const double* p = planes[side];
        if (p[0]*centre[0] + p[1]*centre[1] + p[2]*centre[2] + p[3] < -radius) return true;
    }
    return false;
}

void look_from(double view[16], const double eye[3], const double from[3], const double up[3]);

// The depth picture number `at` in the size asked for, bound as the framebuffer.
void bind_shadow_target(int at, int width, int height) {
    ShadowTarget& t = g_context.shadow[at];
    if (t.width != width || t.height != height) {
        if (t.texture) glDeleteTextures(1, &t.texture);
        if (t.framebuffer) gl.DeleteFramebuffers(1, &t.framebuffer);
        t.tint_depth = 0;
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kMapSlots + at));
        glGenTextures(1, &t.texture);
        glBindTexture(GL_TEXTURE_2D, t.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        gl.GenFramebuffers(1, &t.framebuffer);
        gl.BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t.texture, 0);
#ifndef __EMSCRIPTEN__
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
#endif
        t.width = width;
        t.height = height;
        gl.ActiveTexture(GL_TEXTURE0);
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
}

// The colour a see-through caster leaves of the light behind it: its colour,
// times the map, let through by what its opacity does not cover; 1 minus the
// depth in alpha, for the nearest caster to keep the largest.
const char* kTintFragment =
    "in vec2 vUv;\n"
    "in vec3 vTint;\n"
    "uniform vec3 uColor;\n"
    "uniform sampler2D uMap;\n"
    "uniform int uHasMap;\n"
    "uniform vec4 uMapUv;\n"
    "uniform vec4 uAlpha;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    vec3 base = uColor * vTint;\n"
    "    float alpha = uAlpha.x;\n"
    "    float cover = uAlpha.w;\n"
    "    if (uHasMap == 1) {\n"
    "        vec4 texel = texture(uMap, vUv * uMapUv.xy + uMapUv.zw);\n"
    "        base *= texel.rgb;\n"
    "        cover *= texel.a;\n"
    "        alpha *= texel.a;\n"
    "    }\n"
    "    if (cover < uAlpha.z) discard;\n"
    "    fragColor = vec4(mix(vec3(1.0), clamp(base, 0.0, 1.0), clamp(alpha, 0.0, 1.0)), 1.0 - gl_FragCoord.z);\n"
    "}\n";

// Whether see-through casters can draw colour pictures in this context: it
// needs kTintUnit + kMostShadows texture units, a colour picture of half
// floats with a depth picture to draw into, and the program.
bool tint_ready() {
    Context& c = g_context;
    if (c.tint_ready != 0) return c.tint_ready > 0;
    c.tint_ready = -1;
    GLint units = 0, combined = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &combined);
    if (units < kTintUnit + kMostShadows || combined < kTintUnit + kMostShadows) {
        c.tint_why_not = "the GL context has " + std::to_string(units) + " texture units, coloured shadows need " +
                         std::to_string(kTintUnit + kMostShadows);
        return false;
    }
    GLint framebuffer_before = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer_before);
    GLuint color = 0, depth = 0, framebuffer = 0;
    glGenTextures(1, &color);
    glBindTexture(GL_TEXTURE_2D, color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 4, 4, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    glGenTextures(1, &depth);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 4, 4, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl.GenFramebuffers(1, &framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    const bool complete = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)framebuffer_before);
    gl.DeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &color);
    glDeleteTextures(1, &depth);
    if (!complete) {
        c.tint_why_not = "the GL context cannot draw into a picture of half floats";
        return false;
    }
    TintProgram& p = c.tint_program;
    try {
        p.id = link_program(kVertexShader, kTintFragment, g_drawing_fn);
    } catch (...) {
        c.tint_why_not = "the program for coloured shadows does not build in this GL context";
        return false;
    }
    p.u_mvp = gl.GetUniformLocation(p.id, "uMvp");
    p.u_color = gl.GetUniformLocation(p.id, "uColor");
    p.u_map = gl.GetUniformLocation(p.id, "uMap");
    p.u_has_map = gl.GetUniformLocation(p.id, "uHasMap");
    p.u_map_uv = gl.GetUniformLocation(p.id, "uMapUv");
    p.u_alpha = gl.GetUniformLocation(p.id, "uAlpha");
    p.u_instanced = gl.GetUniformLocation(p.id, "uInstanced");
    p.morph.u_morph = gl.GetUniformLocation(p.id, "uMorph");
    p.morph.u_targets = gl.GetUniformLocation(p.id, "uMorphTargets");
    p.morph.u_map = gl.GetUniformLocation(p.id, "uMorphMap");
    p.morph.u_skin = gl.GetUniformLocation(p.id, "uSkin");
    p.morph.u_skin_map = gl.GetUniformLocation(p.id, "uSkinMap");
    c.tint_ready = 1;
    return true;
}

// The colour picture of depth picture number `at`, bound as the framebuffer,
// with that depth picture as its depth.
void bind_tint_target(int at) {
    ShadowTarget& t = g_context.shadow[at];
    if (!t.tint || t.tint_depth != t.texture) {
        if (t.tint) glDeleteTextures(1, &t.tint);
        if (t.tint_framebuffer) gl.DeleteFramebuffers(1, &t.tint_framebuffer);
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kTintUnit + at));
        glGenTextures(1, &t.tint);
        glBindTexture(GL_TEXTURE_2D, t.tint);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, t.width, t.height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl.GenFramebuffers(1, &t.tint_framebuffer);
        gl.BindFramebuffer(GL_FRAMEBUFFER, t.tint_framebuffer);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tint, 0);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t.texture, 0);
        t.tint_depth = t.texture;
        gl.ActiveTexture(GL_TEXTURE0);
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, t.tint_framebuffer);
}

// The boxes of a light with cascades for the camera of the drawing.
struct CascadeFit {
    double turn[16];                       // world to the light's space, around the origin of the world
    double projection[kMostCascades][16];  // the light's space to the box of each cascade
    double ends[kMostCascades];            // the distance from the camera at which each ends
    double bias[kMostCascades];            // the bias as a part of the depth of each box
    double near_plane = 0;
    int count = 0;
};

// Fits the cascades of `ask` to what the camera sees, each into a picture of
// `tile` pixels a side. A box is as wide as a sphere around its stretch of the
// view, with a radius rounded up to a step, and its middle lies on a whole
// pixel of its picture. count stays 0 when the camera has no stretch to cover.
void fit_cascades(const ShadowAsk& ask, int tile, CascadeFit& fit) {
    const double* view = g_seen;
    const double* projection = g_seen + 16;
    const double origin[3] = {0, 0, 0}, up_y[3] = {0, 1, 0}, up_z[3] = {0, 0, 1};
    look_from(fit.turn, origin, ask.to_light, std::fabs(ask.to_light[1]) > 0.99 ? up_z : up_y);
    fit.count = 0;
    double unproject[16], to_world[16];
    if (!mat4_invert(unproject, projection) || !mat4_invert(to_world, view)) return;
    // The corners of what the camera sees, in its own space: near and far.
    double near_corner[4][3], far_corner[4][3];
    for (int corner = 0; corner < 4; corner++) {
        const double x = corner & 1 ? 1.0 : -1.0, y = corner & 2 ? 1.0 : -1.0;
        for (int end = 0; end < 2; end++) {
            const double z = end ? 1.0 : -1.0;
            double p[4];
            for (int row = 0; row < 4; row++)
                p[row] = unproject[row] * x + unproject[4 + row] * y + unproject[8 + row] * z + unproject[12 + row];
            double* out = end ? far_corner[corner] : near_corner[corner];
            for (int i = 0; i < 3; i++) {
                out[i] = p[i] / p[3];
                if (!std::isfinite(out[i])) return;
            }
        }
    }
    const double near_plane = -near_corner[0][2], far_plane = -far_corner[0][2];
    if (!(far_plane > near_plane)) return;
    const double reach = std::min(ask.far_plane, far_plane);
    if (!(reach > near_plane)) return;
    fit.near_plane = near_plane;
    double before = near_plane, start = near_plane;
    for (int k = 0; k < ask.cascades; k++) {
        const double part = (k + 1.0) / ask.cascades;
        const double even = near_plane + (reach - near_plane) * part;
        const double ratio = near_plane > 0 ? near_plane * std::pow(reach / near_plane, part) : even;
        const double end = k + 1 == ask.cascades ? reach : ask.split * ratio + (1 - ask.split) * even;
        double corners[8][3], centre[3] = {0, 0, 0};
        for (int corner = 0; corner < 4; corner++) {
            for (int side = 0; side < 2; side++) {
                const double t = ((side ? end : start) - near_plane) / (far_plane - near_plane);
                for (int i = 0; i < 3; i++) {
                    const double at = near_corner[corner][i] + (far_corner[corner][i] - near_corner[corner][i]) * t;
                    corners[corner * 2 + side][i] = at;
                    centre[i] += at / 8.0;
                }
            }
        }
        double radius = 0;
        for (const double* c : corners) {
            const double d[3] = {c[0] - centre[0], c[1] - centre[1], c[2] - centre[2]};
            radius = std::max(radius, std::sqrt(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]));
        }
        if (!(radius > 0) || !std::isfinite(radius)) return;
        const double step = std::pow(2.0, std::floor(std::log2(radius))) / 16.0;
        radius = std::ceil(radius / step) * step;
        double world[3], lit[3];
        for (int row = 0; row < 3; row++)
            world[row] = to_world[row] * centre[0] + to_world[4 + row] * centre[1] + to_world[8 + row] * centre[2] +
                         to_world[12 + row];
        for (int row = 0; row < 3; row++)
            lit[row] = fit.turn[row] * world[0] + fit.turn[4 + row] * world[1] + fit.turn[8 + row] * world[2];
        const double pixel = 2.0 * radius / tile;
        lit[0] = std::floor(lit[0] / pixel + 0.5) * pixel;
        lit[1] = std::floor(lit[1] / pixel + 0.5) * pixel;
        if (!std::isfinite(lit[0]) || !std::isfinite(lit[1]) || !std::isfinite(lit[2])) return;
        // The box reaches from the far side of the sphere to far_plane in front of it, towards the light.
        const double deep = 2.0 * radius + ask.far_plane;
        const double lowest = lit[2] - radius;
        double* p = fit.projection[k];
        for (int i = 0; i < 16; i++) p[i] = 0;
        p[0] = 1.0 / radius;
        p[5] = 1.0 / radius;
        p[10] = -2.0 / deep;
        p[12] = -lit[0] / radius;
        p[13] = -lit[1] / radius;
        p[14] = 2.0 * lowest / deep + 1.0;
        p[15] = 1.0;
        fit.ends[k] = end;
        fit.bias[k] = ask.bias * 2.0 * radius / deep;
        fit.count = k + 1;
        // The next cascade begins where this one starts to fade into it.
        start = end - (end - before) * 0.1;
        before = end;
    }
}

// Draws what each casting light sees into its depth picture, once for a
// drawing and tree, and binds the pictures behind the slots of the maps.
void make_shadows(int64_t root) {
    const int count = (int)g_asks.size();
    if (count == 0) {
        g_shadows.count = 0;
        g_shadows.tinted = false;
        return;
    }
    int64_t top = root;
    for (int level = 0; level < 100000; level++) {
        const Object* o = find(top);
        if (!o || o->parent == 0 || !find(o->parent)) break;
        top = o->parent;
    }
    // Cascades are fitted to the camera, so another camera makes them anew.
    const bool other_camera = g_asks_cascades && std::memcmp(g_shadows.seen, g_seen, sizeof(g_seen)) != 0;
    if (g_shadows.frame != g_frame || g_shadows.top != top || g_shadows.count != count || other_camera) {
        // see: a see-through caster, which colours the light instead of keeping it back.
        struct Caster { const Object* geometry; int64_t handle; const Object* mesh; int64_t node; double world[16];
                        bool see = false; };
        std::vector<Caster> casters;
        bool any_see = false;
        std::vector<Visit> pending;
        if (find(top)) {
            Visit first;
            first.handle = top;
            world_matrix(top, first.world);
            pending.push_back(first);
        }
        while (!pending.empty()) {
            Visit at = pending.back();
            pending.pop_back();
            const Object* node = find(at.handle);
            if (!node || (!node->visible && !g_preload)) continue;
            if (node->kind == Kind::Mesh && node->castshadow && find(node->geometry) && find(node->material)) {
                bool finite = true;
                for (double v : at.world) finite = finite && std::isfinite(v);
                if (finite) {
                    Caster c;
                    c.geometry = find(node->geometry);
                    c.handle = node->geometry;
                    c.mesh = node;
                    c.node = at.handle;
                    std::memcpy(c.world, at.world, sizeof(c.world));
                    const Object* paint = find(node->material);
                    c.see = paint->kind != Kind::Normal && (paint->transparent || paint->blend != 0);
                    any_see = any_see || c.see;
                    casters.push_back(c);
                }
            }
            for (size_t i = node->children.size(); i-- > 0;) {
                const Object* child = find(node->children[i]);
                if (!child) continue;
                Visit next;
                next.handle = node->children[i];
                double local[16];
                local_matrix(*child, local);
                mat4_multiply(next.world, at.world, local);
                pending.push_back(next);
            }
        }

        const bool tinted = any_see && tint_ready();
        if (any_see && !tinted) {
            for (Caster& c : casters) c.see = false;
            if (g_stats.warnings.size() >= kMostWarnings) g_stats.warning_count++;
            else warn("see-through casters throw full shadows: " + g_context.tint_why_not);
        }
        GLint framebuffer_before = 0, viewport_before[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer_before);
        glGetIntegerv(GL_VIEWPORT, viewport_before);
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.5f, 4.0f);
        gl.UseProgram(g_context.program);
        g_program_in_use = 0;
        gl.Uniform1i(g_context.u_mode, 0);
        gl.Uniform1i(g_context.u_has_map, 0);
        // The casters one view of a light sees, into the viewport that is set.
        auto draw_casters = [&](const double view[16], const double projection[16], const double both[16]) {
            double planes[6][4];
            view_planes(view, projection, planes);
            for (const Caster& c : casters) {
                if (c.see || outside_view(c.node, *c.mesh, c.world, planes)) continue;
                GpuGeometry& g = gpu_geometry(c.handle, *c.geometry);
                if (g.vertex_count == 0) continue;
                double mvp[16];
                mat4_multiply(mvp, both, c.world);
                GLfloat mvp_f[16];
                for (int i = 0; i < 16; i++) mvp_f[i] = (GLfloat)mvp[i];
                gl.UniformMatrix4fv(g_context.u_mvp, 1, GL_FALSE, mvp_f);
                // A caster with an alpha test throws the shadow of what the test leaves.
                const Object* cover = find(c.mesh->material);
                bool cut = false;
                if (cover && cover->alphatest > 0 && cover->kind != Kind::Normal) {
                    const Lookup look = lookup_of(*cover, ColorMap);
                    GLfloat seen = 1.0f;
                    if (!look.nothing() && cover->triplanar == 0) {
                        gl.ActiveTexture(GL_TEXTURE0);
                        GpuTexture& texture = gpu_texture(look);
                        texture.last_frame = g_frame;
                        if (texture.id) {
                            glBindTexture(GL_TEXTURE_2D, texture.id);
                            gl.BindSampler(0, sampler_of(look, texture));
                            gl.Uniform1i(g_context.u_map, 0);
                            gl.Uniform4f(g_context.u_map_uv, (GLfloat)look.repeat[0], (GLfloat)look.repeat[1],
                                         (GLfloat)look.offset[0], (GLfloat)look.offset[1]);
                            cut = true;
                        }
                    }
                    gl.Uniform4f(g_context.u_alpha, seen, 0.0f, (GLfloat)cover->alphatest, (GLfloat)cover->opacity);
                } else {
                    gl.Uniform4f(g_context.u_alpha, 1.0f, 0.0f, 0.0f, 1.0f);
                }
                gl.Uniform1i(g_context.u_has_map, cut ? 1 : 0);
                use_morph(g_context.morph, c.node, *c.mesh, *c.geometry);
                if (draw_copies(g_context.u_instanced, c.node, *c.mesh, g) > 0) g_stats.shadow_calls++;
            }
        };
        // The colour picture of light `at` made white and as far as it goes, before its first view.
        auto clear_tint = [&](int at) {
            if (!tinted) return;
            GLfloat clear_before[4] = {0, 0, 0, 0};
            glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_before);
            bind_tint_target(at);
            glClearColor(1.0f, 1.0f, 1.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glClearColor(clear_before[0], clear_before[1], clear_before[2], clear_before[3]);
            gl.BindFramebuffer(GL_FRAMEBUFFER, g_context.shadow[at].framebuffer);
        };
        // The see-through casters one view of light `at` sees, into its colour
        // picture behind the depths of the other casters, each multiplying
        // the colour that is there.
        auto draw_filters = [&](int at, const double view[16], const double projection[16], const double both[16]) {
            if (!tinted) return;
            bind_tint_target(at);
            TintProgram& tp = g_context.tint_program;
            gl.UseProgram(tp.id);
            glDepthMask(GL_FALSE);
            glEnable(GL_BLEND);
            gl.BlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
            gl.BlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ONE, GL_ONE);
            double planes[6][4];
            view_planes(view, projection, planes);
            for (const Caster& c : casters) {
                if (!c.see || outside_view(c.node, *c.mesh, c.world, planes)) continue;
                GpuGeometry& g = gpu_geometry(c.handle, *c.geometry);
                if (g.vertex_count == 0) continue;
                double mvp[16];
                mat4_multiply(mvp, both, c.world);
                GLfloat mvp_f[16];
                for (int i = 0; i < 16; i++) mvp_f[i] = (GLfloat)mvp[i];
                gl.UniformMatrix4fv(tp.u_mvp, 1, GL_FALSE, mvp_f);
                const Object* paint = find(c.mesh->material);
                bool mapped = false;
                const Lookup look = lookup_of(*paint, ColorMap);
                if (!look.nothing() && paint->triplanar == 0) {
                    gl.ActiveTexture(GL_TEXTURE0);
                    GpuTexture& texture = gpu_texture(look);
                    texture.last_frame = g_frame;
                    if (texture.id) {
                        glBindTexture(GL_TEXTURE_2D, texture.id);
                        gl.BindSampler(0, sampler_of(look, texture));
                        gl.Uniform1i(tp.u_map, 0);
                        gl.Uniform4f(tp.u_map_uv, (GLfloat)look.repeat[0], (GLfloat)look.repeat[1],
                                     (GLfloat)look.offset[0], (GLfloat)look.offset[1]);
                        mapped = true;
                    }
                }
                gl.Uniform1i(tp.u_has_map, mapped ? 1 : 0);
                gl.Uniform3f(tp.u_color, (GLfloat)(paint->color[0] / 255.0), (GLfloat)(paint->color[1] / 255.0),
                             (GLfloat)(paint->color[2] / 255.0));
                gl.Uniform4f(tp.u_alpha, (GLfloat)paint->opacity, 1.0f, (GLfloat)paint->alphatest,
                             (GLfloat)paint->opacity);
                use_morph(tp.morph, c.node, *c.mesh, *c.geometry);
                if (draw_copies(tp.u_instanced, c.node, *c.mesh, g) > 0) g_stats.shadow_calls++;
            }
            gl.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glDisable(GL_BLEND);
            glDepthMask(GL_TRUE);
            gl.UseProgram(g_context.program);
            gl.BindFramebuffer(GL_FRAMEBUFFER, g_context.shadow[at].framebuffer);
        };
        GLint most_side = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &most_side);
        const int most_picture = std::max(192, std::min(kMostShadowPicture, (int)most_side));
        for (int i = 0; i < 4; i++) g_shadows.cascade_view[i] = (GLfloat)-g_seen[i * 4 + 2];
        for (int at = 0; at < count; at++) {
            const ShadowAsk& ask = g_asks[at];
            for (int i = 0; i < 4; i++) g_shadows.cascade_how[at * 4 + i] = 0.0f;
            GLfloat* sized = &g_shadows.light[at * 12];
            for (int i = 0; i < 12; i++) sized[i] = 0.0f;
            sized[0] = (GLfloat)ask.light;
            sized[1] = (GLfloat)kMostSizePixels;
            sized[2] = (GLfloat)ask.soft;
            for (int i = 0; i < 3; i++) sized[8 + i] = (GLfloat)(ask.spot || ask.around ? ask.eye[i] : ask.to_light[i]);
            // A cone keeps the depth d of a distance as B / (2 d - 1 + A) from the light,
            // with A and B from its projection; a box keeps it as a part of its length.
            auto cone_depths = [&](const double projection[16]) {
                sized[4] = 0.0f;
                sized[5] = (GLfloat)projection[14];
                sized[6] = 2.0f;
                sized[7] = (GLfloat)(projection[10] - 1.0);
            };
            GLfloat* boxes = &g_shadows.cascade_box[at * kMostCascades * 8];
            for (int i = 0; i < kMostCascades * 8; i++) boxes[i] = 0.0f;
            if (ask.around) {
                // Six faces, each a little wider than 90 degrees: the rim around
                // what the face is asked for holds what the soft edge reads.
                const int face = std::min(ask.size, most_picture / 3);
                // A light with a size widens the rim by the most its edge grows.
                const double rim = std::min(ask.soft + (ask.light > 0 ? kMostSizePixels : 0.0) + 1.5, face / 4.0);
                const double fills = (face - 2.0 * rim) / face;
                const double near_plane = ask.far_plane / 1000.0;
                double projection[16] = {0};
                projection[0] = fills;
                projection[5] = fills;
                projection[10] = -(ask.far_plane + near_plane) / (ask.far_plane - near_plane);
                projection[11] = -1.0;
                projection[14] = -2.0 * ask.far_plane * near_plane / (ask.far_plane - near_plane);
                bind_shadow_target(at, face * 3, face * 2);
                glViewport(0, 0, face * 3, face * 2);
                glClear(GL_DEPTH_BUFFER_BIT);
                clear_tint(at);
                // right, up and forward of the faces +x, -x, +y, -y, +z, -z
                static const double kFaces[6][3][3] = {
                    {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}},  {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}},
                    {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},  {{1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
                    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},   {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}}};
                for (int f = 0; f < 6; f++) {
                    double view[16] = {0}, both[16];
                    for (int row = 0; row < 3; row++) {
                        const double sign = row == 2 ? -1.0 : 1.0;
                        double moved = 0;
                        for (int col = 0; col < 3; col++) {
                            view[col * 4 + row] = sign * kFaces[f][row][col];
                            moved += sign * kFaces[f][row][col] * ask.eye[col];
                        }
                        view[12 + row] = -moved;
                    }
                    view[15] = 1;
                    mat4_multiply(both, projection, view);
                    glViewport((f % 3) * face, (f / 3) * face, face, face);
                    draw_casters(view, projection, both);
                    draw_filters(at, view, projection, both);
                    g_stats.shadow_maps++;
                }
                GLfloat* m = &g_shadows.matrix[at * 16];
                for (int i = 0; i < 16; i++) m[i] = 0.0f;
                m[0] = (GLfloat)projection[10];
                m[1] = (GLfloat)projection[14];
                m[2] = (GLfloat)fills;
                m[4] = (GLfloat)(ask.soft / (face * 3.0));
                m[5] = (GLfloat)(ask.soft / (face * 2.0));
                m[6] = (GLfloat)(0.5 / (face * 3.0));
                m[7] = (GLfloat)(0.5 / (face * 2.0));
                g_shadows.params[at * 3] = (GLfloat)ask.bias;
                g_shadows.params[at * 3 + 1] = 0.0f;
                g_shadows.params[at * 3 + 2] = (GLfloat)(-0.5 * projection[14] * ask.far_plane);
                sized[1] = (GLfloat)std::max(0.0, rim - 1.5 - ask.soft);
                sized[3] = (GLfloat)(0.5 * fills * face);
                sized[11] = (GLfloat)(1.0 / face);
                cone_depths(projection);
                continue;
            }
            if (ask.cascades > 1) {
                const int tile = std::min(ask.size, most_picture / 2);
                const int rows = ask.cascades > 2 ? 2 : 1;
                bind_shadow_target(at, tile * 2, tile * rows);
                glViewport(0, 0, tile * 2, tile * rows);
                glClear(GL_DEPTH_BUFFER_BIT);
                clear_tint(at);
                CascadeFit fit;
                fit_cascades(ask, tile, fit);
                // A cascade that was not fitted ends before anything the camera sees.
                for (int k = 0; k < kMostCascades; k++) boxes[k * 8 + 3] = -1e30f;
                for (int k = 0; k < fit.count; k++) {
                    const double* p = fit.projection[k];
                    double both[16];
                    mat4_multiply(both, p, fit.turn);
                    glViewport((k % 2) * tile, (k / 2) * tile, tile, tile);
                    draw_casters(fit.turn, p, both);
                    draw_filters(at, fit.turn, p, both);
                    boxes[k * 8] = (GLfloat)p[0];
                    boxes[k * 8 + 1] = (GLfloat)p[5];
                    boxes[k * 8 + 2] = (GLfloat)p[10];
                    boxes[k * 8 + 3] = (GLfloat)fit.ends[k];
                    boxes[k * 8 + 4] = (GLfloat)p[12];
                    boxes[k * 8 + 5] = (GLfloat)p[13];
                    boxes[k * 8 + 6] = (GLfloat)p[14];
                    boxes[k * 8 + 7] = (GLfloat)fit.bias[k];
                    g_stats.shadow_maps++;
                }
                for (int i = 0; i < 16; i++) g_shadows.matrix[at * 16 + i] = (GLfloat)fit.turn[i];
                g_shadows.params[at * 3] = (GLfloat)ask.bias;
                g_shadows.params[at * 3 + 1] = (GLfloat)(ask.soft / tile);
                g_shadows.params[at * 3 + 2] = 0.0f;
                g_shadows.cascade_how[at * 4] = (GLfloat)ask.cascades;
                g_shadows.cascade_how[at * 4 + 1] = (GLfloat)fit.near_plane;
                g_shadows.cascade_how[at * 4 + 3] = (GLfloat)(1.0 / tile);
                sized[11] = (GLfloat)(1.0 / tile);
                continue;
            }
            const double up_y[3] = {0, 1, 0}, up_z[3] = {0, 0, 1};
            double view[16], projection[16] = {0}, both[16];
            look_from(view, ask.eye, ask.to_light, std::fabs(ask.to_light[1]) > 0.99 ? up_z : up_y);
            if (ask.spot) {
                const double degree = 3.14159265358979323846 / 180.0;
                const double reach = 1.0 / std::tan(std::min(ask.angle, 85.0) * degree);
                const double near_plane = ask.far_plane / 1000.0;
                projection[0] = reach;
                projection[5] = reach;
                projection[10] = -(ask.far_plane + near_plane) / (ask.far_plane - near_plane);
                projection[11] = -1.0;
                projection[14] = -2.0 * ask.far_plane * near_plane / (ask.far_plane - near_plane);
            } else {
                projection[0] = 1.0 / ask.box;
                projection[5] = 1.0 / ask.box;
                projection[10] = -2.0 / ask.far_plane;
                projection[14] = -1.0;
                projection[15] = 1.0;
            }
            mat4_multiply(both, projection, view);
            bind_shadow_target(at, ask.size, ask.size);
            glViewport(0, 0, ask.size, ask.size);
            glClear(GL_DEPTH_BUFFER_BIT);
            clear_tint(at);
            draw_casters(view, projection, both);
            draw_filters(at, view, projection, both);
            for (int i = 0; i < 16; i++) g_shadows.matrix[at * 16 + i] = (GLfloat)both[i];
            g_shadows.params[at * 3] = (GLfloat)ask.bias;
            g_shadows.params[at * 3 + 1] = (GLfloat)(ask.soft / ask.size);
            // A cone keeps its depths unevenly: the bias, a part of the reach, is
            // turned into a depth at the distance of the place that asks.
            g_shadows.params[at * 3 + 2] =
                ask.spot ? (GLfloat)(-0.5 * projection[14] * ask.far_plane) : 0.0f;
            sized[11] = (GLfloat)(1.0 / ask.size);
            if (ask.spot) {
                sized[3] = (GLfloat)(0.5 * projection[0] * ask.size);
                cone_depths(projection);
            } else {
                sized[3] = (GLfloat)(0.5 * ask.size / ask.box);
                sized[4] = (GLfloat)ask.far_plane;
                sized[7] = 1.0f;
            }
            g_stats.shadow_maps++;
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)framebuffer_before);
        glViewport(viewport_before[0], viewport_before[1], viewport_before[2], viewport_before[3]);
        g_shadows.count = count;
        g_shadows.tinted = tinted;
        g_shadows.frame = g_frame;
        g_shadows.top = top;
        std::memcpy(g_shadows.seen, g_seen, sizeof(g_seen));
    }
    for (int at = 0; at < count; at++) {
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kMapSlots + at));
        glBindTexture(GL_TEXTURE_2D, g_context.shadow[at].texture);
        gl.BindSampler((GLuint)(kMapSlots + at), 0);
        if (g_shadows.tinted) {
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kTintUnit + at));
            glBindTexture(GL_TEXTURE_2D, g_context.shadow[at].tint);
            gl.BindSampler((GLuint)(kTintUnit + at), 0);
        }
        if (!g_asks_sized) continue;
        // The same picture read as depths, for the search of a light with a size.
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kDepthUnit + at));
        glBindTexture(GL_TEXTURE_2D, g_context.shadow[at].texture);
        gl.BindSampler((GLuint)(kDepthUnit + at), depth_sampler());
    }
    gl.ActiveTexture(GL_TEXTURE0);
}

const char* kParticleVertex =
    "layout(location = 0) in vec4 aBorn;\n"
    "layout(location = 1) in vec4 aGo;\n"
    "layout(location = 2) in vec4 aTurn;\n"
    "uniform mat4 uWorld;\n"
    "uniform mat4 uView;\n"
    "uniform mat4 uProj;\n"
    "uniform vec4 uNow;\n"
    "uniform vec4 uGravity;\n"
    "uniform vec4 uMove;\n"
    "uniform vec4 uTurn;\n"
    "out vec2 vUv;\n"
    "out float vShare;\n"
    "out float vDepth;\n"
    // E and G of the flight at the age a: what the start velocity and gravity
    // are multiplied with; a short series where drag * a is small.
    "vec2 slowed(float a) {\n"
    "    float k = uMove.x;\n"
    "    if (k <= 0.0) return vec2(a, 0.5 * a * a);\n"
    "    float x = k * a;\n"
    "    if (x < 0.1) {\n"
    "        float e = 1.0 - x * (1.0 / 2.0 - x * (1.0 / 6.0 - x * (1.0 / 24.0 - x * (1.0 / 120.0 - x / 720.0))));\n"
    "        float g = 1.0 / 2.0 - x * (1.0 / 6.0 - x * (1.0 / 24.0 - x * (1.0 / 120.0 - x * (1.0 / 720.0 - x / 5040.0))));\n"
    "        return vec2(a * e, a * a * g);\n"
    "    }\n"
    "    float e = (1.0 - exp(-x)) / k;\n"
    "    return vec2(e, (a - e) / k);\n"
    "}\n"
    // The age at which the flight, of world height y0 and upward speed vy at
    // birth, comes down onto the floor before `life`, or -1. The height turns
    // at most once; on its falling part Newton steps from the side where the
    // curve bends away converge without overshooting.
    "float landingAge(float y0, float vy, float life) {\n"
    "    float k = uMove.x;\n"
    "    float g = uGravity.y;\n"
    "    float f = uMove.y;\n"
    "    float bend = g - k * vy;\n"
    "    float lo = 0.0;\n"
    "    float hi = life;\n"
    "    float r = g != 0.0 ? k * vy / g : 0.0;\n"
    "    float top = g == 0.0 ? 0.0 : abs(r) < 0.001 ? -vy / g * (1.0 + r * (0.5 + r / 3.0)) : log(1.0 - r) / k;\n"
    "    if (bend < 0.0) {\n"
    "        if (vy > 0.0) {\n"
    "            if (g >= 0.0) return -1.0;\n"
    "            lo = top;\n"
    "        }\n"
    "    } else if (bend > 0.0) {\n"
    "        if (vy >= 0.0) return -1.0;\n"
    "        if (g > 0.0) hi = min(hi, top);\n"
    "    } else if (vy >= 0.0) {\n"
    "        return -1.0;\n"
    "    }\n"
    "    if (!(lo < hi)) return -1.0;\n"
    "    vec2 s = slowed(lo);\n"
    "    if (y0 + vy * s.x + g * s.y < f) return -1.0;\n"
    // Born on the floor and going down from the start: it lies from its birth.
    "    if (lo == 0.0 && y0 - f <= 1e-6 * max(1.0, abs(f)) && (vy < 0.0 || (vy == 0.0 && g < 0.0))) return 0.0;\n"
    "    s = slowed(hi);\n"
    "    if (y0 + vy * s.x + g * s.y > f) return -1.0;\n"
    "    float a = bend < 0.0 ? hi : lo;\n"
    "    for (int i = 0; i < 40; i++) {\n"
    "        s = slowed(a);\n"
    "        float fall = vy * exp(-k * a) + g * s.x;\n"
    "        if (!(fall < 0.0)) break;\n"
    "        float next = clamp(a - (y0 + vy * s.x + g * s.y - f) / fall, lo, hi);\n"
    "        if (next == a) break;\n"
    "        a = next;\n"
    "    }\n"
    "    return a;\n"
    "}\n"
    "uint mixBits(uint x) {\n"
    "    x ^= x >> 16;\n"
    "    x *= 0x7FEB352Du;\n"
    "    x ^= x >> 15;\n"
    "    x *= 0x846CA68Bu;\n"
    "    x ^= x >> 16;\n"
    "    return x;\n"
    "}\n"
    // The wander at the age a: per axis two sines of their own phase, 0 at birth.
    "vec3 drift(float a) {\n"
    "    uint key = floatBitsToUint(aTurn.w) ^ (floatBitsToUint(aTurn.z) * 0x9E3779B9u);\n"
    "    float w1 = 6.2831853 * uTurn.w * a;\n"
    "    float w2 = 1.618 * w1;\n"
    "    vec3 d = vec3(0.0);\n"
    "    for (int j = 0; j < 3; j++) {\n"
    "        float p = 6.2831853 * float(mixBits(key + uint(2 * j)) >> 8u) / 16777216.0;\n"
    "        float q = 6.2831853 * float(mixBits(key + uint(2 * j + 1)) >> 8u) / 16777216.0;\n"
    "        d[j] = sin(w1 + p) - sin(p) + sin(w2 + q) - sin(q);\n"
    "    }\n"
    "    return d * (0.25 * uMove.w);\n"
    "}\n"
    "void main() {\n"
    "    float age = uNow.x - aBorn.w;\n"
    "    vUv = vec2(0.0);\n"
    "    vShare = 0.0;\n"
    "    vDepth = 0.0;\n"
    "    if (aGo.w <= 0.0 || age < 0.0 || age >= aGo.w) {\n"
    "        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    int id = gl_VertexID;\n"
    "    vec2 corner = vec2((id == 1 || id == 2 || id == 4) ? 1.0 : 0.0, (id == 2 || id == 4 || id == 5) ? 1.0 : 0.0);\n"
    "    vShare = age / aGo.w;\n"
    "    float flown = age;\n"
    "    bool lies = false;\n"
    "    if (uMove.z > 0.5) {\n"
    "        float landed = landingAge((uWorld * vec4(aBorn.xyz, 1.0)).y, (uWorld * vec4(aGo.xyz, 0.0)).y, aGo.w);\n"
    "        if (landed >= 0.0 && age >= landed) {\n"
    "            lies = true;\n"
    "            flown = landed;\n"
    "        }\n"
    "    }\n"
    "    vec2 s = slowed(flown);\n"
    "    vec4 place = uWorld * vec4(aBorn.xyz + aGo.xyz * s.x, 1.0);\n"
    "    place.xyz += uGravity.xyz * s.y;\n"
    "    if (uMove.w > 0.0 && uTurn.w > 0.0) place.xyz += drift(flown);\n"
    "    vec2 side = (corner - 0.5) * mix(uNow.y, uNow.z, vShare);\n"
    "    if (uTurn.x != 0.0 || uTurn.y != 0.0 || uTurn.z != 0.0) {\n"
    "        float angle = 6.2831853 * uTurn.y * aTurn.x + uTurn.x * (1.0 - 2.0 * uTurn.y * aTurn.y) * flown;\n"
    "        if (uTurn.z != 0.0 && !lies)\n"
    "            side.x *= cos(6.2831853 * uTurn.y * aTurn.z + uTurn.z * (1.0 - uTurn.y * aTurn.w) * flown);\n"
    "        float c = cos(angle);\n"
    "        float n = sin(angle);\n"
    "        side = vec2(side.x * c - side.y * n, side.x * n + side.y * c);\n"
    "    }\n"
    "    if (lies) {\n"
    "        place.y = uMove.y;\n"
    "        place.xyz += vec3(side.x, 0.0, -side.y);\n"
    "    }\n"
    "    vec4 seen = uView * place;\n"
    "    if (!lies) seen.xy += side;\n"
    "    vDepth = -seen.z;\n"
    "    vUv = corner;\n"
    "    gl_Position = uProj * seen;\n"
    "}\n";

// uHow: 1 with a picture, the most a channel shows, 1 for additive.
const char* kParticleFragment =
    "in vec2 vUv;\n"
    "in float vShare;\n"
    "in float vDepth;\n"
    "uniform vec4 uFrom;\n"
    "uniform vec4 uTo;\n"
    "uniform vec4 uHow;\n"
    "uniform vec4 uFog;\n"
    "uniform vec4 uFogColor;\n"
    "uniform sampler2D uMap;\n"
    "out vec4 fragColor;\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    "void main() {\n"
    "    vec4 c = mix(uFrom, uTo, vShare);\n"
    "    if (uHow.x > 0.5) c *= texture(uMap, vUv);\n"
    "    vec3 shown = min(c.rgb, vec3(uHow.y));\n"
    "    float fog = fogShare(vDepth);\n"
    "    if (uHow.z > 0.5) fragColor = vec4(shown * (c.a * (1.0 - fog)), 1.0);\n"
    "    else fragColor = vec4(mix(shown, uFogColor.rgb, fog), c.a);\n"
    "}\n";

const int64_t kMostInEmitter = 200000, kMostParticles = 1000000;
const int kParticleFloats = 12;

uint64_t mixed(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// The number `which` (0 to 6) of the particle `number` of an emitter with `seed`, from 0 up to 1.
double drawn(uint64_t seed, uint64_t number, uint64_t which) {
    const uint64_t x = mixed(mixed(seed) ^ mixed(number * 8u + which + 0x51ull));
    return (double)(x >> 11) * (1.0 / 9007199254740992.0);
}

// The number `which` (0 to 3) of the second set of a particle, for turning:
// 24 bits, so that a float holds it exactly.
float drawn_turn(uint64_t seed, uint64_t number, uint64_t which) {
    const uint64_t x = mixed(mixed(seed ^ 0xD1B54A32D192ED03ull) ^ mixed(number * 4u + which + 0x2Bull));
    return (float)(x >> 40) * (1.0f / 16777216.0f);
}

double life_of(const Object& e, uint64_t number) {
    return e.life * (1.0 - e.lifespread * drawn((uint64_t)e.seed, number, 3));
}

// What a particle is born with: its place, the time of its birth after
// "start", its velocity, its life and its four numbers for turning.
void particle_record(const Object& e, uint64_t number, double born, float out[kParticleFloats]) {
    const uint64_t seed = (uint64_t)e.seed;
    const double two_pi = 6.283185307179586;
    const double speed = std::sqrt(e.velocity[0] * e.velocity[0] + e.velocity[1] * e.velocity[1] +
                                   e.velocity[2] * e.velocity[2]);
    double w[3] = {0, 1, 0};
    if (speed > 0) for (int i = 0; i < 3; i++) w[i] = e.velocity[i] / speed;
    const double a[3] = {std::fabs(w[0]) < 0.9 ? 1.0 : 0.0, std::fabs(w[0]) < 0.9 ? 0.0 : 1.0, 0.0};
    double u[3] = {a[1] * w[2] - a[2] * w[1], a[2] * w[0] - a[0] * w[2], a[0] * w[1] - a[1] * w[0]};
    const double u_long = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    for (double& c : u) c /= u_long;
    const double t[3] = {w[1] * u[2] - w[2] * u[1], w[2] * u[0] - w[0] * u[2], w[0] * u[1] - w[1] * u[0]};
    const double cos_most = std::cos(e.spread * two_pi / 360.0);
    const double cos_off = 1.0 - drawn(seed, number, 0) * (1.0 - cos_most);
    const double sin_off = std::sqrt(std::max(0.0, 1.0 - cos_off * cos_off));
    const double around = two_pi * drawn(seed, number, 1);
    const double fast = speed * (1.0 - e.speedspread * drawn(seed, number, 2));
    const double far_out = e.emit_radius * std::cbrt(drawn(seed, number, 4));
    const double up = 1.0 - 2.0 * drawn(seed, number, 5);
    const double flat = std::sqrt(std::max(0.0, 1.0 - up * up));
    const double turn = two_pi * drawn(seed, number, 6);
    out[0] = (float)(far_out * flat * std::cos(turn));
    out[1] = (float)(far_out * up);
    out[2] = (float)(far_out * flat * std::sin(turn));
    out[3] = (float)born;
    for (int i = 0; i < 3; i++)
        out[4 + i] = (float)(fast * (w[i] * cos_off + (u[i] * std::cos(around) + t[i] * std::sin(around)) * sin_off));
    out[7] = (float)life_of(e, number);
    for (int i = 0; i < 4; i++) out[8 + i] = drawn_turn(seed, number, (uint64_t)i);
}

void particle_program(const char* fn) {
    ParticleProgram& p = g_context.particles;
    if (p.id) return;
    p.id = link_program(kParticleVertex, kParticleFragment, fn);
    p.u_world = gl.GetUniformLocation(p.id, "uWorld");
    p.u_view = gl.GetUniformLocation(p.id, "uView");
    p.u_proj = gl.GetUniformLocation(p.id, "uProj");
    p.u_now = gl.GetUniformLocation(p.id, "uNow");
    p.u_gravity = gl.GetUniformLocation(p.id, "uGravity");
    p.u_move = gl.GetUniformLocation(p.id, "uMove");
    p.u_turn = gl.GetUniformLocation(p.id, "uTurn");
    p.u_from = gl.GetUniformLocation(p.id, "uFrom");
    p.u_to = gl.GetUniformLocation(p.id, "uTo");
    p.u_how = gl.GetUniformLocation(p.id, "uHow");
    p.u_fog = gl.GetUniformLocation(p.id, "uFog");
    p.u_fog_color = gl.GetUniformLocation(p.id, "uFogColor");
    p.u_map = gl.GetUniformLocation(p.id, "uMap");
}

// Writes the records of the stream particles first to last into their slots.
void fill_stream(const Object& e, const GpuEmitter& g, int64_t first, int64_t last) {
    if (last < first) return;
    const int64_t burst = (int64_t)e.burst;
    std::vector<float> rows;
    int64_t k = first;
    while (k <= last) {
        const int64_t slot = k % g.stream_slots;
        const int64_t run = std::min(last - k + 1, g.stream_slots - slot);
        rows.resize((size_t)run * kParticleFloats);
        for (int64_t i = 0; i < run; i++)
            particle_record(e, (uint64_t)(burst + k + i), (double)(k + i) / e.rate, rows.data() + (size_t)i * kParticleFloats);
        gl.BufferSubData(GL_ARRAY_BUFFER, (BufferSize)((burst + slot) * kParticleFloats * (int64_t)sizeof(float)),
                         (BufferSize)(rows.size() * sizeof(float)), rows.data());
        k += run;
    }
}

// Draws the particles an emitter has alive at the clock's time.
void draw_emitter(int64_t handle, const Object& e, const double world[16], const double view[16],
                  const double projection[16]) {
    const double now = clock_now() - e.start;
    const double longest = e.duration > 0 ? std::min(e.life, e.duration) : e.life;
    const int64_t burst = (int64_t)e.burst;
    if ((double)burst + e.rate * longest > (double)kMostInEmitter) {
        warn(label_of(handle) + ": more than " + std::to_string(kMostInEmitter) + " particles alive at once, not drawn");
        return;
    }
    if (g_stats.particles >= kMostParticles) {
        warn(label_of(handle) + ": the drawing has " + std::to_string(kMostParticles) + " particles, this emitter is left out");
        return;
    }
    if ((!(now >= 0) || !std::isfinite(now)) && !g_preload) return;

    // The stream particles that can be alive: born after now - life, up to now.
    int64_t first = 0, last = -1;
    if (e.rate > 0 && now * e.rate < 9.0e15 && now * e.rate > -9.0e15) {
        last = (int64_t)std::floor(now * e.rate);
        if (e.duration > 0) last = std::min(last, (int64_t)std::ceil(e.duration * e.rate) - 1);
        first = std::max<int64_t>(0, (int64_t)std::floor((now - e.life) * e.rate) + 1);
    }
    const bool burst_alive = burst > 0 && now < e.life;
    int64_t alive = 0;
    if (e.lifespread > 0) {
        if (burst_alive)
            for (int64_t j = 0; j < burst; j++) alive += now < life_of(e, (uint64_t)j) ? 1 : 0;
        for (int64_t k = first; k <= last; k++)
            alive += now - (double)k / e.rate < life_of(e, (uint64_t)(burst + k)) ? 1 : 0;
    } else {
        alive = (burst_alive ? burst : 0) + std::max<int64_t>(0, last - first + 1);
    }
    if (alive == 0 && !g_preload) return;

    GpuEmitter& g = g_context.emitters[handle];
    const std::vector<double> made_for = {e.seed, e.rate, e.burst, e.duration, e.life, e.lifespread, e.emit_radius,
                                          e.velocity[0], e.velocity[1], e.velocity[2], e.spread, e.speedspread};
    const int64_t stream_slots = e.rate > 0 ? (int64_t)std::floor(e.rate * longest) + 2 : 0;
    if (!g.vao) {
        gl.GenVertexArrays(1, &g.vao);
        gl.GenBuffers(1, &g.buffer);
        gl.BindVertexArray(g.vao);
        gl.BindBuffer(GL_ARRAY_BUFFER, g.buffer);
        const GLsizei stride = (GLsizei)(kParticleFloats * sizeof(float));
        for (GLuint at = 0; at < 3; at++) {
            gl.EnableVertexAttribArray(at);
            gl.VertexAttribPointer(at, 4, GL_FLOAT, GL_FALSE, stride, (const void*)(size_t)(at * 4 * sizeof(float)));
            gl.VertexAttribDivisor(at, 1);
        }
    }
    gl.BindVertexArray(g.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, g.buffer);
    if (g.made_for != made_for) {
        g.made_for = made_for;
        g.stream_slots = stream_slots;
        g.slots = burst + stream_slots;
        const std::vector<float> nothing((size_t)g.slots * kParticleFloats, 0.0f);
        gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(nothing.size() * sizeof(float)), nothing.data(), GL_DYNAMIC_DRAW);
        if (burst > 0) {
            std::vector<float> rows((size_t)burst * kParticleFloats);
            for (int64_t j = 0; j < burst; j++) particle_record(e, (uint64_t)j, 0.0, rows.data() + (size_t)j * kParticleFloats);
            gl.BufferSubData(GL_ARRAY_BUFFER, 0, (BufferSize)(rows.size() * sizeof(float)), rows.data());
        }
        g.first = 0;
        g.last = -1;
    }
    if (last >= first) {
        if (g.last < g.first || first > g.last || last < g.first) {
            fill_stream(e, g, first, last);
        } else {
            fill_stream(e, g, g.last + 1, last);
            fill_stream(e, g, first, g.first - 1);
        }
        g.first = first;
        g.last = last;
    }

    particle_program(g_drawing_fn);
    const ParticleProgram& p = g_context.particles;
    gl.UseProgram(p.id);
    g_program_in_use = 0;
    GLfloat world_f[16], view_f[16], projection_f[16];
    for (int i = 0; i < 16; i++) {
        world_f[i] = (GLfloat)world[i];
        view_f[i] = (GLfloat)view[i];
        projection_f[i] = (GLfloat)projection[i];
    }
    gl.UniformMatrix4fv(p.u_world, 1, GL_FALSE, world_f);
    gl.UniformMatrix4fv(p.u_view, 1, GL_FALSE, view_f);
    gl.UniformMatrix4fv(p.u_proj, 1, GL_FALSE, projection_f);
    gl.Uniform4f(p.u_now, (GLfloat)now, (GLfloat)e.size, (GLfloat)e.sizeend, 0);
    gl.Uniform4f(p.u_gravity, (GLfloat)e.gravity[0], (GLfloat)e.gravity[1], (GLfloat)e.gravity[2], 0);
    const double radians = 3.141592653589793 / 180.0;
    gl.Uniform4f(p.u_move, (GLfloat)e.drag, (GLfloat)e.floor_height, e.landing ? 1.0f : 0.0f, (GLfloat)e.wander);
    gl.Uniform4f(p.u_turn, (GLfloat)(e.spin * radians), (GLfloat)e.spinspread, (GLfloat)(e.flutter * radians),
                 (GLfloat)e.wanderspeed);
    const double bright = e.intensity / 255.0;
    gl.Uniform4f(p.u_from, (GLfloat)(e.color[0] * bright), (GLfloat)(e.color[1] * bright), (GLfloat)(e.color[2] * bright),
                 (GLfloat)e.opacity);
    gl.Uniform4f(p.u_to, (GLfloat)(e.colorend[0] * bright), (GLfloat)(e.colorend[1] * bright),
                 (GLfloat)(e.colorend[2] * bright), (GLfloat)e.opacityend);
    gl.Uniform4f(p.u_fog, (GLfloat)g_fog.mode, g_fog.from, g_fog.to, g_fog.density);
    gl.Uniform4f(p.u_fog_color, g_fog.color[0], g_fog.color[1], g_fog.color[2], 0);
    bool has_map = false;
    gl.ActiveTexture(GL_TEXTURE0);
    if (!e.maps[0].path.empty()) {
        Lookup look;
        look.file = e.maps[0].path;
        look.wraps = look.wrapt = 1;
        GpuTexture& texture = gpu_texture(look);
        texture.last_frame = g_frame;
        if (texture.id) {
            glBindTexture(GL_TEXTURE_2D, texture.id);
            gl.BindSampler(0, sampler_of(look, texture));
            gl.Uniform1i(p.u_map, 0);
            has_map = true;
        } else {
            warn(label_of(handle) + ": cannot load the map " + look.file + " (" + texture.why_not + "), drawn filled");
        }
    }
    gl.Uniform4f(p.u_how, has_map ? 1.0f : 0.0f, g_most, e.additive ? 1.0f : 0.0f, 0);
    if (e.additive) glBlendFunc(GL_ONE, GL_ONE);
    else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // Lying squares are pulled a few depth steps nearer than a ground at the floor.
    if (e.landing) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.0f, -4.0f);
    }
    gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)g.slots);
    if (e.landing) {
        glPolygonOffset(0.0f, 0.0f);
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    if (has_map) gl.BindSampler(0, 0);
    g_stats.particles += alive;
    g_stats.draw_calls++;
    g_stats.triangles += alive * 2;
}

// ── labels ───────────────────────────────────────────────────────────

const char* kLabelVertex =
    "layout(location = 0) in vec4 aBox;\n"
    "layout(location = 1) in vec4 aCell;\n"
    "uniform mat4 uModelView;\n"
    "uniform mat4 uProj;\n"
    "uniform vec4 uHow;\n"
    "uniform vec4 uAtlas;\n"
    "out vec2 vUv;\n"
    "out vec2 vTexel;\n"
    "out float vDepth;\n"
    "void main() {\n"
    "    int id = gl_VertexID;\n"
    "    vec2 corner = vec2((id == 1 || id == 2 || id == 4) ? 1.0 : 0.0, (id == 2 || id == 4 || id == 5) ? 1.0 : 0.0);\n"
    "    vec2 p = mix(aBox.xy, aBox.zw, corner) * uHow.yz;\n"
    "    vec4 seen;\n"
    "    if (uHow.x > 0.5) {\n"
    "        seen = uModelView * vec4(0.0, 0.0, 0.0, 1.0);\n"
    "        seen.xy += p;\n"
    "    } else {\n"
    "        seen = uModelView * vec4(p, 0.0, 1.0);\n"
    "    }\n"
    "    vDepth = -seen.z;\n"
    "    vTexel = mix(aCell.xy, aCell.zw, corner);\n"
    "    vUv = vTexel / uAtlas.xy;\n"
    "    gl_Position = uProj * seen;\n"
    "}\n";

// uAtlas: width and height of the atlas, the distances a byte spans in its pixels.
// The coverage runs from 0 to 1 across one pixel of the drawing at the outline.
const char* kLabelFragment =
    "in vec2 vUv;\n"
    "in vec2 vTexel;\n"
    "in float vDepth;\n"
    "uniform sampler2D uMap;\n"
    "uniform vec4 uAtlas;\n"
    "uniform vec4 uColor;\n"
    "uniform vec4 uFog;\n"
    "uniform vec4 uFogColor;\n"
    "out vec4 fragColor;\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    "void main() {\n"
    "    float inside = (texture(uMap, vUv).r - 0.5) * uAtlas.z;\n"
    "    float per = max(0.5 * (length(dFdx(vTexel)) + length(dFdy(vTexel))), 1e-4);\n"
    "    float a = uColor.a * clamp(inside / per + 0.5, 0.0, 1.0);\n"
    "    if (a <= 0.0) discard;\n"
    "    fragColor = vec4(mix(uColor.rgb, uFogColor.rgb, fogShare(vDepth)), a);\n"
    "}\n";

const int kAtlasStart = 512, kAtlasMost = 4096;
// A glyph larger than this many em on a side gets no picture.
const double kMostGlyphEm = 4;
// A glyph with a point farther than this many em from its origin gets no picture.
const double kMostGlyphReach = 1024;
uint64_t g_atlas_serial = 0;

void label_program(const char* fn) {
    LabelProgram& p = g_context.label_program;
    if (p.id) return;
    p.id = link_program(kLabelVertex, kLabelFragment, fn);
    p.u_model_view = gl.GetUniformLocation(p.id, "uModelView");
    p.u_proj = gl.GetUniformLocation(p.id, "uProj");
    p.u_how = gl.GetUniformLocation(p.id, "uHow");
    p.u_atlas = gl.GetUniformLocation(p.id, "uAtlas");
    p.u_color = gl.GetUniformLocation(p.id, "uColor");
    p.u_fog = gl.GetUniformLocation(p.id, "uFog");
    p.u_fog_color = gl.GetUniformLocation(p.id, "uFogColor");
    p.u_map = gl.GetUniformLocation(p.id, "uMap");
}

// The pixels between the two given ones, a byte each, into the bound texture.
void upload_red(int x, int y, int w, int h, const uint8_t* texels, bool whole) {
    GLint alignment_before = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment_before);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (whole) glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, texels);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RED, GL_UNSIGNED_BYTE, texels);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment_before);
}

// Makes the texture of an atlas from its pixels, in the size it has now.
void atlas_texture(GlyphAtlas& a) {
    if (!a.texture) glGenTextures(1, &a.texture);
    gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, a.texture);
    upload_red(0, 0, a.width, a.height, a.pixels.data(), true);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
}

// Empties an atlas: no glyph, all pixels far outside, a new generation.
void empty_atlas(GlyphAtlas& a, int side) {
    a.glyphs.clear();
    a.no_room.clear();
    a.width = a.height = side;
    a.pixels.assign((size_t)side * (size_t)side, 0);
    a.shelf_x = a.shelf_y = a.shelf_h = 0;
    a.generation = ++g_atlas_serial;
    atlas_texture(a);
}

// A place for a cell of w x h pixels with a free pixel to its right and above
// it; the atlas doubles while it can. False when there is none.
bool place_cell(GlyphAtlas& a, int w, int h, int& x, int& y) {
    for (;;) {
        if (a.shelf_x + w + 1 > a.width) {
            a.shelf_y += a.shelf_h + 1;
            a.shelf_x = 0;
            a.shelf_h = 0;
        }
        if (w + 1 <= a.width && a.shelf_y + h + 1 <= a.height) {
            x = a.shelf_x;
            y = a.shelf_y;
            a.shelf_x += w + 1;
            a.shelf_h = std::max(a.shelf_h, h);
            return true;
        }
        if (a.width >= kAtlasMost) return false;
        const int side = a.width * 2;
        std::vector<uint8_t> bigger((size_t)side * (size_t)side, 0);
        for (int row = 0; row < a.height; row++)
            std::memcpy(&bigger[(size_t)row * (size_t)side], &a.pixels[(size_t)row * (size_t)a.width], (size_t)a.width);
        a.pixels.swap(bigger);
        a.width = a.height = side;
        atlas_texture(a);
    }
}

// The squared distance from each place of a line to the nearest place whose
// f is 0: the lower envelope of the parabolas (q - r)^2 + f[r], in one pass.
// f is read `stride` apart, `out` is written one after the other.
void distance_line(const double* f, int n, size_t stride, double* out, std::vector<int>& v, std::vector<double>& z) {
    const double kUnreached = 1e20;
    v.assign((size_t)n, 0);
    z.assign((size_t)n + 1, 0);
    int k = 0;
    z[0] = -kUnreached;
    z[1] = kUnreached;
    for (int q = 1; q < n; q++) {
        const double fq = f[(size_t)q * stride] + (double)q * q;
        double s = 0;
        for (;;) {
            const int r = v[(size_t)k];
            s = (fq - (f[(size_t)r * stride] + (double)r * r)) / (2.0 * (q - r));
            if (s > z[(size_t)k] || k == 0) break;
            k--;
        }
        k++;
        v[(size_t)k] = q;
        z[(size_t)k] = s;
        z[(size_t)k + 1] = kUnreached;
    }
    k = 0;
    for (int q = 0; q < n; q++) {
        while (z[(size_t)k + 1] < q) k++;
        const int r = v[(size_t)k];
        out[q] = (double)(q - r) * (q - r) + f[(size_t)r * stride];
    }
}

// Squared distances on a grid of w x h to the nearest place where `grid` is 0;
// the grid holds 0 or a large number and is overwritten.
void distance_grid(std::vector<double>& grid, int w, int h) {
    std::vector<int> v;
    std::vector<double> z, line((size_t)std::max(w, h));
    for (int x = 0; x < w; x++) {
        distance_line(&grid[(size_t)x], h, (size_t)w, line.data(), v, z);
        for (int y = 0; y < h; y++) grid[(size_t)y * (size_t)w + (size_t)x] = line[(size_t)y];
    }
    for (int y = 0; y < h; y++) {
        double* row = &grid[(size_t)y * (size_t)w];
        distance_line(row, w, 1, line.data(), v, z);
        std::memcpy(row, line.data(), (size_t)w * sizeof(double));
    }
}

// The distance picture of a glyph with `per_em` pixels per em: each byte is
// 0.5 + distance / (2 * spread), distances in its pixels, above 0.5 inside.
// The outline is filled by the non-zero rule on a finer grid and measured
// there. False with the reason when the glyph is too large.
bool glyph_field(const GlyphOutline& outline, int per_em, int spread, LabelGlyph& out, std::vector<uint8_t>& field,
                 int& w, int& h, std::string& why) {
    double lo[2] = {0, 0}, hi[2] = {0, 0};
    bool any = false;
    for (const auto& c : outline.contours)
        for (const auto& p : c)
            for (int axis = 0; axis < 2; axis++) {
                lo[axis] = any ? std::min(lo[axis], p[axis]) : p[axis];
                hi[axis] = any ? std::max(hi[axis], p[axis]) : p[axis];
                if (axis == 1) any = true;
            }
    if (!any) return true;
    if (!(hi[0] - lo[0] <= kMostGlyphEm) || !(hi[1] - lo[1] <= kMostGlyphEm)) {
        why = "it is more than " + std::to_string((int)kMostGlyphEm) + " em wide or high";
        return false;
    }
    // The corners in pixels must fit an int.
    for (int axis = 0; axis < 2; axis++)
        if (!(std::fabs(lo[axis]) <= kMostGlyphReach) || !(std::fabs(hi[axis]) <= kMostGlyphReach)) {
            why = "it lies more than " + std::to_string((int)kMostGlyphReach) + " em from its origin";
            return false;
        }
    const int x0 = (int)std::floor(lo[0] * per_em) - spread - 1, y0 = (int)std::floor(lo[1] * per_em) - spread - 1;
    const int x1 = (int)std::ceil(hi[0] * per_em) + spread + 1, y1 = (int)std::ceil(hi[1] * per_em) + spread + 1;
    w = x1 - x0;
    h = y1 - y0;
    const int fine = std::max(1, std::min(4, 256 / per_em));
    const int fw = w * fine, fh = h * fine;
    const double scale = (double)per_em * fine;

    // The edges of the outline in pixels of the fine grid, the place of pixel (i, j) at (i + 0.5, j + 0.5).
    struct Edge { double ax, ay, bx, by; };
    std::vector<Edge> edges;
    for (const auto& c : outline.contours)
        for (size_t i = 0; i < c.size(); i++) {
            const auto& a = c[i];
            const auto& b = c[(i + 1) % c.size()];
            edges.push_back({a[0] * scale - (double)x0 * fine, a[1] * scale - (double)y0 * fine,
                             b[0] * scale - (double)x0 * fine, b[1] * scale - (double)y0 * fine});
        }
    std::vector<uint8_t> inside((size_t)fw * (size_t)fh, 0);
    std::vector<std::pair<double, int>> crossings;
    for (int j = 0; j < fh; j++) {
        const double y = j + 0.5;
        crossings.clear();
        for (const Edge& e : edges) {
            if ((e.ay <= y) == (e.by <= y)) continue;
            const double x = e.ax + (y - e.ay) * (e.bx - e.ax) / (e.by - e.ay);
            crossings.push_back({x, e.by > e.ay ? 1 : -1});
        }
        std::sort(crossings.begin(), crossings.end());
        int winding = 0;
        for (size_t k = 0; k + 1 < crossings.size(); k++) {
            winding += crossings[k].second;
            if (winding == 0) continue;
            const int from = std::max(0, (int)std::ceil(crossings[k].first - 0.5));
            const int to = std::min(fw - 1, (int)std::ceil(crossings[k + 1].first - 0.5) - 1);
            for (int i = from; i <= to; i++) inside[(size_t)j * (size_t)fw + (size_t)i] = 1;
        }
    }
    const double kUnreached = 1e20;
    std::vector<double> to_inside(inside.size()), to_outside(inside.size());
    for (size_t p = 0; p < inside.size(); p++) {
        to_inside[p] = inside[p] ? 0 : kUnreached;
        to_outside[p] = inside[p] ? kUnreached : 0;
    }
    distance_grid(to_inside, fw, fh);
    distance_grid(to_outside, fw, fh);

    field.assign((size_t)w * (size_t)h, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double sum = 0;
            for (int j = 0; j < fine; j++)
                for (int i = 0; i < fine; i++) {
                    const size_t p = (size_t)(y * fine + j) * (size_t)fw + (size_t)(x * fine + i);
                    sum += inside[p] ? std::sqrt(to_outside[p]) - 0.5 : 0.5 - std::sqrt(to_inside[p]);
                }
            const double d = sum / ((double)fine * fine) / fine;
            const double v = std::max(0.0, std::min(1.0, 0.5 + d / (2.0 * spread)));
            field[(size_t)y * (size_t)w + (size_t)x] = (uint8_t)std::lround(v * 255.0);
        }
    out.box[0] = (float)((double)x0 / per_em);
    out.box[1] = (float)((double)y0 / per_em);
    out.box[2] = (float)((double)x1 / per_em);
    out.box[3] = (float)((double)y1 / per_em);
    out.drawn = true;
    return true;
}

int spread_of(int per_em) { return std::max(2, per_em / 8); }

// The glyph of an atlas, drawn into it the first time it is asked for.
// nullptr when the atlas has no room for it (`full`) or the drawing has
// drawn its share of new letters (`later`); `step` is its step then.
// What the letters newly drawn into atlases in one drawing may cost: for
// each its corners times its rows plus its pixels.
const double kMostRasterWork = 5e8;
// The most atlases a GL context holds.
const size_t kMostAtlases = 32;
uint64_t g_raster_frame = 0;
double g_raster_work = 0;

const LabelGlyph* atlas_glyph(GlyphAtlas& a, const Font& font, uint32_t glyph, int per_em, bool& full, bool& later, double& step) {
    auto found = a.glyphs.find(glyph);
    if (found != a.glyphs.end()) return &found->second;
    auto refused = a.no_room.find(glyph);
    if (refused != a.no_room.end()) {
        full = true;
        step = refused->second;
        return nullptr;
    }
    if (g_raster_frame != (uint64_t)g_frame) {
        g_raster_frame = (uint64_t)g_frame;
        g_raster_work = 0;
    }
    LabelGlyph made;
    std::vector<uint8_t> field;
    int w = 0, h = 0;
    try {
        const GlyphOutline outline = font_outline(font, glyph, per_em <= 64 ? 8 : 16);
        made.advance = outline.advance;
        double corners = 0;
        for (const auto& ring : outline.contours) corners += (double)ring.size();
        if (g_raster_work > kMostRasterWork) {
            later = true;
            step = outline.advance;
            return nullptr;
        }
        g_raster_work += corners * 4.0 * per_em + 16.0 * per_em * per_em;
        if (!glyph_field(outline, per_em, spread_of(per_em), made, field, w, h, made.why_not)) made.drawn = false;
    } catch (const std::bad_alloc&) {
        made.why_not = "not enough memory";
    } catch (const std::runtime_error& e) {
        made.why_not = e.what();
    }
    if (made.drawn) {
        int x = 0, y = 0;
        if (!place_cell(a, w, h, x, y)) {
            full = true;
            step = made.advance;
            a.no_room[glyph] = made.advance;
            return nullptr;
        }
        for (int row = 0; row < h; row++)
            std::memcpy(&a.pixels[(size_t)(y + row) * (size_t)a.width + (size_t)x], &field[(size_t)row * (size_t)w], (size_t)w);
        gl.ActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, a.texture);
        upload_red(x, y, w, h, field.data(), false);
        made.cell[0] = (float)x;
        made.cell[1] = (float)y;
        made.cell[2] = (float)(x + w);
        made.cell[3] = (float)(y + h);
    }
    return &(a.glyphs[glyph] = made);
}

std::string code_point(uint32_t c) {
    char text[16];
    std::snprintf(text, sizeof(text), "U+%04X", (unsigned)c);
    return text;
}

// Lays the letters of a label into its buffer as the atlas has them now. The
// layout is that of SCENE.MODEL("text") with "spacing" 0 and "linespacing" 1.
// When the atlas runs full: false, or with `partial` the letters without room
// are left out.
bool lay_label(int64_t handle, const Object& o, const Font& font, const std::string& path, GlyphAtlas& a, GpuLabel& g,
               bool partial) {
    std::vector<uint32_t> letters;
    characters_of(o.text, letters);
    std::vector<std::vector<uint32_t>> lines(1);
    for (uint32_t c : letters) {
        if (c == 10) lines.emplace_back();
        else if (c >= 32 && c != 127) lines.back().push_back(c);
    }
    std::vector<float> records;
    g.warnings.clear();
    g.unfinished = false;
    bool full = false;
    const double line_height = font_line_height(font);
    for (size_t row = 0; row < lines.size(); row++) {
        // Each letter and its step; a letter without room in the atlas is null and keeps its step.
        std::vector<std::pair<const LabelGlyph*, double>> shapes;
        double width = 0;
        for (uint32_t c : lines[row]) {
            double step = 0;
            bool no_room = false, later = false;
            const LabelGlyph* shape = atlas_glyph(a, font, font_glyph(font, c), o.resolution, no_room, later, step);
            if (no_room && !partial) return false;
            full = full || no_room;
            g.unfinished = g.unfinished || later;
            if (shape) {
                step = shape->advance;
                if (!shape->why_not.empty())
                    g.warnings.push_back(label_of(handle) + ": the letter " + code_point(c) + " of the font " + path +
                                         " is left out (" + shape->why_not + ")");
            }
            shapes.push_back({shape, step});
            width += step;
        }
        double pen = o.align == 1 ? -width / 2 : (o.align == 2 ? -width : 0);
        const double base = -(double)row * line_height;
        for (const auto& placed : shapes) {
            const LabelGlyph* shape = placed.first;
            if (shape && shape->drawn) {
                records.push_back((float)(pen + shape->box[0]));
                records.push_back((float)(base + shape->box[1]));
                records.push_back((float)(pen + shape->box[2]));
                records.push_back((float)(base + shape->box[3]));
                records.insert(records.end(), shape->cell, shape->cell + 4);
            }
            pen += placed.second;
        }
    }
    if (full)
        g.warnings.push_back(label_of(handle) + ": the atlas of the font " + path + " at the resolution " +
                             std::to_string(o.resolution) + " is full, letters are left out");
    if (g.unfinished)
        g.warnings.push_back(label_of(handle) + ": more new letters than one drawing makes, the rest follow in the next drawing");
    if (!g.vao) {
        gl.GenVertexArrays(1, &g.vao);
        gl.GenBuffers(1, &g.buffer);
        gl.BindVertexArray(g.vao);
        gl.BindBuffer(GL_ARRAY_BUFFER, g.buffer);
        const GLsizei stride = (GLsizei)(8 * sizeof(float));
        for (GLuint at = 0; at < 2; at++) {
            gl.EnableVertexAttribArray(at);
            gl.VertexAttribPointer(at, 4, GL_FLOAT, GL_FALSE, stride, (const void*)(size_t)(at * 4 * sizeof(float)));
            gl.VertexAttribDivisor(at, 1);
        }
    }
    gl.BindBuffer(GL_ARRAY_BUFFER, g.buffer);
    if (!records.empty())
        gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(records.size() * sizeof(float)), records.data(), GL_DYNAMIC_DRAW);
    g.count = (GLsizei)(records.size() / 8);
    g.generation = a.generation;
    return true;
}

// Draws the letters of a label, all in one call.
void draw_label(int64_t handle, const Object& o, const double world[16], const double view[16], const double projection[16]) {
    if (o.text.empty() || !(o.size > 0)) return;
    for (int i = 0; i < 16; i++)
        if (!std::isfinite(world[i])) {
            warn(label_of(handle) + ": the transform is not finite, not drawn");
            return;
        }
    double model_view[16];
    mat4_multiply(model_view, view, world);
    const double det = world[0] * (world[5]*world[10] - world[9]*world[6])
                     - world[4] * (world[1]*world[10] - world[9]*world[2])
                     + world[8] * (world[1]*world[6]  - world[5]*world[2]);
    if (!o.billboard) {
        // The side the letters face, in the camera's space; a plane faces the eye everywhere or nowhere.
        const double* x = &model_view[0];
        const double* y = &model_view[4];
        double facing[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
        if (det < 0) for (double& f : facing) f = -f;
        const bool perspective = projection[15] == 0;
        const double toward = perspective ? -(facing[0] * model_view[12] + facing[1] * model_view[13] + facing[2] * model_view[14])
                                          : facing[2];
        if (!(toward > 0) && !g_preload) return;
    }
    std::string path = o.font.empty() ? default_font_path() : o.font;
    if (path.empty()) {
        warn(label_of(handle) + ": the font that comes with jdBasic is not found, not drawn");
        return;
    }
    auto failed = g_context.font_failures.find(path);
    if (failed != g_context.font_failures.end() && failed->second.frame == g_frame) {
        warn(label_of(handle) + ": cannot load the font " + path + " (" + failed->second.why + "), not drawn");
        return;
    }
    GpuLabel& g = g_context.labels[handle];
    GlyphAtlas* atlas = nullptr;
    try {
        const Font& font = font_of(path);
        g_context.font_failures.erase(path);
        // One atlas for a file however its path is written.
        const std::string key = font_name(font) + "|" + std::to_string(o.resolution);
        const std::string made_for = o.text + '\0' + key + '\0' + std::to_string(o.align);
        if (!g_context.atlases.count(key) && g_context.atlases.size() >= kMostAtlases) {
            warn(label_of(handle) + ": the drawing uses more than " + std::to_string(kMostAtlases) +
                 " pairs of font and resolution, not drawn");
            return;
        }
        atlas = &g_context.atlases[key];
        if (!atlas->texture) empty_atlas(*atlas, kAtlasStart);
        if (g.made_for != made_for || g.generation != atlas->generation) {
            g.made_for.clear();
            if (!lay_label(handle, o, font, path, *atlas, g, false)) {
                // Emptied once in a drawing; what finds no room then is left out.
                if (atlas->emptied_frame != g_frame) {
                    atlas->emptied_frame = g_frame;
                    empty_atlas(*atlas, atlas->width);
                }
                lay_label(handle, o, font, path, *atlas, g, true);
            }
            if (!g.unfinished) g.made_for = made_for;
            if (g.unfinished) g_labels_wait = true;
        }
    } catch (const std::bad_alloc&) {
        g_context.font_failures[path] = {g_frame, "not enough memory"};
        warn(label_of(handle) + ": cannot load the font " + path + " (not enough memory), not drawn");
        return;
    } catch (const std::runtime_error& e) {
        g_context.font_failures[path] = {g_frame, e.what()};
        warn(label_of(handle) + ": cannot load the font " + path + " (" + e.what() + "), not drawn");
        return;
    }
    atlas->last_frame = g_frame;
    for (const std::string& w : g.warnings) warn(w);
    if (g.count == 0) return;

    GLfloat model_view_f[16], projection_f[16];
    for (int i = 0; i < 16; i++) {
        model_view_f[i] = (GLfloat)model_view[i];
        projection_f[i] = (GLfloat)projection[i];
    }
    double sx = o.size, sy = o.size;
    if (o.billboard) {
        sx *= std::sqrt(world[0] * world[0] + world[1] * world[1] + world[2] * world[2]);
        sy *= std::sqrt(world[4] * world[4] + world[5] * world[5] + world[6] * world[6]);
        front_face(false);
    } else {
        front_face(det < 0);
    }
    glEnable(GL_CULL_FACE);

    label_program(g_drawing_fn);
    const LabelProgram& p = g_context.label_program;
    gl.UseProgram(p.id);
    g_program_in_use = 0;
    gl.UniformMatrix4fv(p.u_model_view, 1, GL_FALSE, model_view_f);
    gl.UniformMatrix4fv(p.u_proj, 1, GL_FALSE, projection_f);
    gl.Uniform4f(p.u_how, o.billboard ? 1.0f : 0.0f, (GLfloat)sx, (GLfloat)sy, 0);
    gl.Uniform4f(p.u_atlas, (GLfloat)atlas->width, (GLfloat)atlas->height, (GLfloat)(2 * spread_of(o.resolution)), 0);
    gl.Uniform4f(p.u_color, (GLfloat)(o.color[0] / 255.0), (GLfloat)(o.color[1] / 255.0), (GLfloat)(o.color[2] / 255.0),
                 (GLfloat)o.opacity);
    gl.Uniform4f(p.u_fog, (GLfloat)g_fog.mode, g_fog.from, g_fog.to, g_fog.density);
    gl.Uniform4f(p.u_fog_color, g_fog.color[0], g_fog.color[1], g_fog.color[2], 0);
    gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas->texture);
    gl.BindSampler(0, 0);
    gl.Uniform1i(p.u_map, 0);
    gl.BindVertexArray(g.vao);
    gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, g.count);
    g_stats.draw_calls++;
    g_stats.triangles += (int64_t)g.count * 2;
}

// ── lines and points ─────────────────────────────────────────────────

// What the two vertex shaders share. uPort: the corner and the size of the
// viewport in pixels. uSize: the width or size, 1 when it is in units of the
// world, the pixels one such unit takes at the distance 1 (or anywhere,
// without perspective), a spare.
#define SCENE_MARKS_GLSL \
    "uniform mat4 uMvp;\n" \
    "uniform vec4 uPort;\n" \
    "uniform vec4 uSize;\n" \
    "uniform vec4 uDepthRow;\n" \
    "vec2 screenOf(vec4 c) {\n" \
    "    return (c.xy / c.w * 0.5 + 0.5) * uPort.zw;\n" \
    "}\n" \
    "float halfOf(float factor, float w) {\n" \
    "    return 0.5 * uSize.x * factor * (uSize.y > 0.5 ? uSize.z / w : 1.0);\n" \
    "}\n"

// One segment for each instance, as a band of two triangles on the screen.
// The four points of an instance are four views of one buffer: the vertex
// before the segment, its two ends and the vertex after it. aFlags of the
// first end: 1 draws the segment, 2 it has a neighbour before, 4 one after.
// The position has w = 1, so everything is blended evenly across the screen.
const char* kLineVertex =
    "layout(location = 0) in vec4 aPrev;\n"
    "layout(location = 1) in vec4 aA;\n"
    "layout(location = 2) in vec4 aB;\n"
    "layout(location = 3) in vec4 aNext;\n"
    "layout(location = 4) in vec4 aTintA;\n"
    "layout(location = 5) in vec4 aTintB;\n"
    "layout(location = 6) in float aFlags;\n"
    SCENE_MARKS_GLSL
    "uniform vec4 uDash;\n"
    "flat out vec4 vEnds;\n"
    "flat out vec4 vHalf;\n"
    "flat out vec3 vJoinA;\n"
    "flat out vec3 vJoinB;\n"
    "flat out vec4 vPrev;\n"
    "flat out vec4 vNext;\n"
    "flat out vec4 vTintA;\n"
    "flat out vec4 vTintB;\n"
    "flat out vec2 vDepths;\n"
    // The part of the segment p q that lies before the near plane, as its
    // two ends on the screen with their half widths; cut: where along p q
    // they are. False when nothing is left.
    "bool ends(vec4 p, vec4 q, out vec4 cp, out vec4 cq, out vec2 sp, out vec2 sq, out vec2 halves, out vec2 cut) {\n"
    "    vec4 a = uMvp * vec4(p.xyz, 1.0);\n"
    "    vec4 b = uMvp * vec4(q.xyz, 1.0);\n"
    "    float da = a.z + a.w;\n"
    "    float db = b.z + b.w;\n"
    "    cut = vec2(0.0, 1.0);\n"
    "    cp = a; cq = b; sp = vec2(0.0); sq = vec2(0.0); halves = vec2(0.0);\n"
    "    if (da < 0.0 && db < 0.0) return false;\n"
    "    if (!(a.w > 0.0) && !(b.w > 0.0)) return false;\n"
    "    if (da < 0.0) cut.x = da / (da - db);\n"
    "    if (db < 0.0) cut.y = da / (da - db);\n"
    "    cp = mix(a, b, cut.x);\n"
    "    cq = mix(a, b, cut.y);\n"
    "    if (!(cp.w > 0.0) || !(cq.w > 0.0)) return false;\n"
    "    sp = screenOf(cp);\n"
    "    sq = screenOf(cq);\n"
    "    halves = vec2(halfOf(mix(p.w, q.w, cut.x), cp.w), halfOf(mix(p.w, q.w, cut.y), cq.w));\n"
    "    return true;\n"
    "}\n"
    "vec2 along(vec2 from, vec2 to) {\n"
    "    vec2 d = to - from;\n"
    "    float l = length(d);\n"
    "    return l > 1e-5 ? d / l : vec2(1.0, 0.0);\n"
    "}\n"
    // The normal of the line through a join that parts two neighbours, from
    // the directions of the earlier and the later one.
    "vec2 parting(vec2 d0, vec2 d1) {\n"
    "    vec2 m = d0 + d1;\n"
    "    float l = length(m);\n"
    "    return l > 1e-3 ? m / l : d0;\n"
    "}\n"
    "void main() {\n"
    "    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "    vEnds = vec4(0.0); vHalf = vec4(0.0); vJoinA = vec3(0.0); vJoinB = vec3(0.0);\n"
    "    vPrev = vec4(0.0); vNext = vec4(0.0); vTintA = vec4(0.0); vTintB = vec4(0.0); vDepths = vec2(0.0);\n"
    "    int flags = int(aFlags + 0.5);\n"
    "    if ((flags & 1) == 0) return;\n"
    "    vec4 ca, cb;\n"
    "    vec2 sa, sb, hw, cut;\n"
    "    if (!ends(aA, aB, ca, cb, sa, sb, hw, cut)) return;\n"
    "    vec2 dir = along(sa, sb);\n"
    "    float len = length(sb - sa);\n"
    "    vec4 c0, c1;\n"
    "    vec2 s0, s1, h, k;\n"
    "    if ((flags & 2) != 0 && cut.x == 0.0 && ends(aPrev, aA, c0, c1, s0, s1, h, k) && k.y == 1.0) {\n"
    "        vJoinA = vec3(parting(along(s0, s1), dir), 1.0);\n"
    "        vPrev = vec4(s0, h);\n"
    "    }\n"
    "    if ((flags & 4) != 0 && cut.y == 1.0 && ends(aB, aNext, c0, c1, s0, s1, h, k) && k.x == 0.0) {\n"
    "        vJoinB = vec3(parting(dir, along(s0, s1)), 1.0);\n"
    "        vNext = vec4(s1, h);\n"
    "    }\n"
    // Cut straight, a segment without a length on the screen and without a neighbour shows nothing.
    "    if (uSize.w > 0.5 && len < 1e-5 && vJoinA.z < 0.5 && vJoinB.z < 0.5) return;\n"
    "    int id = gl_VertexID;\n"
    "    bool second = id == 1 || id == 2 || id == 4;\n"
    "    float side = (id == 2 || id == 4 || id == 5) ? 1.0 : -1.0;\n"
    "    float x = second ? len + hw.y + 1.0 : -(hw.x + 1.0);\n"
    "    vec2 at = sa + dir * x + vec2(-dir.y, dir.x) * (side * (max(hw.x, hw.y) + 1.0));\n"
    "    vEnds = vec4(sa, sb);\n"
    "    vHalf = vec4(hw, ca.w, cb.w);\n"
    "    vTintA = vec4(mix(aTintA.rgb, aTintB.rgb, cut.x), mix(aTintA.a, aTintB.a, cut.x));\n"
    "    vTintB = vec4(mix(aTintA.rgb, aTintB.rgb, cut.y), mix(aTintA.a, aTintB.a, cut.y));\n"
    "    float depthA = dot(uDepthRow, vec4(aA.xyz, 1.0));\n"
    "    float depthB = dot(uDepthRow, vec4(aB.xyz, 1.0));\n"
    "    vDepths = vec2(mix(depthA, depthB, cut.x), mix(depthA, depthB, cut.y));\n"
    "    gl_Position = vec4(at / uPort.zw * 2.0 - 1.0, second ? cb.z / cb.w : ca.z / ca.w, 1.0);\n"
    "}\n";

// A pixel takes the share of the colour that the band covers of it, across
// the band. Of two neighbours that both cover a pixel, the one on whose side
// of the join it lies draws it. uDash: the length of a dash, of dash and gap,
// the shift, 1 for lengths along the line itself. uHow: the most a channel
// shows, 1 for additive, 1 for ends cut straight.
const char* kLineFragment =
    "flat in vec4 vEnds;\n"
    "flat in vec4 vHalf;\n"
    "flat in vec3 vJoinA;\n"
    "flat in vec3 vJoinB;\n"
    "flat in vec4 vPrev;\n"
    "flat in vec4 vNext;\n"
    "flat in vec4 vTintA;\n"
    "flat in vec4 vTintB;\n"
    "flat in vec2 vDepths;\n"
    "uniform vec4 uPort;\n"
    "uniform vec4 uDash;\n"
    "uniform vec4 uColor;\n"
    "uniform vec4 uHow;\n"
    "uniform vec4 uFog;\n"
    "uniform vec4 uFogColor;\n"
    "out vec4 fragColor;\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    // The share of the pixel at p that the band from a to b covers, with the
    // half widths ha and hb; t: where along a b the pixel lies.
    "float cover(vec2 p, vec2 a, vec2 b, float ha, float hb, out float t) {\n"
    "    vec2 d = b - a;\n"
    "    float l2 = dot(d, d);\n"
    "    t = l2 > 1e-10 ? clamp(dot(p - a, d) / l2, 0.0, 1.0) : 0.0;\n"
    "    float away = length(p - (a + d * t));\n"
    "    float h = mix(ha, hb, t);\n"
    "    return max(0.0, min(away + 0.5, h) - max(away - 0.5, -h));\n"
    "}\n"
    "void main() {\n"
    "    vec2 p = gl_FragCoord.xy - uPort.xy;\n"
    "    float t, other;\n"
    "    float c = cover(p, vEnds.xy, vEnds.zw, vHalf.x, vHalf.y, t);\n"
    // Where the pixel lies along the segment itself, not along its picture.
    "    float nearer = (1.0 - t) / vHalf.z;\n"
    "    float farther = t / vHalf.w;\n"
    "    float tp = farther / max(nearer + farther, 1e-30);\n"
    "    float run = mix(vTintA.a, vTintB.a, uDash.w > 0.5 ? tp : t);\n"
    "    float per = uDash.w > 0.5 ? max(length(vec2(dFdx(run), dFdy(run))), 1e-6) : 1.0;\n"
    "    if (c <= 0.0) discard;\n"
    "    vec2 d = vEnds.zw - vEnds.xy;\n"
    "    float len = length(d);\n"
    "    vec2 dir = len > 1e-5 ? d / len : vec2(1.0, 0.0);\n"
    "    float x = dot(p - vEnds.xy, dir);\n"
    "    if (vJoinA.z > 0.5) {\n"
    "        if (dot(p - vEnds.xy, vJoinA.xy) < 0.0 && cover(p, vPrev.xy, vEnds.xy, vPrev.z, vPrev.w, other) > 0.0) discard;\n"
    "    } else if (uHow.z > 0.5) {\n"
    "        c *= clamp(x + 0.5, 0.0, 1.0);\n"
    "    }\n"
    "    if (vJoinB.z > 0.5) {\n"
    "        if (dot(p - vEnds.zw, vJoinB.xy) >= 0.0 && cover(p, vEnds.zw, vNext.xy, vNext.z, vNext.w, other) > 0.0) discard;\n"
    "    } else if (uHow.z > 0.5) {\n"
    "        c *= clamp(len - x + 0.5, 0.0, 1.0);\n"
    "    }\n"
    "    if (uDash.x > 0.0) {\n"
    "        float m = mod(run + uDash.z, uDash.y) - 0.5 * uDash.x;\n"
    "        if (m > 0.5 * uDash.y) m -= uDash.y;\n"
    "        c *= clamp((0.5 * uDash.x - abs(m)) / per + 0.5, 0.0, 1.0);\n"
    "    }\n"
    "    if (c <= 0.0) discard;\n"
    "    vec3 shown = min(mix(vTintA.rgb, vTintB.rgb, t) * uColor.rgb, vec3(uHow.x));\n"
    "    float fog = fogShare(mix(vDepths.x, vDepths.y, tp));\n"
    "    if (uHow.y > 0.5) fragColor = vec4(shown * (1.0 - fog), c * uColor.a);\n"
    "    else fragColor = vec4(mix(shown, uFogColor.rgb, fog), c * uColor.a);\n"
    "}\n";

// One dot for each instance: a square on the screen around the vertex.
const char* kPointVertex =
    "layout(location = 0) in vec4 aAt;\n"
    "layout(location = 1) in vec3 aTint;\n"
    SCENE_MARKS_GLSL
    "flat out vec4 vDot;\n"
    "flat out vec4 vTint;\n"
    "void main() {\n"
    "    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "    vDot = vec4(0.0);\n"
    "    vTint = vec4(0.0);\n"
    "    vec4 c = uMvp * vec4(aAt.xyz, 1.0);\n"
    "    if (c.z + c.w < 0.0 || !(c.w > 0.0)) return;\n"
    "    float r = halfOf(aAt.w, c.w);\n"
    "    if (!(r > 0.0)) return;\n"
    // A dot below a pixel keeps the pixel and takes the share of it that it covers.
    "    float shown = max(r, 0.5);\n"
    "    int id = gl_VertexID;\n"
    "    vec2 corner = vec2((id == 1 || id == 2 || id == 4) ? 1.0 : -1.0, (id == 2 || id == 4 || id == 5) ? 1.0 : -1.0);\n"
    "    vec2 s = screenOf(c);\n"
    // The smoothed edge adds to the area of a dot, which counts while the dot is small.
    "    vDot = vec4(s, shown, r < 0.5 ? 3.0 * r * r : min(1.0, 0.5 + 0.5 * r));\n"
    "    vTint = vec4(aTint, dot(uDepthRow, vec4(aAt.xyz, 1.0)));\n"
    "    gl_Position = vec4((s + corner * (shown + 1.0)) / uPort.zw * 2.0 - 1.0, c.z / c.w, 1.0);\n"
    "}\n";

// uHow: the most a channel shows, 1 for additive, 1 for a square, the part
// of the radius the dot fades over.
const char* kPointFragment =
    "flat in vec4 vDot;\n"
    "flat in vec4 vTint;\n"
    "uniform vec4 uPort;\n"
    "uniform vec4 uColor;\n"
    "uniform vec4 uHow;\n"
    "uniform vec4 uFog;\n"
    "uniform vec4 uFogColor;\n"
    "out vec4 fragColor;\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    "void main() {\n"
    "    vec2 q = abs(gl_FragCoord.xy - uPort.xy - vDot.xy);\n"
    "    float away = uHow.z > 0.5 ? max(q.x, q.y) : length(q);\n"
    "    float c = clamp((vDot.z + 0.5 - away) / (uHow.w * vDot.z + 1.0), 0.0, 1.0) * vDot.w;\n"
    "    if (c <= 0.0) discard;\n"
    "    vec3 shown = min(vTint.rgb * uColor.rgb, vec3(uHow.x));\n"
    "    float fog = fogShare(vTint.a);\n"
    "    if (uHow.y > 0.5) fragColor = vec4(shown * (1.0 - fog), c * uColor.a);\n"
    "    else fragColor = vec4(mix(shown, uFogColor.rgb, fog), c * uColor.a);\n"
    "}\n";

const size_t kLineFloats = 9, kPointFloats = 7;

void marks_program(MarksProgram& p, const char* vertex, const char* fragment, const char* fn) {
    if (p.id) return;
    p.id = link_program(vertex, fragment, fn);
    p.u_mvp = gl.GetUniformLocation(p.id, "uMvp");
    p.u_port = gl.GetUniformLocation(p.id, "uPort");
    p.u_size = gl.GetUniformLocation(p.id, "uSize");
    p.u_depth_row = gl.GetUniformLocation(p.id, "uDepthRow");
    p.u_dash = gl.GetUniformLocation(p.id, "uDash");
    p.u_color = gl.GetUniformLocation(p.id, "uColor");
    p.u_how = gl.GetUniformLocation(p.id, "uHow");
    p.u_fog = gl.GetUniformLocation(p.id, "uFog");
    p.u_fog_color = gl.GetUniformLocation(p.id, "uFogColor");
}

// The length on the screen of the part of a segment before the near plane.
double screen_length(const double mvp[16], const double* a, const double* b, double width, double height) {
    double ca[4], cb[4];
    for (int row = 0; row < 4; row++) {
        ca[row] = mvp[row] * a[0] + mvp[4 + row] * a[1] + mvp[8 + row] * a[2] + mvp[12 + row];
        cb[row] = mvp[row] * b[0] + mvp[4 + row] * b[1] + mvp[8 + row] * b[2] + mvp[12 + row];
    }
    const double da = ca[2] + ca[3], db = cb[2] + cb[3];
    if (da < 0 && db < 0) return 0;
    const double ta = da < 0 ? da / (da - db) : 0, tb = db < 0 ? da / (da - db) : 1;
    double ends[2][2];
    const double cuts[2] = {ta, tb};
    for (int e = 0; e < 2; e++) {
        const double w = ca[3] + (cb[3] - ca[3]) * cuts[e];
        if (!(w > 0)) return 0;
        ends[e][0] = (ca[0] + (cb[0] - ca[0]) * cuts[e]) / w * 0.5 * width;
        ends[e][1] = (ca[1] + (cb[1] - ca[1]) * cuts[e]) / w * 0.5 * height;
    }
    const double length = std::hypot(ends[1][0] - ends[0][0], ends[1][1] - ends[0][1]);
    return std::isfinite(length) ? length : 0;
}

// The vertices of a "lines" node as the records its segments are drawn from:
// each stroke with one record before and one after it, a closed stroke with
// its last vertex before and its first two after it. With `mvp` the lengths
// along a stroke are those on a screen of width x height, else those in the
// space of the node. Answers the number of segments.
int64_t line_records(const Object& o, const double* mvp, double width, double height, std::vector<float>& out) {
    const size_t vertices = o.positions.size() / 3;
    out.clear();
    int64_t segments = 0;
    double run = 0;
    const double* last = nullptr;
    auto put = [&](size_t vertex, int flags, bool measured) {
        const double* at = &o.positions[vertex * 3];
        if (measured && last) {
            run += mvp ? screen_length(mvp, last, at, width, height)
                       : std::sqrt((at[0] - last[0]) * (at[0] - last[0]) + (at[1] - last[1]) * (at[1] - last[1]) +
                                   (at[2] - last[2]) * (at[2] - last[2]));
        }
        if (measured) last = at;
        const bool tinted = o.colors.size() == vertices * 3;
        const float record[kLineFloats] = {
            (float)at[0], (float)at[1], (float)at[2],
            (float)(o.factors.size() == vertices ? o.factors[vertex] : 1.0),
            tinted ? (float)(o.colors[vertex * 3] / 255.0) : 1.0f,
            tinted ? (float)(o.colors[vertex * 3 + 1] / 255.0) : 1.0f,
            tinted ? (float)(o.colors[vertex * 3 + 2] / 255.0) : 1.0f,
            (float)run, (float)flags};
        out.insert(out.end(), record, record + kLineFloats);
        if (flags & 1) segments++;
    };
    auto fresh = [&]() { run = 0; last = nullptr; };
    if (o.line_mode == 2) {
        out.reserve((vertices + 2) * kLineFloats);
        if (vertices >= 2) put(0, 0, false);
        for (size_t i = 0; i + 1 < vertices; i += 2) {
            fresh();
            put(i, 1, true);
            put(i + 1, 0, true);
        }
        if (vertices >= 2) put(vertices - 1, 0, false);
        return segments;
    }
    double listed = 0;
    for (double n : o.strips) listed += n;
    const bool cut = !o.strips.empty() && listed == (double)vertices;
    const size_t strokes = cut ? o.strips.size() : (vertices > 0 ? 1 : 0);
    out.reserve((vertices + strokes * 3) * kLineFloats);
    size_t first = 0;
    for (size_t s = 0; s < strokes; s++) {
        const size_t count = cut ? (size_t)o.strips[s] : vertices;
        const bool closed = o.line_mode == 1 && count >= 3;
        fresh();
        if (count == 1) {
            put(first, 0, false);
            put(first, 1, true);
            put(first, 0, true);
            put(first, 0, false);
        } else if (closed) {
            put(first + count - 1, 0, false);
            for (size_t i = 0; i < count; i++) put(first + i, 7, true);
            put(first, 0, true);
            put(first + 1, 0, false);
        } else {
            put(first, 0, false);
            for (size_t i = 0; i < count; i++) {
                int flags = 0;
                if (i + 1 < count) flags = 1 | (i > 0 ? 2 : 0) | (i + 2 < count ? 4 : 0);
                put(first + i, flags, true);
            }
            put(first + count - 1, 0, false);
        }
        first += count;
    }
    return segments;
}

// The buffer and the vertex array of a "lines" or "points" node, made on first use.
GpuMarks& gpu_marks(int64_t handle, bool lines) {
    GpuMarks& g = g_context.marks[handle];
    if (g.vao && g.lines != lines) {
        gl.DeleteVertexArrays(1, &g.vao);
        gl.DeleteBuffers(1, &g.buffer);
        g = GpuMarks();
    }
    if (!g.vao) {
        g.lines = lines;
        gl.GenVertexArrays(1, &g.vao);
        gl.GenBuffers(1, &g.buffer);
        gl.BindVertexArray(g.vao);
        gl.BindBuffer(GL_ARRAY_BUFFER, g.buffer);
        const size_t one = sizeof(float);
        auto view = [&](GLuint at, GLint parts, size_t stride, size_t offset) {
            gl.EnableVertexAttribArray(at);
            gl.VertexAttribPointer(at, parts, GL_FLOAT, GL_FALSE, (GLsizei)(stride * one), (const void*)(offset * one));
            gl.VertexAttribDivisor(at, 1);
        };
        if (lines) {
            for (GLuint at = 0; at < 4; at++) view(at, 4, kLineFloats, at * kLineFloats);
            view(4, 4, kLineFloats, kLineFloats + 4);
            view(5, 4, kLineFloats, 2 * kLineFloats + 4);
            view(6, 1, kLineFloats, kLineFloats + 8);
        } else {
            view(0, 4, kPointFloats, 0);
            view(1, 3, kPointFloats, 4);
        }
    }
    return g;
}

// true when a sphere, widened by `reach` in the units of the world or in
// pixels, lies wholly outside one of the planes.
bool sphere_outside(const double centre[3], double radius, double reach, bool world_units, const double view[16],
                    const double projection[16], const double planes[6][4], double port_height) {
    if (world_units) {
        radius += reach;
    } else {
        // What the pixels, and two more for a smoothed edge, span in the world at the far side of the sphere.
        const double depth = -(view[2] * centre[0] + view[6] * centre[1] + view[10] * centre[2] + view[14]);
        const double far_side = projection[15] == 0 ? std::max(0.0, depth + radius) : 1.0;
        radius += (reach + 2.0) * 2.0 / (std::max(port_height, 1.0) * std::fabs(projection[5])) * far_side;
    }
    if (!std::isfinite(radius) || !std::isfinite(centre[0]) || !std::isfinite(centre[1]) || !std::isfinite(centre[2]))
        return false;
    for (int side = 0; side < 6; side++) {
        const double* p = planes[side];
        if (p[0]*centre[0] + p[1]*centre[1] + p[2]*centre[2] + p[3] < -radius) return true;
    }
    return false;
}

// true when a sphere around the vertices of a "lines" or "points" node,
// widened by its width or size, lies wholly outside one of the planes.
bool marks_outside(const Object& o, const double world[16], const double view[16], const double projection[16],
                   const double planes[6][4], double port_height) {
    if (g_preload || !o.frustumculled) return false;
    double lo[3], hi[3], factor = 1;
    if (!marks_bounds(o, lo, hi, factor)) return false;
    double middle[3], across = 0, centre[3], largest = 0;
    for (int axis = 0; axis < 3; axis++) {
        middle[axis] = (lo[axis] + hi[axis]) * 0.5;
        across += (hi[axis] - lo[axis]) * (hi[axis] - lo[axis]);
    }
    for (int row = 0; row < 3; row++)
        centre[row] = world[row] * middle[0] + world[4 + row] * middle[1] + world[8 + row] * middle[2] + world[12 + row];
    for (int col = 0; col < 3; col++) {
        const double* axis = &world[col * 4];
        largest = std::max(largest, std::sqrt(axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2]));
    }
    const double half = 0.5 * (o.kind == Kind::Lines ? o.width : o.size) * factor;
    return sphere_outside(centre, std::sqrt(across) * 0.5 * largest, half * 1.5, o.world_units, view, projection, planes, port_height);
}

// ── sprites ──────────────────────────────────────────────────────────

// uAt: the place in the space of the camera; uBox: the corners around it, in
// the units of the world or, with uHow.z, in pixels; uPixel: the size of one
// pixel in clip space, below 0 where the picture is reversed.
const char* kSpriteVertex =
    "uniform mat4 uProj;\n"
    "uniform vec4 uAt;\n"
    "uniform vec4 uBox;\n"
    "uniform vec4 uPixel;\n"
    "uniform vec4 uHow;\n"
    "uniform vec4 uUv;\n"
    "out vec2 vUv;\n"
    "void main() {\n"
    "    int id = gl_VertexID;\n"
    "    vec2 corner = vec2((id == 1 || id == 2 || id == 4) ? 1.0 : 0.0, (id == 2 || id == 4 || id == 5) ? 1.0 : 0.0);\n"
    "    vec2 p = mix(uBox.xy, uBox.zw, corner);\n"
    "    vUv = corner * uUv.xy + uUv.zw;\n"
    "    if (uHow.z > 0.5) {\n"
    "        gl_Position = uProj * vec4(uAt.xyz, 1.0);\n"
    "        gl_Position.xy += p * uPixel.xy * gl_Position.w;\n"
    "    } else {\n"
    "        gl_Position = uProj * vec4(uAt.xy + p, uAt.z, 1.0);\n"
    "    }\n"
    "}\n";

// uHow: the most a channel shows, 1 for additive, 1 for pixels, 1 for a picture.
// uPart: the part that is shown; uTexels: the size of the picture, 1 with mipmaps.
// A place is held half a pixel inside the part, a pixel of the mipmap it is read from.
const char* kSpriteFragment =
    "in vec2 vUv;\n"
    "uniform sampler2D uMap;\n"
    "uniform vec4 uPart;\n"
    "uniform vec4 uTexels;\n"
    "uniform vec4 uColor;\n"
    "uniform vec4 uHow;\n"
    "uniform vec4 uAt;\n"
    "uniform vec4 uFog;\n"
    "uniform vec4 uFogColor;\n"
    "out vec4 fragColor;\n"
    "float fogShare(float d) {\n"
    "    if (uFog.x < 0.5) return 0.0;\n"
    "    if (uFog.x < 1.5) return clamp((d - uFog.y) / (uFog.z - uFog.y), 0.0, 1.0);\n"
    "    float e = uFog.w * d;\n"
    "    return 1.0 - exp(-e * e);\n"
    "}\n"
    "void main() {\n"
    "    vec4 texel = vec4(1.0);\n"
    "    if (uHow.w > 0.5) {\n"
    "        vec2 dx = dFdx(vUv), dy = dFdy(vUv);\n"
    "        float across = max(length(dx * uTexels.xy), length(dy * uTexels.xy));\n"
    "        float level = uTexels.z > 0.5 ? max(ceil(log2(max(across, 1.0))), 0.0) : 0.0;\n"
    "        vec2 edge = min(0.5 * exp2(level) / uTexels.xy, 0.5 * (uPart.zw - uPart.xy));\n"
    "        texel = textureGrad(uMap, clamp(vUv, uPart.xy + edge, uPart.zw - edge), dx, dy);\n"
    "    }\n"
    "    float a = texel.a * uColor.a;\n"
    "    if (a <= 0.0) discard;\n"
    "    vec3 shown = min(texel.rgb * uColor.rgb, vec3(uHow.x));\n"
    "    float fog = fogShare(-uAt.z);\n"
    "    if (uHow.y > 0.5) fragColor = vec4(shown * (1.0 - fog), a);\n"
    "    else fragColor = vec4(mix(shown, uFogColor.rgb, fog), a);\n"
    "}\n";

void sprite_program(const char* fn) {
    SpriteProgram& p = g_context.sprite_program;
    if (p.id) return;
    p.id = link_program(kSpriteVertex, kSpriteFragment, fn);
    p.u_proj = gl.GetUniformLocation(p.id, "uProj");
    p.u_at = gl.GetUniformLocation(p.id, "uAt");
    p.u_box = gl.GetUniformLocation(p.id, "uBox");
    p.u_pixel = gl.GetUniformLocation(p.id, "uPixel");
    p.u_how = gl.GetUniformLocation(p.id, "uHow");
    p.u_uv = gl.GetUniformLocation(p.id, "uUv");
    p.u_part = gl.GetUniformLocation(p.id, "uPart");
    p.u_texels = gl.GetUniformLocation(p.id, "uTexels");
    p.u_color = gl.GetUniformLocation(p.id, "uColor");
    p.u_fog = gl.GetUniformLocation(p.id, "uFog");
    p.u_fog_color = gl.GetUniformLocation(p.id, "uFogColor");
    p.u_map = gl.GetUniformLocation(p.id, "uMap");
    gl.GenVertexArrays(1, &p.vao);
}

void draw_sprite(int64_t handle, const Object& o, const double world[16], const double view[16],
                 const double projection[16], const double planes[6][4], const GLint port[4]) {
    if (!(o.size > 0)) return;
    for (int i = 0; i < 16; i++)
        if (!std::isfinite(world[i])) {
            warn(label_of(handle) + ": the transform is not finite, not drawn");
            return;
        }
    double at[3];
    for (int row = 0; row < 3; row++)
        at[row] = view[row] * world[12] + view[4 + row] * world[13] + view[8 + row] * world[14] + view[12 + row];

    const Lookup look = lookup_of(o, ColorMap);
    GLuint picture = 0, sampler = 0;
    double repeat[2] = {1, 1}, offset[2] = {0, 0}, texels[2] = {1, 1};
    double color[3] = {o.color[0], o.color[1], o.color[2]};
    gl.ActiveTexture(GL_TEXTURE0);
    if (!look.nothing()) {
        GpuTexture& texture = gpu_texture(look);
        texture.last_frame = g_frame;
        if (texture.id) {
            picture = texture.id;
            glBindTexture(GL_TEXTURE_2D, picture);
            sampler = sampler_of(look, texture);
            texels[0] = std::max(texture.width, 1);
            texels[1] = std::max(texture.height, 1);
            for (int i = 0; i < 2; i++) { repeat[i] = look.repeat[i]; offset[i] = look.offset[i]; }
        } else {
            warn_no_picture(handle, ColorMap, name_of(look), texture.why_not);
            picture = checker_texture();
            color[0] = color[1] = color[2] = 255;
        }
    }
    double aspect = o.aspect;
    if (!(aspect > 0)) aspect = std::fabs(repeat[0]) * texels[0] / (std::fabs(repeat[1]) * texels[1]);
    if (!(aspect > 0) || !std::isfinite(aspect)) aspect = 1;
    double high = o.size, wide = o.size * aspect;
    if (o.world_units) {
        wide *= std::sqrt(world[0] * world[0] + world[1] * world[1] + world[2] * world[2]);
        high *= std::sqrt(world[4] * world[4] + world[5] * world[5] + world[6] * world[6]);
    }
    const double box[4] = {-o.anchor[0] * wide, -o.anchor[1] * high, (1 - o.anchor[0]) * wide, (1 - o.anchor[1]) * high};
    if (!g_preload && o.frustumculled) {
        const double reach = std::hypot(std::max(std::fabs(box[0]), std::fabs(box[2])), std::max(std::fabs(box[1]), std::fabs(box[3])));
        const double centre[3] = {world[12], world[13], world[14]};
        if (sphere_outside(centre, 0, reach, o.world_units, view, projection, planes, port[3])) {
            g_stats.culled++;
            return;
        }
    }

    sprite_program(g_drawing_fn);
    const SpriteProgram& p = g_context.sprite_program;
    gl.UseProgram(p.id);
    g_program_in_use = 0;
    GLfloat projection_f[16];
    for (int i = 0; i < 16; i++) projection_f[i] = (GLfloat)projection[i];
    gl.UniformMatrix4fv(p.u_proj, 1, GL_FALSE, projection_f);
    gl.Uniform4f(p.u_at, (GLfloat)at[0], (GLfloat)at[1], (GLfloat)at[2], 0);
    gl.Uniform4f(p.u_box, (GLfloat)box[0], (GLfloat)box[1], (GLfloat)box[2], (GLfloat)box[3]);
    gl.Uniform4f(p.u_pixel, (GLfloat)((projection[0] < 0 ? -2.0 : 2.0) / std::max(port[2], 1)),
                 (GLfloat)((projection[5] < 0 ? -2.0 : 2.0) / std::max(port[3], 1)), 0, 0);
    gl.Uniform4f(p.u_how, g_most, o.additive ? 1.0f : 0.0f, o.world_units ? 0.0f : 1.0f, picture ? 1.0f : 0.0f);
    gl.Uniform4f(p.u_uv, (GLfloat)repeat[0], (GLfloat)repeat[1], (GLfloat)offset[0], (GLfloat)offset[1]);
    double part[4];
    for (int i = 0; i < 2; i++) {
        part[i] = std::min(offset[i], offset[i] + repeat[i]);
        part[2 + i] = std::max(offset[i], offset[i] + repeat[i]);
    }
    gl.Uniform4f(p.u_part, (GLfloat)part[0], (GLfloat)part[1], (GLfloat)part[2], (GLfloat)part[3]);
    gl.Uniform4f(p.u_texels, (GLfloat)texels[0], (GLfloat)texels[1], look.mipmaps ? 1.0f : 0.0f, 0);
    const double bright = o.intensity / 255.0;
    gl.Uniform4f(p.u_color, (GLfloat)(color[0] * bright), (GLfloat)(color[1] * bright), (GLfloat)(color[2] * bright),
                 (GLfloat)o.opacity);
    gl.Uniform4f(p.u_fog, (GLfloat)g_fog.mode, g_fog.from, g_fog.to, g_fog.density);
    gl.Uniform4f(p.u_fog_color, g_fog.color[0], g_fog.color[1], g_fog.color[2], 0);
    if (picture) glBindTexture(GL_TEXTURE_2D, picture);
    gl.BindSampler(0, sampler);
    gl.Uniform1i(p.u_map, 0);
    if (o.additive) gl.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
    else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    if (!o.depthtest) glDisable(GL_DEPTH_TEST);
    gl.BindVertexArray(p.vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    if (!o.depthtest) glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    gl.BindSampler(0, 0);
    g_stats.draw_calls++;
    g_stats.triangles += 2;
}

// Draws a "lines" or a "points" node in one call and leaves the depth test on.
void draw_marks(int64_t handle, const Object& o, const double world[16], const double view[16],
                const double projection[16], const GLint port[4]) {
    const bool lines = o.kind == Kind::Lines;
    const size_t vertices = o.positions.size() / 3;
    const double size = lines ? o.width : o.size;
    if (vertices == 0 || (!(size > 0) && !g_preload)) return;
    for (int i = 0; i < 16; i++)
        if (!std::isfinite(world[i])) {
            warn(label_of(handle) + ": the transform is not finite, not drawn");
            return;
        }
    double model_view[16], mvp[16];
    mat4_multiply(model_view, view, world);
    mat4_multiply(mvp, projection, model_view);

    GpuMarks& g = gpu_marks(handle, lines);
    gl.BindVertexArray(g.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER, g.buffer);
    // Dashes in pixels are measured on the screen, so they hold for one view.
    const bool on_screen = lines && o.dash > 0 && !o.world_dash;
    std::vector<double> seen;
    if (on_screen) {
        seen.assign(mvp, mvp + 16);
        seen.push_back(port[2]);
        seen.push_back(port[3]);
    }
    if (g.revision != o.revision || g.seen != seen || !g.made) {
        std::vector<float> records;
        if (lines) {
            g.drawn = line_records(o, on_screen ? mvp : nullptr, port[2], port[3], records);
            g.count = records.size() / kLineFloats >= 4 ? (GLsizei)(records.size() / kLineFloats - 3) : 0;
        } else {
            const bool tinted = o.colors.size() == vertices * 3, sized = o.factors.size() == vertices;
            records.resize(vertices * kPointFloats);
            for (size_t i = 0; i < vertices; i++) {
                float* r = &records[i * kPointFloats];
                for (int axis = 0; axis < 3; axis++) {
                    r[axis] = (float)o.positions[i * 3 + axis];
                    r[4 + axis] = tinted ? (float)(o.colors[i * 3 + axis] / 255.0) : 1.0f;
                }
                r[3] = sized ? (float)o.factors[i] : 1.0f;
            }
            g.drawn = (int64_t)vertices;
            g.count = (GLsizei)vertices;
        }
        gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(records.size() * sizeof(float)), records.data(), GL_DYNAMIC_DRAW);
        g.revision = o.revision;
        g.seen = seen;
        g.made = true;
    }
    if (g.count == 0 || g.drawn == 0) return;

    MarksProgram& p = lines ? g_context.line_program : g_context.point_program;
    marks_program(p, lines ? kLineVertex : kPointVertex, lines ? kLineFragment : kPointFragment, g_drawing_fn);
    gl.UseProgram(p.id);
    g_program_in_use = 0;
    GLfloat mvp_f[16];
    for (int i = 0; i < 16; i++) mvp_f[i] = (GLfloat)mvp[i];
    gl.UniformMatrix4fv(p.u_mvp, 1, GL_FALSE, mvp_f);
    gl.Uniform4f(p.u_port, (GLfloat)port[0], (GLfloat)port[1], (GLfloat)port[2], (GLfloat)port[3]);
    gl.Uniform4f(p.u_size, (GLfloat)size, o.world_units ? 1.0f : 0.0f, (GLfloat)(0.5 * port[3] * std::fabs(projection[5])),
                 lines && o.butt ? 1.0f : 0.0f);
    gl.Uniform4f(p.u_depth_row, (GLfloat)-model_view[2], (GLfloat)-model_view[6], (GLfloat)-model_view[10], (GLfloat)-model_view[14]);
    if (lines) {
        const double period = o.dash + (o.gap > 0 ? o.gap : o.dash);
        gl.Uniform4f(p.u_dash, (GLfloat)o.dash, (GLfloat)period, (GLfloat)(period > 0 ? std::fmod(o.dashoffset, period) : 0.0),
                     o.world_dash ? 1.0f : 0.0f);
    }
    const bool tinted = o.colors.size() == vertices * 3;
    const double bright = o.intensity / 255.0;
    gl.Uniform4f(p.u_color, (GLfloat)((tinted ? 255.0 : o.color[0]) * bright), (GLfloat)((tinted ? 255.0 : o.color[1]) * bright),
                 (GLfloat)((tinted ? 255.0 : o.color[2]) * bright), (GLfloat)o.opacity);
    gl.Uniform4f(p.u_how, g_most, o.additive ? 1.0f : 0.0f, lines ? (o.butt ? 1.0f : 0.0f) : (o.square ? 1.0f : 0.0f),
                 (GLfloat)o.soft);
    gl.Uniform4f(p.u_fog, (GLfloat)g_fog.mode, g_fog.from, g_fog.to, g_fog.density);
    gl.Uniform4f(p.u_fog_color, g_fog.color[0], g_fog.color[1], g_fog.color[2], 0);
    if (o.additive) gl.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
    else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    if (!o.depthtest) glDisable(GL_DEPTH_TEST);
    gl.DrawArraysInstanced(GL_TRIANGLES, 0, 6, g.count);
    if (!o.depthtest) glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    g_stats.draw_calls++;
    g_stats.triangles += g.drawn * 2;
}

// Draws the visible meshes of `root` and below into the viewport that is set:
// first the ones that cover what is behind them, the nearest first, then the
// see-through ones, the farthest first.
void draw_tree(int64_t root, const double root_world[16], const double view[16],
               const double projection[16], View mode) {
    g_shadows_wanted = mode == View::Materials;
    collect_lights(root, view, projection);
    make_shadows(root);

    GLboolean blend_before = glIsEnabled(GL_BLEND);
    GLint unit_before = GL_TEXTURE0, textures_before[kMapSlots] = {0, 0, 0, 0, 0};
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_before);
    for (int slot = 0; slot < kMapSlots; slot++) {
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + slot));
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures_before[slot]);
    }
    gl.ActiveTexture(GL_TEXTURE0);
    auto put_back = [&]() {
        glFrontFace(GL_CCW);
        glBlendFunc(GL_ONE, GL_ZERO);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        g_cut = 0.0f;
        if (blend_before) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        for (int slot = 0; slot < kMapSlots; slot++) {
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + slot));
            glBindTexture(GL_TEXTURE_2D, (GLuint)textures_before[slot]);
        }
        gl.ActiveTexture((GLenum)unit_before);
        gl.BindVertexArray(0);
        gl.UseProgram(0);
        g_program_in_use = 0;
        g_stats.programs = 1 + (int64_t)g_context.lit.size() + (g_context.outline.id ? 1 : 0);
    };

    try {
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        if (mode == View::Wireframe || mode == View::Overdraw) glDisable(GL_CULL_FACE);
        if (mode == View::Overdraw) {
            glDisable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
        }
        g_program_in_use = 0;
        use_program(g_context.program);

        double planes[6][4];
        view_planes(view, projection, planes);
        GLint port[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, port);
        std::vector<Item> solid, glassy, emitters;
        std::vector<Visit> pending;
        {
            Visit first;
            first.handle = root;
            std::memcpy(first.world, root_world, sizeof(first.world));
            pending.push_back(first);
        }
        while (!pending.empty()) {
            Visit at = pending.back();
            pending.pop_back();
            const Object* node = find(at.handle);
            if (!node || (!node->visible && !g_preload)) continue;
            if (node->kind == Kind::Mesh && at.handle == g_mirror_mesh) {
                // The mirror does not see itself.
            } else if (node->kind == Kind::Mesh) {
                if (outside_view(at.handle, *node, at.world, planes)) {
                    g_stats.culled++;
                    if (mode == View::Materials) check_pictures(node->material);
                } else {
                    Item item;
                    item.handle = at.handle;
                    std::memcpy(item.world, at.world, sizeof(item.world));
                    item.depth = -(view[2] * at.world[12] + view[6] * at.world[13] + view[10] * at.world[14] + view[14]);
                    const Object* material = find(node->material);
                    item.see_through = mode == View::Materials && material && material->kind != Kind::Normal &&
                                       (material->transparent || material->blend != 0);
                    (item.see_through ? glassy : solid).push_back(item);
                }
            } else if (node->kind == Kind::Emitter && mode == View::Materials) {
                Item item;
                item.handle = at.handle;
                std::memcpy(item.world, at.world, sizeof(item.world));
                emitters.push_back(item);
            } else if ((node->kind == Kind::Label || node->kind == Kind::Sprite) && mode == View::Materials) {
                Item item;
                item.handle = at.handle;
                std::memcpy(item.world, at.world, sizeof(item.world));
                item.depth = -(view[2] * at.world[12] + view[6] * at.world[13] + view[10] * at.world[14] + view[14]);
                item.see_through = true;
                glassy.push_back(item);
            } else if ((node->kind == Kind::Lines || node->kind == Kind::Points) && mode == View::Materials) {
                if (marks_outside(*node, at.world, view, projection, planes, port[3])) {
                    g_stats.culled++;
                } else {
                    Item item;
                    item.handle = at.handle;
                    std::memcpy(item.world, at.world, sizeof(item.world));
                    item.depth = -(view[2] * at.world[12] + view[6] * at.world[13] + view[10] * at.world[14] + view[14]);
                    item.see_through = true;
                    glassy.push_back(item);
                }
            }
            for (size_t i = node->children.size(); i-- > 0;) {
                const Object* child = find(node->children[i]);
                if (!child) continue;
                Visit next;
                next.handle = node->children[i];
                double local[16];
                local_matrix(*child, local);
                mat4_multiply(next.world, at.world, local);
                pending.push_back(next);
            }
        }
        // A depth that is not a number sorts as 0, so the order stays a strict one.
        auto key = [](const Item& i) { return std::isfinite(i.depth) ? i.depth : 0.0; };
        std::stable_sort(solid.begin(), solid.end(), [&](const Item& a, const Item& b) { return key(a) < key(b); });
        std::stable_sort(glassy.begin(), glassy.end(), [&](const Item& a, const Item& b) { return key(a) > key(b); });

        for (const Item& item : solid)
            if (const Object* mesh = find(item.handle)) draw_mesh(item.handle, *mesh, item.world, view, projection, mode);
        // The lines around the meshes that cover: after them, so most of a line
        // is hidden without being shaded, and before the see-through ones.
        if (mode == View::Materials) {
            for (const Item& item : solid) {
                const Object* mesh = find(item.handle);
                if (!mesh || !(mesh->outline > 0)) continue;
                draw_outline(item.handle, *mesh, item.world, view, projection, port[2], port[3]);
            }
        }
        if (!glassy.empty()) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            for (const Item& item : glassy) {
                const Object* mesh = find(item.handle);
                if (mesh && mesh->kind == Kind::Label) {
                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    draw_label(item.handle, *mesh, item.world, view, projection);
                    continue;
                }
                if (mesh && mesh->kind == Kind::Sprite) {
                    draw_sprite(item.handle, *mesh, item.world, view, projection, planes, port);
                    continue;
                }
                if (mesh && (mesh->kind == Kind::Lines || mesh->kind == Kind::Points)) {
                    draw_marks(item.handle, *mesh, item.world, view, projection, port);
                    continue;
                }
                const Object* material = mesh ? find(mesh->material) : nullptr;
                if (!material) continue;
                if (material->blend == 1) gl.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
                else if (material->blend == 2) gl.BlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
                else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                draw_mesh(item.handle, *mesh, item.world, view, projection, mode);
            }
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        if (!emitters.empty()) {
            glEnable(GL_BLEND);
            glDepthMask(GL_FALSE);
            glDisable(GL_CULL_FACE);
            for (const Item& item : emitters)
                if (const Object* emitter = find(item.handle)) draw_emitter(item.handle, *emitter, item.world, view, projection);
        }
        if (g_glassy_depths && !glassy.empty()) {
            // For the depth of field: the depths of see-through meshes where they are at least half opaque.
            const Stats counted = g_stats;
            glDisable(GL_BLEND);
            glEnable(GL_CULL_FACE);
            glDepthMask(GL_TRUE);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            g_cut = 0.5f;
            for (const Item& item : glassy) {
                const Object* mesh = find(item.handle);
                const Object* material = mesh ? find(mesh->material) : nullptr;
                if (material && material->blend == 0) draw_mesh(item.handle, *mesh, item.world, view, projection, mode);
            }
            g_cut = 0.0f;
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            const std::vector<std::string> warnings = g_stats.warnings;
            const int64_t warning_count = g_stats.warning_count;
            g_stats = counted;
            g_stats.warnings = warnings;
            g_stats.warning_count = warning_count;
        }
    } catch (...) {
        put_back();
        throw;
    }
    put_back();
}

// The GL state a drawing touches, taken when it is made and put back when
// it goes.
struct KeptState {
    GLboolean depth_test, cull_face, blend, depth_mask = GL_TRUE;
    GLint front_face = 0, cull_mode = 0, src_rgb = 0, dst_rgb = 0, src_alpha = 0, dst_alpha = 0;
    GLint viewport[4] = {0, 0, 0, 0}, program = 0, vao = 0, array_buffer = 0;
    GLint draw_framebuffer = 0, read_framebuffer = 0, renderbuffer = 0, pack = 4, unit = GL_TEXTURE0;
    GLint textures[kMapSlots + kMostShadows], samplers[kMapSlots + kMostShadows];
    GLint morph_texture = 0, morph_sampler = 0, skin_texture = 0, skin_sampler = 0;
    GLint env_texture = 0, env_sampler = 0;
    GLint depth_textures[kMostShadows], depth_samplers[kMostShadows];
    // the units of the colour pictures, kept only where the context has them
    bool tint_units = false;
    GLint tint_textures[kMostShadows], tint_samplers[kMostShadows];
    GLboolean seamless = GL_FALSE;
    GLfloat clear_color[4] = {0, 0, 0, 0}, offset_factor = 0, offset_units = 0;
    GLboolean offset_fill = GL_FALSE;

    KeptState() {
        depth_test = glIsEnabled(GL_DEPTH_TEST);
        cull_face = glIsEnabled(GL_CULL_FACE);
        blend = glIsEnabled(GL_BLEND);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
        glGetIntegerv(GL_FRONT_FACE, &front_face);
        glGetIntegerv(GL_CULL_FACE_MODE, &cull_mode);
        glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_alpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_alpha);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_framebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_framebuffer);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
        glGetIntegerv(GL_PACK_ALIGNMENT, &pack);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_color);
        offset_fill = glIsEnabled(GL_POLYGON_OFFSET_FILL);
        glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &offset_factor);
        glGetFloatv(GL_POLYGON_OFFSET_UNITS, &offset_units);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
        for (int slot = 0; slot < kMapSlots + kMostShadows; slot++) {
            textures[slot] = samplers[slot] = 0;
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + slot));
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[slot]);
            glGetIntegerv(GL_SAMPLER_BINDING, &samplers[slot]);
        }
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kMorphUnit));
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &morph_texture);
        glGetIntegerv(GL_SAMPLER_BINDING, &morph_sampler);
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kSkinUnit));
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &skin_texture);
        glGetIntegerv(GL_SAMPLER_BINDING, &skin_sampler);
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kEnvUnit));
        glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &env_texture);
        glGetIntegerv(GL_SAMPLER_BINDING, &env_sampler);
        for (int at = 0; at < kMostShadows; at++) {
            depth_textures[at] = depth_samplers[at] = 0;
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kDepthUnit + at));
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &depth_textures[at]);
            glGetIntegerv(GL_SAMPLER_BINDING, &depth_samplers[at]);
        }
        GLint units = 0;
        glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units);
        tint_units = units >= kTintUnit + kMostShadows;
        for (int at = 0; at < kMostShadows && tint_units; at++) {
            tint_textures[at] = tint_samplers[at] = 0;
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kTintUnit + at));
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &tint_textures[at]);
            glGetIntegerv(GL_SAMPLER_BINDING, &tint_samplers[at]);
        }
        gl.ActiveTexture((GLenum)unit);
#ifndef __EMSCRIPTEN__
        seamless = glIsEnabled(GL_TEXTURE_CUBE_MAP_SEAMLESS);
#endif
    }
    ~KeptState() {
        if (depth_test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (cull_face) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glDepthMask(depth_mask);
        glFrontFace((GLenum)front_face);
        glCullFace((GLenum)cull_mode);
        gl.BlendFuncSeparate((GLenum)src_rgb, (GLenum)dst_rgb, (GLenum)src_alpha, (GLenum)dst_alpha);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        gl.UseProgram((GLuint)program);
        gl.BindVertexArray((GLuint)vao);
        gl.BindBuffer(GL_ARRAY_BUFFER, (GLuint)array_buffer);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw_framebuffer);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read_framebuffer);
        gl.BindRenderbuffer(GL_RENDERBUFFER, (GLuint)renderbuffer);
        glPixelStorei(GL_PACK_ALIGNMENT, pack);
        glClearColor(clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
        if (offset_fill) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(offset_factor, offset_units);
        for (int slot = 0; slot < kMapSlots + kMostShadows; slot++) {
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + slot));
            glBindTexture(GL_TEXTURE_2D, glIsTexture((GLuint)textures[slot]) ? (GLuint)textures[slot] : 0);
            gl.BindSampler((GLuint)slot, (GLuint)samplers[slot]);
        }
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kMorphUnit));
        glBindTexture(GL_TEXTURE_2D, glIsTexture((GLuint)morph_texture) ? (GLuint)morph_texture : 0);
        gl.BindSampler((GLuint)kMorphUnit, (GLuint)morph_sampler);
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kSkinUnit));
        glBindTexture(GL_TEXTURE_2D, glIsTexture((GLuint)skin_texture) ? (GLuint)skin_texture : 0);
        gl.BindSampler((GLuint)kSkinUnit, (GLuint)skin_sampler);
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kEnvUnit));
        glBindTexture(GL_TEXTURE_CUBE_MAP, glIsTexture((GLuint)env_texture) ? (GLuint)env_texture : 0);
        gl.BindSampler((GLuint)kEnvUnit, (GLuint)env_sampler);
        for (int at = 0; at < kMostShadows; at++) {
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kDepthUnit + at));
            glBindTexture(GL_TEXTURE_2D, glIsTexture((GLuint)depth_textures[at]) ? (GLuint)depth_textures[at] : 0);
            gl.BindSampler((GLuint)(kDepthUnit + at), (GLuint)depth_samplers[at]);
        }
        for (int at = 0; at < kMostShadows && tint_units; at++) {
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + kTintUnit + at));
            glBindTexture(GL_TEXTURE_2D, glIsTexture((GLuint)tint_textures[at]) ? (GLuint)tint_textures[at] : 0);
            gl.BindSampler((GLuint)(kTintUnit + at), (GLuint)tint_samplers[at]);
        }
        gl.ActiveTexture((GLenum)unit);
#ifndef __EMSCRIPTEN__
        if (seamless) glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS); else glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
#endif
    }
    KeptState(const KeptState&) = delete;
    KeptState& operator=(const KeptState&) = delete;
};

// A picture of its own to draw into. While it lives it is the bound
// framebuffer; when it goes, the window's framebuffer and the GL state that a
// drawing changes are as they were.
struct Picture {
    GLuint framebuffer = 0, color = 0, depth = 0;
    int width = 0, height = 0;
    GLint old_viewport[4] = {0, 0, 0, 0};
    GLboolean old_depth = GL_FALSE, old_cull = GL_FALSE, old_blend = GL_FALSE;

    Picture(int w, int h, const char* fn) : width(w), height(h) {
        GLint limit = 0;
        glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &limit);
        if (w < 1 || h < 1) fail(fn, "a picture needs a width and a height of at least 1");
        if (w > limit || h > limit)
            fail(fn, "this GL context draws pictures up to " + std::to_string(limit) + " pixels a side");
        glGetIntegerv(GL_VIEWPORT, old_viewport);
        old_depth = glIsEnabled(GL_DEPTH_TEST);
        old_cull = glIsEnabled(GL_CULL_FACE);
        old_blend = glIsEnabled(GL_BLEND);
        gl.GenFramebuffers(1, &framebuffer);
        gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        gl.GenRenderbuffers(1, &color);
        gl.BindRenderbuffer(GL_RENDERBUFFER, color);
        gl.RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        gl.GenRenderbuffers(1, &depth);
        gl.BindRenderbuffer(GL_RENDERBUFFER, depth);
        gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        gl.BindRenderbuffer(GL_RENDERBUFFER, 0);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            release();
            fail(fn, "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h));
        }
    }
    ~Picture() { release(); }
    Picture(const Picture&) = delete;
    Picture& operator=(const Picture&) = delete;

    void release() {
        if (!framebuffer) return;
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl.DeleteFramebuffers(1, &framebuffer);
        gl.DeleteRenderbuffers(1, &color);
        gl.DeleteRenderbuffers(1, &depth);
        framebuffer = 0;
        glViewport(old_viewport[0], old_viewport[1], old_viewport[2], old_viewport[3]);
        if (old_depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (old_cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        if (old_blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    }

    // The picture as a PNG, top row first, every pixel opaque.
    void write_png(const std::string& path, const char* fn) {
        std::vector<unsigned char> pixels((size_t)width * (size_t)height * 4u);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        SDL_Surface* surface = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32);
        if (!surface) fail(fn, SDL_GetError());
        for (int y = 0; y < height; y++) {
            const unsigned char* from = pixels.data() + (size_t)(height - 1 - y) * (size_t)width * 4u;
            unsigned char* to = (unsigned char*)surface->pixels + (size_t)y * (size_t)surface->pitch;
            std::memcpy(to, from, (size_t)width * 4u);
            for (int x = 0; x < width; x++) to[x * 4 + 3] = 255;
        }
        bool ok = IMG_SavePNG(surface, path.c_str());
        std::string why = ok ? "" : SDL_GetError();
        SDL_DestroySurface(surface);
        if (!ok) fail(fn, "cannot write " + path + ": " + why);
    }
};

// A context to draw a picture in: the GL window's when there is one.
void picture_context(const char* fn) {
    if (!gl_is_active() || !SDL_GL_GetCurrentContext()) use_hidden_context(fn);
    sync_context(fn);
}

const Object& checked_scene(int64_t handle, const char* fn) {
    const Object& root = object_at(handle, fn);
    if (root.kind != Kind::Scene)
        fail(fn, "the first argument must be a \"scene\", " + std::to_string(handle) +
                 " is a \"" + kind_name(root.kind) + "\"");
    return root;
}

const Object& checked_camera(int64_t handle, const char* fn) {
    const Object& camera = object_at(handle, fn);
    if (!is_camera(camera.kind))
        fail(fn, "the second argument must be a camera, " + std::to_string(handle) +
                 " is a \"" + kind_name(camera.kind) + "\"");
    return camera;
}

// The view matrix of an eye at `eye` that looks against the unit vector
// `from`, which must not be parallel to `up`.
void look_from(double view[16], const double eye[3], const double from[3], const double up[3]) {
    const double z[3] = {from[0], from[1], from[2]};
    double x[3] = {up[1]*z[2] - up[2]*z[1], up[2]*z[0] - up[0]*z[2], up[0]*z[1] - up[1]*z[0]};
    double xl = std::sqrt(x[0]*x[0] + x[1]*x[1] + x[2]*x[2]);
    for (double& c : x) c /= xl;
    double y[3] = {z[1]*x[2] - z[2]*x[1], z[2]*x[0] - z[0]*x[2], z[0]*x[1] - z[1]*x[0]};
    const double* axes[3] = {x, y, z};
    for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 3; col++) view[col*4 + row] = axes[row][col];
        view[12 + row] = -(axes[row][0]*eye[0] + axes[row][1]*eye[1] + axes[row][2]*eye[2]);
        view[row*4 + 3] = 0;
    }
    view[15] = 1;
}

// The view in the mirror that the plane of `mesh` is, for an eye with `view` and
// `projection`: the eye is reflected and looks through the rectangle of the
// plane, whose texture coordinates then fit the picture. The near plane is the
// mirror. False when the eye sees only its back or there is nothing to see.
bool mirror_matrices(const Object& mesh, const double world[16], const double view[16], const double projection[16],
                     double out_projection[16], double out_view[16]) {
    const Object& plane = *find(mesh.geometry);
    double eye_world[16], right[3], up[3], normal[3];
    if (!mat4_invert(eye_world, view)) return false;
    double wide = 0, high = 0;
    for (int i = 0; i < 3; i++) { wide += world[i] * world[i]; high += world[4 + i] * world[4 + i]; }
    wide = std::sqrt(wide);
    high = std::sqrt(high);
    if (!(wide > 0) || !(high > 0)) return false;
    for (int i = 0; i < 3; i++) { right[i] = world[i] / wide; up[i] = world[4 + i] / high; }
    for (int i = 0; i < 3; i++) normal[i] = right[(i + 1) % 3] * up[(i + 2) % 3] - right[(i + 2) % 3] * up[(i + 1) % 3];
    if (normal[0] * world[8] + normal[1] * world[9] + normal[2] * world[10] < 0) for (double& n : normal) n = -n;
    const double half_w = plane.width * 0.5 * wide, half_h = plane.height * 0.5 * high;

    // The picture's own axes: x against the plane's, as seen from behind it.
    const double axes[3][3] = {{-right[0], -right[1], -right[2]}, {up[0], up[1], up[2]}, {-normal[0], -normal[1], -normal[2]}};
    const bool flat = projection[15] != 0;
    double place[3], distance = 0, far_plane = 0;
    if (!flat) {
        for (int i = 0; i < 3; i++) distance += (eye_world[12 + i] - world[12 + i]) * normal[i];
        if (!(distance > 0) || !std::isfinite(distance)) return false;
        for (int i = 0; i < 3; i++) place[i] = eye_world[12 + i] - 2 * distance * normal[i];
        far_plane = projection[14] / (projection[10] + 1);
    } else {
        for (int i = 0; i < 3; i++) place[i] = world[12 + i];
        far_plane = (projection[14] - 1) / projection[10];
    }
    for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 3; col++) out_view[col * 4 + row] = axes[row][col];
        out_view[12 + row] = -(axes[row][0] * place[0] + axes[row][1] * place[1] + axes[row][2] * place[2]);
        out_view[row * 4 + 3] = 0;
    }
    out_view[15] = 1;
    for (int i = 0; i < 16; i++) out_projection[i] = 0;
    if (!flat) {
        double mid[2] = {out_view[12], out_view[13]};
        for (int i = 0; i < 3; i++) { mid[0] += axes[0][i] * world[12 + i]; mid[1] += axes[1][i] * world[12 + i]; }
        const double front = std::max(distance, 1e-5), back = front + std::fabs(far_plane);
        out_projection[0] = -front / half_w;
        out_projection[5] = front / half_h;
        out_projection[8] = -mid[0] / half_w;
        out_projection[9] = mid[1] / half_h;
        out_projection[10] = -(back + front) / (back - front);
        out_projection[11] = -1;
        out_projection[14] = -2 * back * front / (back - front);
    } else {
        // All rays are parallel: a point goes back along them to the plane.
        double ray[3], along[3], dot = 0;
        for (int i = 0; i < 3; i++) { ray[i] = -eye_world[8 + i]; dot += ray[i] * normal[i]; }
        if (!(dot < 0)) return false;
        for (int i = 0; i < 3; i++) ray[i] -= 2 * dot * normal[i];
        for (int row = 0; row < 3; row++) along[row] = axes[row][0] * ray[0] + axes[row][1] * ray[1] + axes[row][2] * ray[2];
        const double back = std::max(std::fabs(far_plane), 1e-5);
        out_projection[0] = -1 / half_w;
        out_projection[8] = along[0] / along[2] / half_w;
        out_projection[5] = 1 / half_h;
        out_projection[9] = -along[1] / along[2] / half_h;
        out_projection[10] = -2 / back;
        out_projection[14] = -1;
        out_projection[15] = 1;
    }
    for (int i = 0; i < 16; i++) if (!std::isfinite(out_projection[i]) || !std::isfinite(out_view[i])) return false;
    return true;
}

// The textures below `root` whose pictures the engine draws, those of cameras
// first, so that a mirror shows them as they are now.
std::vector<int64_t> drawn_textures(int64_t root) {
    std::vector<int64_t> found, pending = {root};
    while (!pending.empty()) {
        const Object* node = find(pending.back());
        pending.pop_back();
        if (!node || (!node->visible && !g_preload)) continue;
        pending.insert(pending.end(), node->children.begin(), node->children.end());
        const Object* material = node->kind == Kind::Mesh ? find(node->material) : node->kind == Kind::Sprite ? node : nullptr;
        if (!material) continue;
        for (int slot = 0; slot < kMapSlots; slot++) {
            if (material->maps[slot].texture == 0 || !reads_slot(*material, slot)) continue;
            const int64_t t = lookup_of(*material, slot).drawn;
            if (t != 0 && std::find(found.begin(), found.end(), t) == found.end()) found.push_back(t);
        }
    }
    std::stable_partition(found.begin(), found.end(), [](int64_t t) { return find(t)->picture_camera != 0; });
    return found;
}

// Draws the pictures of the textures below `root`, each once, those a picture
// itself shows before it. `view` and `projection` are what the mirrors are seen
// with, or null.
void draw_targets_below(int64_t root, const double* view, const double* projection, std::vector<int64_t>& seen) {
    std::vector<int64_t> now;
    for (int64_t t : drawn_textures(root))
        if (std::find(seen.begin(), seen.end(), t) == seen.end()) { now.push_back(t); seen.push_back(t); }
    for (int64_t handle : now) {
        const Object& texture = *find(handle);
        {
            const GpuTarget& kept = gpu_target(handle);
            if (!kept.shown.id || (kept.drawn && !texture.picture_live && kept.edit == texture.picture_edit)) continue;
        }
        const int64_t scene_handle = texture.picture_scene != 0 ? texture.picture_scene : root;
        const Object* scene = find(scene_handle);
        const Object* from = find(texture.picture_mirror != 0 ? texture.picture_mirror : texture.picture_camera);
        if (!scene || !from) {
            warn(label_of(handle) + ": its " + (!scene ? "scene" : texture.picture_mirror != 0 ? "mirror" : "camera") +
                 " is freed, its picture stays as it was");
            continue;
        }
        double own_projection[16], own_view[16], root_world[16];
        if (texture.picture_mirror != 0) {
            const Object* geometry = find(from->geometry);
            if (!geometry || geometry->kind != Kind::Plane) {
                warn(label_of(handle) + ": the mirror " + label_of(texture.picture_mirror) + " has no \"plane\", its picture stays as it was");
                continue;
            }
            if (!view) continue;
            double world[16], planes[6][4];
            world_matrix(texture.picture_mirror, world);
            view_planes(view, projection, planes);
            if (outside_view(texture.picture_mirror, *from, world, planes) ||
                !mirror_matrices(*from, world, view, projection, own_projection, own_view)) continue;
        } else {
            camera_matrices(*from, texture.picture_camera, (double)texture.picture_width / texture.picture_height,
                            own_projection, own_view, g_drawing_fn);
        }
        draw_targets_below(scene_handle, own_view, own_projection, seen);
        world_matrix(scene_handle, root_world);

        GpuTarget& t = gpu_target(handle);
        const GLuint into = t.shown.id == t.pictures[0] ? t.pictures[1] : t.pictures[0];
        gl.BindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, into, 0);
        glViewport(0, 0, t.width, t.height);
        glDepthMask(GL_TRUE);
        clear_to(scene->background, View::Materials);
        struct Mirrored {
            int64_t before = g_mirror_mesh;
            explicit Mirrored(int64_t mesh) { g_mirror_mesh = mesh; }
            ~Mirrored() { g_mirror_mesh = before; }
        };
        {
            const Mirrored mirrored(texture.picture_mirror);
            if (scene->kind == Kind::Scene) draw_backdrop(scene_handle, *scene, View::Materials, own_view, own_projection);
            draw_tree(scene_handle, root_world, own_view, own_projection, View::Materials);
        }
        // See-through surfaces leave their share in the alpha, the picture is opaque.
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        t.shown.id = into;
        t.shown.mips = false;
        t.drawn = true;
        t.edit = texture.picture_edit;
        g_stats.targets++;
    }
}

// Draws the pictures the drawing of `root` shows, before it. They count in
// "targets", "target_calls", the shadows and the warnings, in nothing else.
void draw_targets(int64_t root, const double* view, const double* projection, View mode) {
    if (mode != View::Materials) return;
    GLint framebuffer = 0, viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_VIEWPORT, viewport);
    std::vector<int64_t> seen;
    draw_targets_below(root, view, projection, seen);
    gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)framebuffer);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    if (g_stats.targets == 0) return;
    Stats rest;
    rest.targets = g_stats.targets;
    rest.target_calls = g_stats.draw_calls;
    rest.shadow_maps = g_stats.shadow_maps;
    rest.shadow_calls = g_stats.shadow_calls;
    rest.warnings = g_stats.warnings;
    rest.warning_count = g_stats.warning_count;
    g_stats = rest;
}

// What the camera's lens does to a finished picture.
struct Lens {
    bool on = false;
    double exposure = 1, gamma = 1, vignette = 0, bloom = 0, threshold = 1, radius = 0.5, aperture = 0, focus = 10;
    int tonemap = 0, antialias = 0, samples = 4;
    // The drawn look. `look` is true when dots, lines or grain are drawn.
    bool look = false;
    double posterize = 0;
    double dots = 0, dot_size = 8, dot_angle = 45, dot_range = 1, ink[3] = {0, 0, 0};
    double lines = 0, lines_radius = 0.4, lines_set = 0, lines_at[2] = {0.5, 0.5}, lines_color[3] = {0, 0, 0};
    double grain = 0, grain_size = 2, grain_set = 0;
    double occlusion = 0, occlusion_radius = 0.5;
};

Lens lens_of(const Object& camera, View mode) {
    Lens l;
    l.exposure = camera.exposure;
    l.gamma = camera.gamma;
    l.vignette = camera.vignette;
    l.bloom = camera.bloom;
    l.threshold = camera.bloomthreshold;
    l.radius = camera.bloomradius;
    l.aperture = camera.aperture;
    l.focus = camera.focus;
    l.tonemap = camera.tonemap;
    l.antialias = camera.antialias;
    l.samples = camera.samples;
    l.occlusion = camera.occlusion;
    l.occlusion_radius = camera.occlusionradius;
    l.on = mode == View::Materials && (l.exposure != 1 || l.gamma != 1 || l.vignette > 0 || l.bloom > 0 ||
                                       l.aperture > 0 || l.tonemap != 0 || l.antialias != 0 || l.occlusion > 0);
    l.posterize = camera.posterize;
    l.dots = camera.halftone;
    l.dot_size = camera.halftonesize;
    l.dot_angle = camera.halftoneangle;
    l.dot_range = camera.halftonerange;
    l.lines = camera.speedlines;
    l.lines_radius = camera.speedradius;
    l.grain = camera.grain;
    l.grain_size = camera.grainsize;
    for (int i = 0; i < 3; i++) {
        l.ink[i] = camera.halftonecolor[i] / 255.0;
        l.lines_color[i] = camera.speedcolor[i] / 255.0;
    }
    l.lines_at[0] = camera.speedcenter[0];
    l.lines_at[1] = camera.speedcenter[1];
    // The clock is read only where a rate asks for it, so a camera without one
    // draws the same lines and the same grain whatever the clock says.
    l.lines_set = std::floor(camera.speedseed + (camera.speedrate > 0 ? clock_now() * camera.speedrate : 0.0));
    l.grain_set = camera.grainspeed > 0 ? std::floor(clock_now() * camera.grainspeed) : 0.0;
    if (mode == View::Materials) {
        l.look = l.dots > 0 || l.lines > 0 || l.grain > 0;
        if (l.look || l.posterize > 0) l.on = true;
    }
    return l;
}

const char* kLensVertex =
    "out vec2 vUv;\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "    vUv = p;\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

// uLens: aperture / 100, focus, the largest radius as a part of the height, the height in pixels.
// uProj: the two numbers of the projection that turn a depth into a distance, 1 for orthographic, far.
const char* kLensSpread =
    "uniform sampler2D uDepth;\n"
    "uniform vec4 uLens;\n"
    "uniform vec4 uProj;\n"
    "float distanceOf(float z) {\n"
    "    if (z >= 1.0) return uProj.w;\n"
    "    float ndc = z * 2.0 - 1.0;\n"
    "    return uProj.z > 0.5 ? (uProj.y - ndc) / uProj.x : uProj.y / (ndc + uProj.x);\n"
    "}\n"
    "float blurOf(float d) { return uLens.x * (1.0 - uLens.y / max(d, 1e-6)); }\n";

// The blur of the nearest and of the farthest surface in a tile of uTile.x
// pixels a side, each as a part of the largest radius, below 0 nearer than
// the focus, moved from -1..1 to 0..1.
const char* kLensReach =
    "uniform vec4 uTile;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    int side = int(uTile.x);\n"
    "    ivec2 from = ivec2(gl_FragCoord.xy) * side;\n"
    "    ivec2 to = min(from + ivec2(side), textureSize(uDepth, 0));\n"
    "    float low = 1.0;\n"
    "    float high = 0.0;\n"
    "    for (int y = from.y; y < to.y; y++) {\n"
    "        for (int x = from.x; x < to.x; x++) {\n"
    "            float z = texelFetch(uDepth, ivec2(x, y), 0).r;\n"
    "            low = min(low, z);\n"
    "            high = max(high, z);\n"
    "        }\n"
    "    }\n"
    "    vec2 blur = vec2(blurOf(distanceOf(low)), blurOf(distanceOf(high)));\n"
    "    fragColor = vec4(clamp(blur / uLens.z, -1.0, 1.0) * 0.5 + 0.5, 0.0, 1.0);\n"
    "}\n";

// The same over a tile and its eight neighbours.
const char* kLensReachWide =
    "uniform sampler2D uColor;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    ivec2 last = textureSize(uColor, 0) - ivec2(1);\n"
    "    vec2 both = texelFetch(uColor, p, 0).rg;\n"
    "    for (int y = -1; y <= 1; y++) {\n"
    "        for (int x = -1; x <= 1; x++) {\n"
    "            vec2 tile = texelFetch(uColor, clamp(p + ivec2(x, y), ivec2(0), last), 0).rg;\n"
    "            both = vec2(min(both.x, tile.x), max(both.y, tile.y));\n"
    "        }\n"
    "    }\n"
    "    fragColor = vec4(both, 0.0, 1.0);\n"
    "}\n";

// The samples lie on a spiral. One that spreads less far than it lies away
// leaves the average as it is, so the spiral ends where no surface around can
// reach the pixel: a nearer one by its own blur, a farther one by at most
// twice the blur of the pixel. The 0.008 is twice what uReach loses in 8 bits.
const char* kLensBlur =
    "in vec2 vUv;\n"
    "uniform sampler2D uColor;\n"
    "uniform sampler2D uReach;\n"
    "uniform vec4 uTexel;\n"
    "uniform vec4 uTile;\n"
    "out vec4 fragColor;\n"
    "float distanceAt(vec2 uv) { return distanceOf(textureLod(uDepth, uv, 0.0).r); }\n"
    "float spread(float d) { return min(abs(blurOf(d)), uLens.z) * uLens.w; }\n"
    "void main() {\n"
    "    float most = uLens.z * uLens.w;\n"
    "    float here = distanceAt(vUv);\n"
    "    float own = spread(here);\n"
    "    vec2 around = texelFetch(uReach, ivec2(gl_FragCoord.xy) / int(uTile.x), 0).rg * 2.0 - 1.0;\n"
    "    float reach = max(-around.x * most, max(own, min(own * 2.0, around.y * most)));\n"
    "    float end = min(most, reach + 0.008 * most + 0.5);\n"
    "    vec3 sum = textureLod(uColor, vUv, 0.0).rgb;\n"
    "    float count = 1.0;\n"
    "    float grow = max(most * most / 280.0, 0.25);\n"
    "    float radius = max(grow, 0.5);\n"
    "    float turn = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
    "    for (int i = 0; i < 160; i++) {\n"
    "        if (radius >= end) break;\n"
    "        vec2 at = vUv + vec2(cos(turn), sin(turn)) * uTexel.xy * radius;\n"
    "        at = (floor(at / uTexel.xy) + 0.5) * uTexel.xy;\n"
    "        float there = distanceAt(at);\n"
    "        float wide = spread(there);\n"
    "        if (there > here) wide = clamp(wide, 0.0, own * 2.0);\n"
    "        float share = smoothstep(radius - 0.5, radius + 0.5, wide);\n"
    "        sum += mix(sum / count, textureLod(uColor, at, 0.0).rgb, share);\n"
    "        count += 1.0;\n"
    "        radius += grow / radius;\n"
    "        turn += 2.39996323;\n"
    "    }\n"
    "    fragColor = vec4(sum / count, 1.0);\n"
    "}\n";

// uHow.x: 1 takes the part above the threshold uHow.y, 0 only makes the picture smaller.
const char* kLensDown =
    "in vec2 vUv;\n"
    "uniform sampler2D uColor;\n"
    "uniform vec4 uTexel;\n"
    "uniform vec4 uHow;\n"
    "out vec4 fragColor;\n"
    "vec3 bright(vec2 uv) {\n"
    "    vec3 c = min(texture(uColor, uv).rgb, vec3(64.0));\n"
    "    if (uHow.x < 0.5) return c;\n"
    "    float m = max(c.r, max(c.g, c.b));\n"
    "    return m > 0.0 ? c * (max(m - uHow.y, 0.0) / m) : vec3(0.0);\n"
    "}\n"
    "void main() {\n"
    "    vec2 d = uTexel.xy;\n"
    "    vec3 c = bright(vUv + vec2(-d.x, -d.y)) + bright(vUv + vec2(d.x, -d.y)) +\n"
    "             bright(vUv + vec2(-d.x, d.y)) + bright(vUv + vec2(d.x, d.y));\n"
    "    fragColor = vec4(c * 0.25, 1.0);\n"
    "}\n";

// The smaller picture uWide, spread by a tent, mixed with the one of this size by uHow.x.
const char* kLensUp =
    "in vec2 vUv;\n"
    "uniform sampler2D uColor;\n"
    "uniform sampler2D uWide;\n"
    "uniform vec4 uTexel;\n"
    "uniform vec4 uHow;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    vec2 d = uTexel.xy;\n"
    "    vec3 w = texture(uWide, vUv).rgb * 4.0;\n"
    "    w += (texture(uWide, vUv + vec2(d.x, 0.0)).rgb + texture(uWide, vUv - vec2(d.x, 0.0)).rgb +\n"
    "          texture(uWide, vUv + vec2(0.0, d.y)).rgb + texture(uWide, vUv - vec2(0.0, d.y)).rgb) * 2.0;\n"
    "    w += texture(uWide, vUv + d).rgb + texture(uWide, vUv - d).rgb +\n"
    "         texture(uWide, vUv + vec2(d.x, -d.y)).rgb + texture(uWide, vUv + vec2(-d.x, d.y)).rgb;\n"
    "    fragColor = vec4(mix(texture(uColor, vUv).rgb, w / 16.0, uHow.x), 1.0);\n"
    "}\n";

// uTone: exposure, the tone mapping (0, 1, 2), 1 / gamma, vignette. uGlow.x: bloom.
// uSize: half the width and half the height in pixels.
// With STEPS defined, uSteps.x is the number of steps of a channel less one.
const char* kLensLast =
    "in vec2 vUv;\n"
    "uniform sampler2D uColor;\n"
    "uniform sampler2D uWide;\n"
    "uniform vec4 uTone;\n"
    "uniform vec4 uGlow;\n"
    "uniform vec4 uSize;\n"
    "#ifdef STEPS\n"
    "uniform vec4 uSteps;\n"
    "#endif\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    vec3 c = texture(uColor, vUv).rgb;\n"
    "    if (uGlow.x > 0.0) c += uGlow.x * texture(uWide, vUv).rgb;\n"
    "    c *= uTone.x;\n"
    "    if (uTone.y > 1.5) c = clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);\n"
    "    else if (uTone.y > 0.5) c = c / (1.0 + c);\n"
    "    else c = min(c, vec3(1.0));\n"
    "    if (uTone.z != 1.0) c = pow(max(c, vec3(0.0)), vec3(uTone.z));\n"
    "#ifdef STEPS\n"
    "    c = floor(clamp(c, 0.0, 1.0) * uSteps.x + 0.5) / uSteps.x;\n"
    "#endif\n"
    "    if (uTone.w > 0.0) {\n"
    "        vec2 q = (vUv - 0.5) * 2.0 * uSize.xy;\n"
    "        c *= 1.0 - uTone.w * dot(q, q) / dot(uSize.xy, uSize.xy);\n"
    "    }\n"
    "    fragColor = vec4(c, 1.0);\n"
    "}\n";

// FXAA 3.11 (quality) on the finished 8-bit picture. A pixel without enough
// contrast to its four neighbours is passed on unchanged; one on an edge is
// read again, moved across the edge by at most three quarters of a pixel.
// uTexel: 1 / width, 1 / height, width, height.
const char* kLensFxaa =
    "uniform sampler2D uColor;\n"
    "uniform vec4 uTexel;\n"
    "out vec4 fragColor;\n"
    "float lumaOf(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    "vec3 pixelAt(ivec2 p) { return texelFetch(uColor, clamp(p, ivec2(0), ivec2(uTexel.zw) - ivec2(1)), 0).rgb; }\n"
    "float lumaAt(vec2 uv) { return lumaOf(texture(uColor, uv).rgb); }\n"
    "void main() {\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    vec3 own = pixelAt(p);\n"
    "    float lM = lumaOf(own);\n"
    "    float lN = lumaOf(pixelAt(p + ivec2(0, 1)));\n"
    "    float lS = lumaOf(pixelAt(p + ivec2(0, -1)));\n"
    "    float lE = lumaOf(pixelAt(p + ivec2(1, 0)));\n"
    "    float lW = lumaOf(pixelAt(p + ivec2(-1, 0)));\n"
    "    float most = max(lM, max(max(lN, lS), max(lE, lW)));\n"
    "    float range = most - min(lM, min(min(lN, lS), min(lE, lW)));\n"
    "    if (range < max(0.0312, most * 0.125)) { fragColor = vec4(own, 1.0); return; }\n"
    "    float lNW = lumaOf(pixelAt(p + ivec2(-1, 1)));\n"
    "    float lNE = lumaOf(pixelAt(p + ivec2(1, 1)));\n"
    "    float lSW = lumaOf(pixelAt(p + ivec2(-1, -1)));\n"
    "    float lSE = lumaOf(pixelAt(p + ivec2(1, -1)));\n"
    "    float lNS = lN + lS;\n"
    "    float lWE = lW + lE;\n"
    "    float lWest = lNW + lSW;\n"
    "    float lEast = lNE + lSE;\n"
    "    float acrossRows = abs(lWest - 2.0 * lW) + abs(lNS - 2.0 * lM) * 2.0 + abs(lEast - 2.0 * lE);\n"
    "    float acrossCols = abs(lNW + lNE - 2.0 * lN) + abs(lWE - 2.0 * lM) * 2.0 + abs(lSW + lSE - 2.0 * lS);\n"
    "    bool rows = acrossRows >= acrossCols;\n"
    "    float l1 = rows ? lS : lW;\n"
    "    float l2 = rows ? lN : lE;\n"
    "    float g1 = l1 - lM;\n"
    "    float g2 = l2 - lM;\n"
    "    float scaled = 0.25 * max(abs(g1), abs(g2));\n"
    "    float across = rows ? uTexel.y : uTexel.x;\n"
    "    float average = 0.5 * (l2 + lM);\n"
    "    if (abs(g1) >= abs(g2)) { across = -across; average = 0.5 * (l1 + lM); }\n"
    "    vec2 uv = (vec2(p) + 0.5) * uTexel.xy;\n"
    "    vec2 at = uv;\n"
    "    if (rows) at.y += across * 0.5; else at.x += across * 0.5;\n"
    "    vec2 along = rows ? vec2(uTexel.x, 0.0) : vec2(0.0, uTexel.y);\n"
    "    vec2 uv1 = at - along;\n"
    "    vec2 uv2 = at + along;\n"
    "    float end1 = lumaAt(uv1) - average;\n"
    "    float end2 = lumaAt(uv2) - average;\n"
    "    bool done1 = abs(end1) >= scaled;\n"
    "    bool done2 = abs(end2) >= scaled;\n"
    "    if (!done1) uv1 -= along;\n"
    "    if (!done2) uv2 += along;\n"
    "    for (int i = 2; i < 12; i++) {\n"
    "        if (done1 && done2) break;\n"
    "        if (!done1) end1 = lumaAt(uv1) - average;\n"
    "        if (!done2) end2 = lumaAt(uv2) - average;\n"
    "        done1 = abs(end1) >= scaled;\n"
    "        done2 = abs(end2) >= scaled;\n"
    "        float stride = i < 5 ? 1.0 : (i < 8 ? 1.5 : (i < 10 ? 2.0 : (i == 10 ? 4.0 : 8.0)));\n"
    "        if (!done1) uv1 -= along * stride;\n"
    "        if (!done2) uv2 += along * stride;\n"
    "    }\n"
    "    float d1 = rows ? uv.x - uv1.x : uv.y - uv1.y;\n"
    "    float d2 = rows ? uv2.x - uv.x : uv2.y - uv.y;\n"
    "    float nearEnd = d1 < d2 ? end1 : end2;\n"
    "    float edgeShare = (nearEnd < 0.0) != (lM < average) ? 0.5 - min(d1, d2) / (d1 + d2) : 0.0;\n"
    "    float sub = clamp(abs((2.0 * (lNS + lWE) + lWest + lEast) / 12.0 - lM) / range, 0.0, 1.0);\n"
    "    sub = (-2.0 * sub + 3.0) * sub * sub;\n"
    "    float share = clamp(max(edgeShare, sub * sub * 0.75), 0.0, 0.75);\n"
    "    vec2 last = uv;\n"
    "    if (rows) last.y += share * across; else last.x += share * across;\n"
    "    fragColor = vec4(texture(uColor, last).rgb, 1.0);\n"
    "}\n";

// The drawn look, on the finished picture in bytes: dots of ink whose size
// follows the darkness, lines of ink around a centre, and grain.
// uSize: width, height, half the diagonal in pixels.
// uDots: strength, the cell in pixels, cos and sin of the grid's angle. uInk: the ink, the range.
// uLines: strength, the free radius as a part of half the diagonal, the number of the set.
// uFrom: the centre of the lines in pixels. uLineColor: their ink.
// uGrain: strength, a grain in pixels, the number of the pattern.
const char* kLensLook =
    "uniform sampler2D uColor;\n"
    "uniform vec4 uSize;\n"
    "uniform vec4 uDots;\n"
    "uniform vec4 uInk;\n"
    "uniform vec4 uLines;\n"
    "uniform vec4 uFrom;\n"
    "uniform vec4 uLineColor;\n"
    "uniform vec4 uGrain;\n"
    "out vec4 fragColor;\n"
    "uint mixBits(uint x) {\n"
    "    x ^= x >> 16;\n"
    "    x *= 0x7FEB352Du;\n"
    "    x ^= x >> 15;\n"
    "    x *= 0x846CA68Bu;\n"
    "    x ^= x >> 16;\n"
    "    return x;\n"
    "}\n"
    "float chance(uint a, uint b) { return float(mixBits(a ^ mixBits(b + 0x9E3779B9u)) >> 8u) / 16777216.0; }\n"
    "float lumaOf(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    // How dark the picture is around the middle of a cell: 0 at the range and above, 1 at black.
    "float darkAt(vec2 centre) {\n"
    "    float q = uDots.y * 0.25;\n"
    "    vec3 c = texture(uColor, (centre + vec2(-q, -q)) / uSize.xy).rgb + texture(uColor, (centre + vec2(q, -q)) / uSize.xy).rgb +\n"
    "             texture(uColor, (centre + vec2(-q, q)) / uSize.xy).rgb + texture(uColor, (centre + vec2(q, q)) / uSize.xy).rgb;\n"
    "    return clamp((uInk.w - lumaOf(c * 0.25)) / uInk.w, 0.0, 1.0);\n"
    "}\n"
    // The share of the pixel `here` that the dot of the cell with the middle `cell` (in cells) covers.
    "float dotCover(vec2 cell, vec2 here) {\n"
    "    vec2 centre = vec2(uDots.z * cell.x - uDots.w * cell.y, uDots.w * cell.x + uDots.z * cell.y) * uDots.y + uSize.xy * 0.5;\n"
    "    float radius = uDots.y * sqrt(darkAt(centre) / 3.14159265);\n"
    "    return clamp(radius - distance(here, centre) + 0.5, 0.0, 1.0) * min(radius, 1.0);\n"
    "}\n"
    "float grainAt(vec2 at, uint set) {\n"
    "    vec2 cell = floor(at);\n"
    "    vec2 f = at - cell;\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    uint x = uint(int(cell.x));\n"
    "    uint y = uint(int(cell.y));\n"
    "    float a = chance(x * 73856093u ^ y * 19349663u, set);\n"
    "    float b = chance((x + 1u) * 73856093u ^ y * 19349663u, set);\n"
    "    float c = chance(x * 73856093u ^ (y + 1u) * 19349663u, set);\n"
    "    float d = chance((x + 1u) * 73856093u ^ (y + 1u) * 19349663u, set);\n"
    "    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "void main() {\n"
    "    vec2 here = gl_FragCoord.xy;\n"
    "    vec3 c = texelFetch(uColor, ivec2(here), 0).rgb;\n"
    "    if (uDots.x > 0.0) {\n"
    "        vec2 d = here - uSize.xy * 0.5;\n"
    "        vec2 g = vec2(uDots.z * d.x + uDots.w * d.y, uDots.z * d.y - uDots.w * d.x) / uDots.y;\n"
    "        vec2 first = floor(g - 0.5) + 0.5;\n"
    "        float cover = max(max(dotCover(first, here), dotCover(first + vec2(1.0, 0.0), here)),\n"
    "                          max(dotCover(first + vec2(0.0, 1.0), here), dotCover(first + vec2(1.0, 1.0), here)));\n"
    // The colour between the dots is lifted by what the dots take, so the picture keeps its brightness.
    "        float own = clamp((uInk.w - lumaOf(c)) / uInk.w, 0.0, 1.0);\n"
    "        vec3 paper = clamp(c + (c - uInk.rgb) * min(own / max(1.0 - own, 1e-4), 3.0), 0.0, 1.0);\n"
    "        c = mix(c, mix(paper, uInk.rgb, cover), uDots.x);\n"
    "    }\n"
    "    if (uLines.x > 0.0) {\n"
    "        vec2 d = here - uFrom.xy;\n"
    "        float far = length(d);\n"
    "        float turn = atan(d.y, d.x) / 6.2831853 + 0.5;\n"
    "        float slot = min(floor(turn * 360.0), 359.0);\n"
    "        uint key = uint(slot);\n"
    "        uint set = uint(uLines.z) * 4u;\n"
    "        float share = uLines.x * mix(0.2, 0.95, chance(key, set + 2u));\n"
    "        float start = uLines.y * (1.0 + 1.5 * chance(key, set + 1u) * chance(key, set + 1u));\n"
    "        float grown = clamp((far / uSize.z - start) / max(1.2 - start, 0.2), 0.0, 1.0);\n"
    "        float wide = 3.14159265 / 360.0 * share * grown;\n"
    "        float middle = (slot + 0.5 + (chance(key, set + 3u) - 0.5) * (1.0 - share)) / 360.0;\n"
    "        float off = abs(turn - middle) * 6.2831853;\n"
    "        float cover = clamp((wide - off) * far + 0.5, 0.0, 1.0) * clamp(wide * far, 0.0, 1.0);\n"
    "        if (chance(key, set) < 0.75) c = mix(c, uLineColor.rgb, cover);\n"
    "    }\n"
    "    if (uGrain.x > 0.0) {\n"
    "        vec2 at = here / uGrain.y;\n"
    "        uint set = uint(uGrain.z) * 2u;\n"
    "        float n = 0.7 * grainAt(at, set) + 0.3 * grainAt(at * 0.23 + 17.0, set + 1u);\n"
    "        c = clamp(c * (1.0 + uGrain.x * (n - 0.5)), 0.0, 1.0);\n"
    "    }\n"
    "    fragColor = vec4(c, 1.0);\n"
    "}\n";

// The place in the camera's space that a pixel of the depth picture shows.
// uProj: the two numbers of the projection that turn a depth into a distance, 1 for orthographic.
// uScale: the projection's x and y scales and its x and y parts of the depth (0, 5, 8, 9).
// uShift: the projection's x and y shifts (12, 13), the width and the height in pixels.
const char* kLensPlace =
    "uniform sampler2D uDepth;\n"
    "uniform vec4 uProj;\n"
    "uniform vec4 uScale;\n"
    "uniform vec4 uShift;\n"
    "float depthAt(ivec2 p) { return texelFetch(uDepth, p, 0).r; }\n"
    "bool inside(ivec2 p) { return all(greaterThanEqual(p, ivec2(0))) && all(lessThan(p, ivec2(uShift.zw))); }\n"
    "float distanceOf(float z) {\n"
    "    float ndc = z * 2.0 - 1.0;\n"
    "    return uProj.z > 0.5 ? (uProj.y - ndc) / uProj.x : uProj.y / (ndc + uProj.x);\n"
    "}\n"
    "vec3 placeAt(ivec2 p, float z) {\n"
    "    vec2 ndc = (vec2(p) + 0.5) / uShift.zw * 2.0 - 1.0;\n"
    "    float d = distanceOf(z);\n"
    "    float w = uProj.z > 0.5 ? 1.0 : d;\n"
    "    return vec3((ndc.x * w + uScale.z * d - uShift.x) / uScale.x, (ndc.y * w + uScale.w * d - uShift.y) / uScale.y, -d);\n"
    "}\n";

// The amount of ambient occlusion of each pixel, from sixteen pixels in a disc around it.
// uShade: the radius in units of the world, the largest radius in pixels.
const char* kLensShade =
    "uniform vec4 uShade;\n"
    "out vec4 fragColor;\n"
    // The way to the neighbour along `along` or the one against it, whichever is nearer in depth.
    "vec3 sideOf(vec3 here, ivec2 p, ivec2 along) {\n"
    "    ivec2 a = p + along;\n"
    "    ivec2 b = p - along;\n"
    "    bool hasA = inside(a) && depthAt(a) < 1.0;\n"
    "    bool hasB = inside(b) && depthAt(b) < 1.0;\n"
    "    vec3 toA = hasA ? placeAt(a, depthAt(a)) - here : vec3(0.0);\n"
    "    vec3 fromB = hasB ? here - placeAt(b, depthAt(b)) : vec3(0.0);\n"
    "    if (!hasA) return fromB;\n"
    "    if (!hasB) return toA;\n"
    "    return abs(toA.z) <= abs(fromB.z) ? toA : fromB;\n"
    "}\n"
    "void main() {\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    fragColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "    float z = depthAt(p);\n"
    "    if (z >= 1.0) return;\n"
    "    vec3 here = placeAt(p, z);\n"
    "    vec3 n = cross(sideOf(here, p, ivec2(1, 0)), sideOf(here, p, ivec2(0, 1)));\n"
    "    if (dot(n, n) <= 0.0) return;\n"
    "    n = normalize(n);\n"
    "    vec3 toward = uProj.z > 0.5 ? vec3(0.0, 0.0, 1.0) : -here;\n"
    "    if (dot(n, toward) < 0.0) n = -n;\n"
    "    float r = uShade.x;\n"
    "    float wide = min(r * uScale.y * 0.5 * uShift.w / (uProj.z > 0.5 ? 1.0 : -here.z), uShade.y);\n"
    "    if (wide < 1.0) return;\n"
    // The sixteen turns of a block of 4 x 4 pixels, in the order of a Bayer matrix.
    "    const float order[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);\n"
    "    float turn = 6.2831853 * (order[(p.x & 3) + 4 * (p.y & 3)] + 0.5) / 16.0;\n"
    "    float sum = 0.0;\n"
    "    for (int i = 0; i < 16; i++) {\n"
    "        vec2 off = vec2(cos(turn), sin(turn)) * (sqrt((float(i) + 0.5) / 16.0) * wide);\n"
    "        turn += 2.39996323;\n"
    "        ivec2 q = ivec2(floor(gl_FragCoord.xy + off));\n"
    "        if (q == p || !inside(q)) continue;\n"
    "        float zq = depthAt(q);\n"
    "        if (zq >= 1.0) continue;\n"
    "        vec3 v = placeAt(q, zq) - here;\n"
    "        float vv = dot(v, v);\n"
    "        if (vv >= r * r || vv <= 0.0) continue;\n"
    "        sum += max(dot(n, v) * inversesqrt(vv) - 0.1, 0.0) * (1.0 - vv / (r * r));\n"
    "    }\n"
    "    fragColor = vec4(min(sum / 7.2, 1.0), 0.0, 0.0, 1.0);\n"
    "}\n";

// The amounts blurred over nine pixels along x; with APPLY, along y, and the
// colour of the picture uColor darkened by them (uShade.z: the strength).
// A neighbour counts where its distance differs from the pixel's by less than 5 %.
const char* kLensShadeBlur =
    "out vec4 fragColor;\n"
    "float blurred(sampler2D amounts, ivec2 p, ivec2 along) {\n"
    "    float z = depthAt(p);\n"
    "    if (z >= 1.0) return 0.0;\n"
    "    float d = distanceOf(z);\n"
    "    float sum = 0.0;\n"
    "    float weight = 0.0;\n"
    "    for (int i = -4; i <= 4; i++) {\n"
    "        ivec2 q = p + along * i;\n"
    "        if (!inside(q)) continue;\n"
    "        float zq = depthAt(q);\n"
    "        if (zq >= 1.0 || abs(distanceOf(zq) - d) >= 0.05 * d) continue;\n"
    "        float w = exp(-float(i * i) / 8.0);\n"
    "        sum += w * texelFetch(amounts, q, 0).r;\n"
    "        weight += w;\n"
    "    }\n"
    "    return weight > 0.0 ? sum / weight : 0.0;\n"
    "}\n"
    "uniform sampler2D uColor;\n"
    "#ifdef APPLY\n"
    "uniform sampler2D uWide;\n"
    "uniform vec4 uShade;\n"
    "void main() {\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    vec3 c = texelFetch(uColor, p, 0).rgb;\n"
    "    float a = blurred(uWide, p, ivec2(0, 1));\n"
    "    fragColor = vec4(a > 0.0 ? c * (1.0 - uShade.z * a) : c, 1.0);\n"
    "}\n"
    "#else\n"
    "void main() {\n"
    "    fragColor = vec4(blurred(uColor, ivec2(gl_FragCoord.xy), ivec2(1, 0)), 0.0, 0.0, 1.0);\n"
    "}\n"
    "#endif\n";

const int kLargestLensSide = 8192;
// "msaa" draws pictures of at most this many samples (3840 x 2160 x 4).
const int64_t kMostLensSamples = 33177600;

void lens_texture(GLuint& texture, int w, int h, bool floats, bool smooth) {
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    if (floats) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, smooth ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void release_samples() {
    LensTarget& t = g_context.lens;
    if (t.many) gl.DeleteFramebuffers(1, &t.many);
    if (t.many_color) gl.DeleteRenderbuffers(1, &t.many_color);
    if (t.many_depth) gl.DeleteRenderbuffers(1, &t.many_depth);
    t.many = t.many_color = t.many_depth = 0;
    t.many_width = t.many_height = t.many_samples = t.many_drawn = 0;
}

// Gives back the pictures of the lens; the next drawing through it makes them again.
void release_lens() {
    LensTarget& t = g_context.lens;
    auto drop = [](LensStep& s) {
        if (s.texture) glDeleteTextures(1, &s.texture);
        if (s.framebuffer) gl.DeleteFramebuffers(1, &s.framebuffer);
        s = LensStep();
    };
    drop(t.scene);
    drop(t.sharp);
    drop(t.shown);
    drop(t.smoothed);
    drop(t.amounts);
    drop(t.amounts_wide);
    drop(t.shaded);
    drop(t.reach);
    drop(t.reach_wide);
    for (int i = 0; i < kLensLevels; i++) { drop(t.down[i]); drop(t.up[i]); }
    if (t.depth) glDeleteTextures(1, &t.depth);
    t.depth = 0;
    release_samples();
    t.width = t.height = t.levels = 0;
    t.ready = false;
}

bool lens_step(LensStep& s, int w, int h, bool floats) {
    lens_texture(s.texture, w, h, floats, true);
    if (!s.framebuffer) gl.GenFramebuffers(1, &s.framebuffer);
    gl.BindFramebuffer(GL_FRAMEBUFFER, s.framebuffer);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.texture, 0);
    s.width = w;
    s.height = h;
    return gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

// The pictures the lens draws into, in the size of the drawing: the scene with
// its depths, the scene after the depth of field, and the smaller ones of bloom.
bool lens_pictures(int w, int h, bool floats) {
    LensTarget& t = g_context.lens;
    gl.ActiveTexture(GL_TEXTURE0);
    // The depths take the new size first: they are still attached to the scene's
    // framebuffer, and WebGL finds one with two sizes incomplete.
    if (!t.depth) glGenTextures(1, &t.depth);
    glBindTexture(GL_TEXTURE_2D, t.depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    bool ok = lens_step(t.scene, w, h, floats);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t.depth, 0);
    ok = ok && gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    ok = ok && lens_step(t.sharp, w, h, floats);
    t.levels = 0;
    int lw = w, lh = h;
    for (int i = 0; ok && i < kLensLevels; i++) {
        lw = std::max(1, lw / 2);
        lh = std::max(1, lh / 2);
        ok = lens_step(t.down[i], lw, lh, floats) && lens_step(t.up[i], lw, lh, floats);
        t.levels = i + 1;
        if (lw <= 4 || lh <= 4) break;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    t.width = w;
    t.height = h;
    t.floats = floats;
    t.ready = ok;
    return ok;
}

void lens_programs(const char* fn) {
    LensTarget& t = g_context.lens;
    if (t.last) return;
    t.smaller = link_program(kLensVertex, kLensDown, fn);
    t.wider = link_program(kLensVertex, kLensUp, fn);
    t.last = link_program(kLensVertex, kLensLast, fn);
    t.fxaa = link_program(kLensVertex, kLensFxaa, fn);
    gl.GenVertexArrays(1, &t.vao);
}

// The programs of the drawn look, each made when a drawing first asks for it.
void look_programs(const Lens& lens, const char* fn) {
    LensTarget& t = g_context.lens;
    if (lens.posterize > 0 && !t.last_steps)
        t.last_steps = link_program(kLensVertex, std::string("#define STEPS 1\n") + kLensLast, fn);
    if (lens.look && !t.look) t.look = link_program(kLensVertex, kLensLook, fn);
}

// An 8-bit picture of the drawing's size that a later step reads.
void lens_bytes(LensStep& s, int w, int h, GLint outer, const char* fn) {
    if (s.width == w && s.height == h && s.framebuffer) return;
    gl.ActiveTexture(GL_TEXTURE0);
    const bool made = lens_step(s, w, h, false);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (made) return;
    s.width = s.height = 0;
    gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)outer);
    fail(fn, "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h));
}

// The programs and pictures of the ambient occlusion, made when a drawing first asks for them.
void shade_pictures(int w, int h, GLint outer, const char* fn) {
    LensTarget& t = g_context.lens;
    if (!t.shade_apply) {
        if (!t.shade) t.shade = link_program(kLensVertex, std::string(kLensPlace) + kLensShade, fn);
        if (!t.shade_blur) t.shade_blur = link_program(kLensVertex, std::string(kLensPlace) + kLensShadeBlur, fn);
        t.shade_apply = link_program(kLensVertex, std::string("#define APPLY 1\n") + kLensPlace + kLensShadeBlur, fn);
    }
    if (t.shaded.width == w && t.shaded.height == h && t.shaded.framebuffer && t.shaded_floats == t.floats) return;
    gl.ActiveTexture(GL_TEXTURE0);
    const bool made = lens_step(t.amounts, w, h, t.floats) && lens_step(t.amounts_wide, w, h, t.floats) &&
                      lens_step(t.shaded, w, h, t.floats);
    glBindTexture(GL_TEXTURE_2D, 0);
    t.shaded_floats = t.floats;
    if (made) return;
    t.shaded.width = t.shaded.height = 0;
    gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)outer);
    fail(fn, "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h));
}

// The largest radius of the depth of field, as a part of the picture's height.
constexpr double kMostBlur = 0.02;

// The side of a tile in pixels: a sample lies in the pixel's own tile or in a neighbour.
int blur_tile(int h) { return (int)std::ceil(kMostBlur * h) + 1; }

// The programs and tiles of the depth of field, made when a drawing first asks for them.
void blur_pictures(int w, int h, GLint outer, const char* fn) {
    LensTarget& t = g_context.lens;
    if (!t.reach_program)
        t.reach_program = link_program(kLensVertex, std::string(kLensSpread) + kLensReach, fn);
    if (!t.reach_wide_program) t.reach_wide_program = link_program(kLensVertex, kLensReachWide, fn);
    if (!t.blur) t.blur = link_program(kLensVertex, std::string(kLensSpread) + kLensBlur, fn);
    const int side = blur_tile(h);
    const int across = (w + side - 1) / side, down = (h + side - 1) / side;
    if (t.reach_wide.width == across && t.reach_wide.height == down && t.reach_wide.framebuffer) return;
    gl.ActiveTexture(GL_TEXTURE0);
    const bool made = lens_step(t.reach, across, down, t.floats) && lens_step(t.reach_wide, across, down, t.floats);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (made) return;
    t.reach_wide.width = t.reach_wide.height = 0;
    gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)outer);
    fail(fn, "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h));
}

// Makes the picture with samples for a drawing of w x h with `wanted` samples
// and gives the number of samples it has, or 0 with the reason in `why`.
int lens_samples(int w, int h, int wanted, std::string& why) {
    LensTarget& t = g_context.lens;
    if (!gl.RenderbufferStorageMultisample || !gl.BlitFramebuffer) {
        why = "the GL context cannot draw with samples";
        return 0;
    }
    if ((int64_t)w * h * wanted > kMostLensSamples) {
        why = "\"msaa\" draws at most " + std::to_string(kMostLensSamples) + " samples (width x height x samples), " +
              std::to_string(w) + " x " + std::to_string(h) + " x " + std::to_string(wanted) + " is more";
        return 0;
    }
    GLint offered = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &offered);
    int n = wanted;
    while (n > 2 && n > offered) n /= 2;
    if (n > offered) {
        why = "the GL context offers " + std::to_string(offered) + " samples, \"msaa\" needs at least 2";
        return 0;
    }
    if (t.many && t.many_width == w && t.many_height == h && t.many_samples == n && t.many_floats == t.floats) return t.many_drawn;
    release_samples();
    gl.GenFramebuffers(1, &t.many);
    gl.GenRenderbuffers(1, &t.many_color);
    gl.GenRenderbuffers(1, &t.many_depth);
    gl.BindFramebuffer(GL_FRAMEBUFFER, t.many);
    for (; n >= 2; n /= 2) {
        for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {}
        gl.BindRenderbuffer(GL_RENDERBUFFER, t.many_color);
        gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, n, t.floats ? GL_RGBA16F : GL_RGBA8, w, h);
        gl.BindRenderbuffer(GL_RENDERBUFFER, t.many_depth);
        gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, n, GL_DEPTH_COMPONENT24, w, h);
        gl.BindRenderbuffer(GL_RENDERBUFFER, 0);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t.many_color);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.many_depth);
        if (glGetError() == GL_NO_ERROR && gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
            t.many_width = w;
            t.many_height = h;
            t.many_samples = n;
            t.many_floats = t.floats;
            // A context may keep more samples than asked for.
            GLint kept = 0;
            glGetIntegerv(GL_SAMPLES, &kept);
            t.many_drawn = kept > n ? kept : n;
            return t.many_drawn;
        }
    }
    release_samples();
    why = "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h) + " with samples";
    return 0;
}

// One step: `program` draws a triangle over the whole of `into` (0 for the
// framebuffer `outer`), reading `first` in slot 0 and `second` in slot 1.
void lens_draw(GLuint program, GLuint into, int w, int h, GLuint first, GLuint second) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, into);
    glViewport(0, 0, w, h);
    gl.ActiveTexture((GLenum)(GL_TEXTURE0 + 1));
    glBindTexture(GL_TEXTURE_2D, second);
    gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, first);
    gl.Uniform1i(gl.GetUniformLocation(program, "uColor"), 0);
    GLint second_at = gl.GetUniformLocation(program, "uWide");
    if (second_at < 0) second_at = gl.GetUniformLocation(program, "uDepth");
    if (second_at >= 0) gl.Uniform1i(second_at, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void lens_set(GLuint program, const char* name, double a, double b, double c, double d) {
    gl.Uniform4f(gl.GetUniformLocation(program, name), (GLfloat)a, (GLfloat)b, (GLfloat)c, (GLfloat)d);
}

// While it lives, a drawing goes into the lens's picture; finish() takes it
// through the steps into the framebuffer that was bound before.
struct LensPass {
    Lens lens;
    GLint outer = 0, outer_viewport[4] = {0, 0, 0, 0};
    int width = 0, height = 0;
    int antialias = 0, samples = 0;  // what this drawing smooths with, after a fallback
    bool open = false;

    LensPass(const Lens& l, int w, int h, const char* fn) : lens(l), width(w), height(h) {
        if (!lens.on) return;
        if (w > kLargestLensSide || h > kLargestLensSide)
            fail(fn, "a camera with a lens draws pictures up to " + std::to_string(kLargestLensSide) + " pixels a side");
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &outer);
        glGetIntegerv(GL_VIEWPORT, outer_viewport);
        lens_programs(fn);
        LensTarget& t = g_context.lens;
        if (!t.ready || t.width != w || t.height != h) {
            if (!lens_pictures(w, h, true) && !lens_pictures(w, h, false)) {
                gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)outer);
                t.ready = false;
                fail(fn, "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h));
            }
        }
        antialias = lens.antialias;
        if (antialias == 2) {
            std::string why;
            samples = lens_samples(w, h, lens.samples, why);
            if (samples == 0) {
                warn(why + "; the picture is smoothed with \"fxaa\" instead");
                antialias = 1;
            } else if (samples < lens.samples) {
                warn("the GL context draws with " + std::to_string(samples) + " samples, not " +
                     std::to_string(lens.samples));
            }
        }
        if (antialias == 1 && (t.shown.width != w || t.shown.height != h || !t.shown.framebuffer)) {
            gl.ActiveTexture(GL_TEXTURE0);
            bool made = lens_step(t.shown, w, h, false);
            glBindTexture(GL_TEXTURE_2D, 0);
            if (!made) {
                t.shown.width = t.shown.height = 0;
                gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)outer);
                fail(fn, "the GL context cannot draw a picture of " + std::to_string(w) + " x " + std::to_string(h));
            }
        }
        look_programs(lens, fn);
        if (lens.look) lens_bytes(antialias == 1 ? t.smoothed : t.shown, w, h, outer, fn);
        if (lens.occlusion > 0) shade_pictures(w, h, outer, fn);
        if (lens.aperture > 0) blur_pictures(w, h, outer, fn);
        gl.BindFramebuffer(GL_FRAMEBUFFER, antialias == 2 ? t.many : t.scene.framebuffer);
        glViewport(0, 0, w, h);
        g_most = t.floats ? 64.0f : 1.0f;
        g_glassy_depths = lens.aperture > 0 || lens.occlusion > 0;
        open = true;
    }
    ~LensPass() {
        if (!open) return;
        g_most = 1.0f;
        g_glassy_depths = false;
        gl.BindFramebuffer(GL_FRAMEBUFFER, (GLuint)outer);
    }
    LensPass(const LensPass&) = delete;
    LensPass& operator=(const LensPass&) = delete;

    void finish(const double projection[16], double far_plane) {
        if (!open) return;
        open = false;
        g_most = 1.0f;
        g_glassy_depths = false;
        LensTarget& t = g_context.lens;
        if (antialias == 2) {
            // Each pixel the average of its samples; the depth of one of them.
            gl.BindFramebuffer(GL_READ_FRAMEBUFFER, t.many);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, t.scene.framebuffer);
            gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height,
                               GL_COLOR_BUFFER_BIT | (lens.aperture > 0 || lens.occlusion > 0 ? GL_DEPTH_BUFFER_BIT : 0),
                               GL_NEAREST);
        }
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glDepthMask(GL_FALSE);
        gl.BindVertexArray(t.vao);
        gl.BindSampler(0, 0);
        gl.BindSampler(1, 0);
        GLuint shown = t.scene.texture;
        if (lens.occlusion > 0) {
            const GLuint steps[3] = {t.shade, t.shade_blur, t.shade_apply};
            for (GLuint program : steps) {
                gl.UseProgram(program);
                lens_set(program, "uProj", projection[10], projection[14], projection[11] == 0 ? 1 : 0, 0);
                lens_set(program, "uScale", projection[0], projection[5], projection[8], projection[9]);
                lens_set(program, "uShift", projection[12], projection[13], width, height);
                lens_set(program, "uShade", lens.occlusion_radius, 0.1 * height, lens.occlusion, 0);
            }
            gl.UseProgram(t.shade);
            lens_draw(t.shade, t.amounts.framebuffer, width, height, 0, t.depth);
            gl.UseProgram(t.shade_blur);
            lens_draw(t.shade_blur, t.amounts_wide.framebuffer, width, height, t.amounts.texture, t.depth);
            gl.UseProgram(t.shade_apply);
            gl.Uniform1i(gl.GetUniformLocation(t.shade_apply, "uDepth"), 2);
            gl.BindSampler(2, 0);
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + 2));
            glBindTexture(GL_TEXTURE_2D, t.depth);
            lens_draw(t.shade_apply, t.shaded.framebuffer, width, height, shown, t.amounts_wide.texture);
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + 2));
            glBindTexture(GL_TEXTURE_2D, 0);
            gl.ActiveTexture(GL_TEXTURE0);
            shown = t.shaded.texture;
        }
        if (lens.aperture > 0) {
            const int side = blur_tile(height);
            for (GLuint program : {t.reach_program, t.blur}) {
                gl.UseProgram(program);
                lens_set(program, "uLens", lens.aperture / 100.0, lens.focus, kMostBlur, height);
                lens_set(program, "uProj", projection[10], projection[14], projection[11] == 0 ? 1 : 0, far_plane);
                lens_set(program, "uTile", side, 0, 0, 0);
            }
            gl.UseProgram(t.reach_program);
            lens_draw(t.reach_program, t.reach.framebuffer, t.reach.width, t.reach.height, 0, t.depth);
            gl.UseProgram(t.reach_wide_program);
            lens_draw(t.reach_wide_program, t.reach_wide.framebuffer, t.reach_wide.width, t.reach_wide.height,
                      t.reach.texture, 0);
            gl.UseProgram(t.blur);
            lens_set(t.blur, "uTexel", 1.0 / width, 1.0 / height, 0, 0);
            gl.Uniform1i(gl.GetUniformLocation(t.blur, "uReach"), 2);
            gl.BindSampler(2, 0);
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + 2));
            glBindTexture(GL_TEXTURE_2D, t.reach_wide.texture);
            lens_draw(t.blur, t.sharp.framebuffer, width, height, shown, t.depth);
            gl.ActiveTexture((GLenum)(GL_TEXTURE0 + 2));
            glBindTexture(GL_TEXTURE_2D, 0);
            gl.ActiveTexture(GL_TEXTURE0);
            shown = t.sharp.texture;
        }
        GLuint glow = 0;
        if (lens.bloom > 0 && t.levels > 0) {
            gl.UseProgram(t.smaller);
            GLuint from = shown;
            int from_w = width, from_h = height;
            for (int i = 0; i < t.levels; i++) {
                lens_set(t.smaller, "uTexel", 0.5 / from_w, 0.5 / from_h, 0, 0);
                lens_set(t.smaller, "uHow", i == 0 ? 1 : 0, lens.threshold, 0, 0);
                lens_draw(t.smaller, t.down[i].framebuffer, t.down[i].width, t.down[i].height, from, 0);
                from = t.down[i].texture;
                from_w = t.down[i].width;
                from_h = t.down[i].height;
            }
            gl.UseProgram(t.wider);
            GLuint wide = t.down[t.levels - 1].texture;
            int wide_w = t.down[t.levels - 1].width, wide_h = t.down[t.levels - 1].height;
            for (int i = t.levels - 2; i >= 0; i--) {
                lens_set(t.wider, "uTexel", 1.0 / wide_w, 1.0 / wide_h, 0, 0);
                lens_set(t.wider, "uHow", lens.radius, 0, 0, 0);
                lens_draw(t.wider, t.up[i].framebuffer, t.up[i].width, t.up[i].height, t.down[i].texture, wide);
                wide = t.up[i].texture;
                wide_w = t.up[i].width;
                wide_h = t.up[i].height;
            }
            glow = wide;
        }
        const GLuint last = lens.posterize > 0 ? t.last_steps : t.last;
        gl.UseProgram(last);
        lens_set(last, "uTone", lens.exposure, lens.tonemap, 1.0 / lens.gamma, lens.vignette);
        lens_set(last, "uGlow", glow ? lens.bloom : 0, 0, 0, 0);
        lens_set(last, "uSize", width * 0.5, height * 0.5, 0, 0);
        if (lens.posterize > 0) lens_set(last, "uSteps", lens.posterize - 1, 0, 0, 0);
        if (antialias == 1) {
            lens_draw(last, t.shown.framebuffer, width, height, shown, glow);
            gl.UseProgram(t.fxaa);
            lens_set(t.fxaa, "uTexel", 1.0 / width, 1.0 / height, width, height);
            lens_draw(t.fxaa, lens.look ? t.smoothed.framebuffer : (GLuint)outer, width, height, t.shown.texture, 0);
        } else {
            lens_draw(last, lens.look ? t.shown.framebuffer : (GLuint)outer, width, height, shown, glow);
        }
        if (lens.look) {
            const double degree = 3.14159265358979323846 / 180.0;
            // A cell and a grain are given in pixels of a picture 1080 high.
            const double scale = height / 1080.0;
            // The numbers of the set and the pattern as whole numbers a float holds.
            auto whole = [](double n) { const double m = std::fmod(n, 4194304.0); return m < 0 ? m + 4194304.0 : m; };
            gl.UseProgram(t.look);
            lens_set(t.look, "uSize", width, height, 0.5 * std::sqrt((double)width * width + (double)height * height), 0);
            lens_set(t.look, "uDots", lens.dots, std::max(lens.dot_size * scale, 2.0), std::cos(lens.dot_angle * degree),
                     std::sin(lens.dot_angle * degree));
            lens_set(t.look, "uInk", lens.ink[0], lens.ink[1], lens.ink[2], lens.dot_range);
            lens_set(t.look, "uLines", lens.lines, lens.lines_radius, whole(lens.lines_set), 0);
            lens_set(t.look, "uFrom", lens.lines_at[0] * width, (1.0 - lens.lines_at[1]) * height, 0, 0);
            lens_set(t.look, "uLineColor", lens.lines_color[0], lens.lines_color[1], lens.lines_color[2], 0);
            lens_set(t.look, "uGrain", lens.grain, std::max(lens.grain_size * scale, 1.0), whole(lens.grain_set), 0);
            lens_draw(t.look, (GLuint)outer, width, height, antialias == 1 ? t.smoothed.texture : t.shown.texture, 0);
        }
        glViewport(outer_viewport[0], outer_viewport[1], outer_viewport[2], outer_viewport[3]);
        gl.ActiveTexture((GLenum)(GL_TEXTURE0 + 1));
        glBindTexture(GL_TEXTURE_2D, 0);
        gl.ActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
        gl.UseProgram(0);
        g_program_in_use = 0;
        g_stats.lens = true;
        g_stats.antialias = antialias == 2 ? "msaa" : antialias == 1 ? "fxaa" : "";
        g_stats.samples = antialias == 2 ? samples : 0;
    }
};

}  // namespace

void close_hidden_context() { drop_hidden_context(); }

void install_backend() {
    viewport_aspect = current_aspect;
    viewport_size = current_size;
}

const Stats& stats() {
    bool same_context = g_context.owner && SDL_GL_GetCurrentContext() == g_context.owner &&
                        (g_context.owner == g_hidden_context || g_context.generation == gl_context_generation());
    if (g_context.timer_waits && same_context) {
        uint64_t nanoseconds = 0;
        gl.GetQueryObjectui64v(g_context.timer, GL_QUERY_RESULT, &nanoseconds);
        g_stats.gpu_ms = (double)nanoseconds / 1e6;
    }
    g_context.timer_waits = false;
    return g_stats;
}

int64_t texture_limit() { return g_texture_limit; }
void set_texture_limit(int64_t bytes) { g_texture_limit = bytes; }

void render(int64_t scene_handle, int64_t camera_handle, const char* fn) {
    const ClockHold one_time;
    const Object& root = checked_scene(scene_handle, fn);
    const Object& camera = checked_camera(camera_handle, fn);
    SDL_Window* window = gl_is_active() ? SDL_GL_GetCurrentWindow() : nullptr;
    if (!window) fail(fn, "no GL window (call GL.WINDOW first)");

    sync_context(fn);
    KeptState kept;

    int width = 0, height = 0;
    gl_drawing_size(width, height);
    glViewport(0, 0, width, height);

    double projection[16], view[16], root_world[16];
    camera_matrices(camera, camera_handle, 0, projection, view, fn);
    world_matrix(scene_handle, root_world);

    {
        Drawing drawing(fn);
        draw_targets(scene_handle, view, projection, root.view);
        LensPass lens(lens_of(camera, root.view), width, height, fn);
        clear_to(root.background, root.view);
        draw_backdrop(scene_handle, root, root.view, view, projection);
        draw_tree(scene_handle, root_world, view, projection, root.view);
        lens.finish(projection, camera.far_plane);
    }
    drop_freed_geometries();
}

void snapshot(int64_t scene_handle, int64_t camera_handle, const std::string& path,
              int width, int height, const View* view_or_null, const char* fn) {
    const ClockHold one_time;
    const Object& root = checked_scene(scene_handle, fn);
    const Object& camera = checked_camera(camera_handle, fn);
    View mode = view_or_null ? *view_or_null : root.view;

    double projection[16], view[16], root_world[16];
    camera_matrices(camera, camera_handle, (double)width / (double)height, projection, view, fn);
    world_matrix(scene_handle, root_world);

    picture_context(fn);
    {
        KeptState kept;
        Picture picture(width, height, fn);
        glViewport(0, 0, width, height);
        {
            Drawing drawing(fn);
            draw_targets(scene_handle, view, projection, mode);
            LensPass lens(lens_of(camera, mode), width, height, fn);
            clear_to(root.background, mode);
            draw_backdrop(scene_handle, root, mode, view, projection);
            draw_tree(scene_handle, root_world, view, projection, mode);
            lens.finish(projection, camera.far_plane);
        }
        picture.write_png(path, fn);
        // Beyond the size of a 4K screen the lens's pictures are not kept for the next drawing.
        if (g_context.lens.ready && (int64_t)width * height > 3840 * 2160) release_lens();
    }
    drop_freed_geometries();
}

void preload(int64_t scene_handle, int64_t camera_handle, const PreloadOptions& options, const char* fn) {
    const ClockHold one_time;
    const Object& root = checked_scene(scene_handle, fn);
    const Object& camera = checked_camera(camera_handle, fn);
    const View mode = root.view;

    // The lens as the camera has it, then with every listed step switched on,
    // then that once more for each listed way of smoothing.
    std::vector<Lens> lenses;
    lenses.push_back(lens_of(camera, mode));
    Lens all = lenses[0];
    bool fxaa = false, msaa = false;
    for (const std::string& name : options.lens) {
        if (name == "fxaa") fxaa = true;
        else if (name == "msaa") msaa = true;
        else if (name == "bloom") all.bloom = all.bloom > 0 ? all.bloom : 1;
        else if (name == "aperture") all.aperture = all.aperture > 0 ? all.aperture : 1;
        else if (name == "posterize") all.posterize = all.posterize > 0 ? all.posterize : 4;
        else if (name == "halftone") all.dots = all.dots > 0 ? all.dots : 1;
        else if (name == "speedlines") all.lines = all.lines > 0 ? all.lines : 1;
        else if (name == "grain") all.grain = all.grain > 0 ? all.grain : 1;
        else if (name == "occlusion") all.occlusion = all.occlusion > 0 ? all.occlusion : 1;
        else if (name != "exposure" && name != "tonemap" && name != "gamma" && name != "vignette")
            fail(fn, "\"lens\" takes \"exposure\", \"tonemap\", \"gamma\", \"vignette\", \"occlusion\", \"bloom\", \"aperture\", "
                     "\"posterize\", \"halftone\", \"speedlines\", \"grain\", \"fxaa\" and \"msaa\", not \"" + name + "\"");
    }
    if (mode == View::Materials && !options.lens.empty()) {
        all.on = true;
        all.look = all.dots > 0 || all.lines > 0 || all.grain > 0;
        lenses.push_back(all);
        for (int smooth = 1; smooth <= 2; smooth++) {
            if (!(smooth == 1 ? fxaa : msaa) || all.antialias == smooth) continue;
            Lens other = all;
            other.antialias = smooth;
            lenses.push_back(other);
        }
    }

    picture_context(fn);
    int width = options.width, height = options.height;
    if (width == 0 || height == 0) {
        if (!gl_drawing_size(width, height))
            fail(fn, "without a GL window the options need \"width\" and \"height\"");
    }

    double projection[16], view[16], root_world[16];
    camera_matrices(camera, camera_handle, (double)width / (double)height, projection, view, fn);
    world_matrix(scene_handle, root_world);
    {
        KeptState kept;
        Picture picture(width, height, fn);
        struct Shown {
            ~Shown() { g_preload = g_preload_lights = false; }
        } shown;
        g_preload = true;
        auto draw = [&](const Lens& lens) {
            glViewport(0, 0, width, height);
            {
                Drawing drawing(fn);
                draw_targets(scene_handle, view, projection, mode);
                LensPass pass(lens, width, height, fn);
                clear_to(root.background, mode);
                draw_backdrop(scene_handle, root, mode, view, projection);
                draw_tree(scene_handle, root_world, view, projection, mode);
                pass.finish(projection, camera.far_plane);
            }
            // Reading a pixel makes the graphics card finish what the drawing asked for.
            unsigned char pixel[4];
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        };
        for (const Lens& lens : lenses) {
            g_labels_wait = false;
            draw(lens);
            // A label with more new letters than one drawing makes gets the rest here.
            for (int again = 0; again < 64 && g_labels_wait; again++) {
                g_labels_wait = false;
                draw(lens);
            }
        }
        if (options.lights) {
            g_preload_lights = true;
            draw(lenses[0]);
        }
    }
    drop_freed_geometries();
}

void sheet(int64_t node_handle, const std::string& path, int cell, View mode, const char* fn) {
    const ClockHold one_time;
    const Object& node = object_at(node_handle, fn);
    if (!is_node(node.kind))
        fail(fn, "the first argument must be a node, " + std::to_string(node_handle) +
                 " is a \"" + kind_name(node.kind) + "\"");
    double lo[3], hi[3];
    if (!world_bounds(node_handle, lo, hi))
        fail(fn, "there is no visible mesh at or below " + std::to_string(node_handle));

    double centre[3], radius = 0;
    for (int i = 0; i < 3; i++) {
        centre[i] = (lo[i] + hi[i]) * 0.5;
        radius += (hi[i] - lo[i]) * (hi[i] - lo[i]) * 0.25;
    }
    radius = std::sqrt(radius);
    if (!std::isfinite(radius)) fail(fn, "the meshes at or below " + std::to_string(node_handle) + " are too far apart to draw");
    if (radius < 1e-9) radius = 1e-9;

    const double third = 0.57735026918962576;
    static const double up_y[3] = {0, 1, 0}, up_back[3] = {0, 0, -1}, up_front[3] = {0, 0, 1};
    struct Side { double from[3]; const double* up; };
    const Side sides[8] = {
        {{0, 0, 1}, up_y}, {{1, 0, 0}, up_y}, {{0, 0, -1}, up_y}, {{-1, 0, 0}, up_y},
        {{0, 1, 0}, up_back}, {{0, -1, 0}, up_front},
        {{third, third, third}, up_y}, {{-third, -third, -third}, up_y},
    };

    double projection[16] = {0};
    const double reach = radius * 1.05, far_plane = radius * 4;
    projection[0] = 1.0 / reach;
    projection[5] = 1.0 / reach;
    projection[10] = -2.0 / far_plane;
    projection[14] = -1.0;
    projection[15] = 1.0;

    double root_world[16];
    world_matrix(node_handle, root_world);
    const double background[3] = {32, 32, 32};

    picture_context(fn);
    {
        KeptState kept;
        Picture picture(cell * 4, cell * 2, fn);
        glViewport(0, 0, cell * 4, cell * 2);
        {
            Drawing drawing(fn);
            draw_targets(node_handle, nullptr, nullptr, mode);
            clear_to(background, mode);
            for (int i = 0; i < 8; i++) {
                double eye[3], view[16];
                for (int axis = 0; axis < 3; axis++) eye[axis] = centre[axis] + sides[i].from[axis] * radius * 2;
                look_from(view, eye, sides[i].from, sides[i].up);
                glViewport((i % 4) * cell, (1 - i / 4) * cell, cell, cell);
                draw_tree(node_handle, root_world, view, projection, mode);
            }
        }
        picture.write_png(path, fn);
    }
    drop_freed_geometries();
}

namespace {

// A picture file as RGBA rows; raises with the file's name when it cannot be read.
SDL_Surface* load_rgba_file(const std::string& path, const char* fn) {
    std::string why;
    SDL_Surface* rgba = load_picture(path, why);
    if (!rgba) fail(fn, "cannot read the picture \"" + path + "\": " + why);
    return rgba;
}

}  // namespace

Compared compare_pictures(const std::string& path_a, const std::string& path_b, int tolerance, const char* fn) {
    SDL_Surface* a = load_rgba_file(path_a, fn);
    SDL_Surface* b = nullptr;
    try {
        b = load_rgba_file(path_b, fn);
    } catch (...) {
        SDL_DestroySurface(a);
        throw;
    }
    Compared out;
    out.width = a->w;
    out.height = a->h;
    const int64_t pixels = (int64_t)a->w * (int64_t)a->h;
    if (a->w != b->w || a->h != b->h) {
        out.sizes_differ = true;
        out.differing = pixels;
        out.largest = 255;
    } else {
        for (int y = 0; y < a->h; y++) {
            const unsigned char* ra = (const unsigned char*)a->pixels + (size_t)y * (size_t)a->pitch;
            const unsigned char* rb = (const unsigned char*)b->pixels + (size_t)y * (size_t)b->pitch;
            for (int x = 0; x < a->w; x++) {
                int far_apart = 0;
                for (int c = 0; c < 4; c++) {
                    const int d = std::abs((int)ra[x * 4 + c] - (int)rb[x * 4 + c]);
                    if (d > far_apart) far_apart = d;
                }
                if (far_apart > tolerance) out.differing++;
                if (far_apart > out.largest) out.largest = far_apart;
            }
        }
    }
    out.share = pixels > 0 ? (double)out.differing / (double)pixels : (out.sizes_differ ? 1.0 : 0.0);
    SDL_DestroySurface(a);
    SDL_DestroySurface(b);
    return out;
}

void make_picture(const std::string& source, const std::string& target, Making making, PictureOptions& options, const char* fn) {
    // Four floats a pixel, twice: 512 MB for this many.
    const int64_t most = 4096 * 4096;
    std::string why;
    int64_t w = 0, h = 0;
    SDL_IOStream* io = open_picture(source, w, h, why);
    if (!io) fail(fn, "cannot read the picture \"" + source + "\": " + why);
    SDL_CloseIO(io);
    if (w * h > most)
        fail(fn, "the picture \"" + source + "\" has " + std::to_string(w * h) + " pixels, up to " + std::to_string(most) + " are worked on");
    if (options.width == 0) options.width = (int)w;
    if (options.height == 0) options.height = (int)h;
    if ((int64_t)options.width * options.height > most)
        fail(fn, "the new picture would have more than " + std::to_string(most) + " pixels");
    try {
        Pixels p((int)w, (int)h);
        SDL_Surface* rgba = load_rgba_file(source, fn);
        const bool as_said = rgba->w == p.width && rgba->h == p.height;
        for (int y = 0; as_said && y < p.height; y++) {
            const unsigned char* row = (const unsigned char*)rgba->pixels + (size_t)y * (size_t)rgba->pitch;
            float* out = p.at(0, y);
            for (int i = 0; i < p.width * 4; i++) out[i] = (float)row[i] / 255.0f;
        }
        SDL_DestroySurface(rgba);
        if (!as_said) fail(fn, "the picture \"" + source + "\" has another size than its head says");

        if (making == Making::Tile) p = tile_of(std::move(p), options.blend);
        p = resized(std::move(p), options.width, options.height, options.wrap);
        if (making == Making::Normal) p = normals_of(p, options.strength * 0.02, options.wrap);
        if (making == Making::Roughness) p = roughness_of(p, options.low, options.high);
        if (making == Making::Occlusion) {
            const int radius = options.radius > 0 ? options.radius : std::max(1, std::max(p.width, p.height) / 64);
            p = occlusion_of(p, radius, options.strength, options.alone, options.wrap);
        }

        SDL_Surface* made = SDL_CreateSurface(p.width, p.height, SDL_PIXELFORMAT_RGBA32);
        if (!made) fail(fn, SDL_GetError());
        for (int y = 0; y < p.height; y++) {
            unsigned char* row = (unsigned char*)made->pixels + (size_t)y * (size_t)made->pitch;
            const float* in = p.at(0, y);
            for (int i = 0; i < p.width * 4; i++)
                row[i] = (unsigned char)(std::max(0.0f, std::min(1.0f, in[i])) * 255.0f + 0.5f);
        }
        const bool ok = IMG_SavePNG(made, target.c_str());
        why = ok ? "" : SDL_GetError();
        SDL_DestroySurface(made);
        if (!ok) fail(fn, "cannot write \"" + target + "\": " + why);
    } catch (const std::bad_alloc&) {
        fail(fn, "not enough memory for the picture \"" + source + "\"");
    }
}

}  // namespace scene
#endif
