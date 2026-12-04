#ifdef OPENGL
#include "scene_gl.h"
#include "scene_core.h"
#include "errors.h"

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

#define NOMINMAX
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <GL/gl.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// The one place where SCENE.* talks to GL, and the one place for the
// differences between desktop GL 3.3 and WebGL2 (__EMSCRIPTEN__).

// Defined in opengl.cpp.
extern bool gl_is_active();
extern uint64_t gl_context_generation();

#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER    0x8B31
#define GL_FRAGMENT_SHADER  0x8B30
#define GL_COMPILE_STATUS   0x8B81
#define GL_LINK_STATUS      0x8B82
#define GL_INFO_LOG_LENGTH  0x8B84
#define GL_ARRAY_BUFFER     0x8892
#define GL_STATIC_DRAW      0x88E4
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
#define GL_ACTIVE_TEXTURE 0x84E0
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
    GLint  (APIENTRY *GetUniformLocation)(GLuint, const ShaderChar*);
    void   (APIENTRY *Uniform1i)(GLint, GLint);
    void   (APIENTRY *Uniform3f)(GLint, GLfloat, GLfloat, GLfloat);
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
    // The timer query is not in every context; these four may be null.
    void   (APIENTRY *GenQueries)(GLsizei, GLuint*);
    void   (APIENTRY *BeginQuery)(GLenum, GLuint);
    void   (APIENTRY *EndQuery)(GLenum);
    void   (APIENTRY *GetQueryObjectui64v)(GLuint, GLenum, uint64_t*);
};

GlFunctions gl;

struct GpuGeometry {
    GLuint vao = 0, vbo = 0;
    GLsizei vertex_count = 0;
    double width = 0, height = 0, depth = 0;
};

// A picture file as a texture. One that could not be loaded keeps the reason.
struct GpuTexture {
    GLuint id = 0;
    int64_t bytes = 0;
    std::string why_not;
    uint64_t last_frame = 0;
};

// What lives in one GL context. It is rebuilt when another context is current.
struct Context {
    SDL_GLContext owner = nullptr;
    uint64_t generation = 0;
    GLuint program = 0;
    GLint u_mvp = -1, u_normal_matrix = -1, u_world_normal_matrix = -1, u_mode = -1, u_color = -1;
    GLint u_map = -1, u_has_map = -1;
    std::unordered_map<int64_t, GpuGeometry> geometries;
    std::unordered_map<std::string, GpuTexture> textures;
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

// The corner of a triangle is taken from the vertex number, so the wireframe
// needs triangles that are not indexed.
const char* kVertexShader =
    "layout(location = 0) in vec3 aPosition;\n"
    "layout(location = 1) in vec3 aNormal;\n"
    "layout(location = 2) in vec2 aUv;\n"
    "uniform mat4 uMvp;\n"
    "uniform mat3 uNormalMatrix;\n"
    "uniform mat3 uWorldNormalMatrix;\n"
    "out vec3 vNormal;\n"
    "out vec3 vWorldNormal;\n"
    "out vec2 vUv;\n"
    "out vec3 vCorner;\n"
    "void main() {\n"
    "    vNormal = uNormalMatrix * aNormal;\n"
    "    vWorldNormal = uWorldNormalMatrix * aNormal;\n"
    "    vUv = aUv;\n"
    "    int corner = gl_VertexID % 3;\n"
    "    vCorner = vec3(corner == 0 ? 1.0 : 0.0, corner == 1 ? 1.0 : 0.0, corner == 2 ? 1.0 : 0.0);\n"
    "    gl_Position = uMvp * vec4(aPosition, 1.0);\n"
    "}\n";

// uMode 0: one colour. 1: the view-space normal as a colour. 2: the uv checker.
// 3: triangle edges only. 4: the same faint white for every surface.
// 5: the world-space normal as a colour.
const char* kFragmentShader =
    "in vec3 vNormal;\n"
    "in vec3 vWorldNormal;\n"
    "in vec2 vUv;\n"
    "in vec3 vCorner;\n"
    "uniform int uMode;\n"
    "uniform vec3 uColor;\n"
    "uniform sampler2D uMap;\n"
    "uniform int uHasMap;\n"
    "out vec4 fragColor;\n"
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
    "        vec3 base = uColor;\n"
    "        if (uHasMap == 1) base *= texture(uMap, vUv).rgb;\n"
    "        fragColor = vec4(base, 1.0);\n"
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
    LOAD(GenFramebuffers) LOAD(DeleteFramebuffers) LOAD(BindFramebuffer)
    LOAD(GenRenderbuffers) LOAD(DeleteRenderbuffers) LOAD(BindRenderbuffer)
    LOAD(RenderbufferStorage) LOAD(FramebufferRenderbuffer) LOAD(CheckFramebufferStatus)
    LOAD(ActiveTexture)
    #undef LOAD
    #define LOAD_IF_THERE(name) gl.name = (decltype(gl.name))SDL_GL_GetProcAddress("gl" #name);
    LOAD_IF_THERE(GenQueries) LOAD_IF_THERE(BeginQuery) LOAD_IF_THERE(EndQuery) LOAD_IF_THERE(GetQueryObjectui64v)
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
        fail(fn, "shader compile failed: " + log_with_line(log.data(), source));
    }
    return shader;
}

void build_program(const char* fn) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, kVertexShader, fn);
    GLuint fs = 0;
    try {
        fs = compile_shader(GL_FRAGMENT_SHADER, kFragmentShader, fn);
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
        fail(fn, std::string("shader link failed: ") + log.data());
    }
    g_context.program = program;
    g_context.u_mvp = gl.GetUniformLocation(program, "uMvp");
    g_context.u_normal_matrix = gl.GetUniformLocation(program, "uNormalMatrix");
    g_context.u_world_normal_matrix = gl.GetUniformLocation(program, "uWorldNormalMatrix");
    g_context.u_mode = gl.GetUniformLocation(program, "uMode");
    g_context.u_color = gl.GetUniformLocation(program, "uColor");
    g_context.u_map = gl.GetUniformLocation(program, "uMap");
    g_context.u_has_map = gl.GetUniformLocation(program, "uHasMap");
}

void drop_hidden_context() {
    bool video = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (!video) { g_hidden_context = nullptr; g_hidden_window = nullptr; }
    if (g_context.owner == g_hidden_context) g_context = Context();
    if (g_hidden_context) SDL_GL_DestroyContext(g_hidden_context);
    if (g_hidden_window) SDL_DestroyWindow(g_hidden_window);
    g_hidden_context = nullptr;
    g_hidden_window = nullptr;
    if (video && g_hidden_holds_video) SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
    g_hidden_holds_video = false;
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
    g_hidden_window = SDL_CreateWindow("", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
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
        drop_hidden_context();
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

// 36 vertices: position, normal and uv interleaved, counter-clockwise from outside.
std::vector<float> box_vertices(double width, double height, double depth) {
    static const double faces[6][3][3] = {
        // normal        u             v            (u x v = normal)
        {{ 1, 0, 0}, { 0, 0, -1}, {0, 1,  0}},
        {{-1, 0, 0}, { 0, 0,  1}, {0, 1,  0}},
        {{ 0, 1, 0}, { 1, 0,  0}, {0, 0, -1}},
        {{ 0,-1, 0}, { 1, 0,  0}, {0, 0,  1}},
        {{ 0, 0, 1}, { 1, 0,  0}, {0, 1,  0}},
        {{ 0, 0,-1}, {-1, 0,  0}, {0, 1,  0}},
    };
    static const int corner_signs[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
    const double half[3] = {width * 0.5, height * 0.5, depth * 0.5};
    std::vector<float> out;
    out.reserve(36 * kVertexFloats);
    for (auto& face : faces) {
        for (auto& sign : corner_signs) {
            for (int axis = 0; axis < 3; axis++) {
                double unit = face[0][axis] + sign[0] * face[1][axis] + sign[1] * face[2][axis];
                out.push_back((float)(unit * half[axis]));
            }
            for (int axis = 0; axis < 3; axis++) out.push_back((float)face[0][axis]);
            out.push_back(sign[0] > 0 ? 1.0f : 0.0f);
            out.push_back(sign[1] > 0 ? 1.0f : 0.0f);
        }
    }
    return out;
}

void delete_geometry(GpuGeometry& g) {
    if (g.vbo) gl.DeleteBuffers(1, &g.vbo);
    if (g.vao) gl.DeleteVertexArrays(1, &g.vao);
    g = GpuGeometry();
}

GpuGeometry& gpu_geometry(int64_t handle, const Object& box) {
    GpuGeometry& g = g_context.geometries[handle];
    if (g.vao != 0 && g.width == box.width && g.height == box.height && g.depth == box.depth)
        return g;
    delete_geometry(g);
    std::vector<float> data = box_vertices(box.width, box.height, box.depth);
    gl.GenVertexArrays(1, &g.vao);
    gl.BindVertexArray(g.vao);
    gl.GenBuffers(1, &g.vbo);
    gl.BindBuffer(GL_ARRAY_BUFFER, g.vbo);
    gl.BufferData(GL_ARRAY_BUFFER, (BufferSize)(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
    const GLsizei stride = kVertexFloats * sizeof(float);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)0);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (const void*)(3 * sizeof(float)));
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (const void*)(6 * sizeof(float)));
    gl.EnableVertexAttribArray(2);
    g.vertex_count = (GLsizei)(data.size() / kVertexFloats);
    g.width = box.width; g.height = box.height; g.depth = box.depth;
    return g;
}

void drop_freed_geometries() {
    for (auto it = g_context.geometries.begin(); it != g_context.geometries.end();) {
        const Object* o = find(it->first);
        if (o && is_geometry(o->kind)) { ++it; continue; }
        delete_geometry(it->second);
        it = g_context.geometries.erase(it);
    }
}

Stats g_stats;
uint64_t g_frame = 0;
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

// Loads the file once per context. The first row of the texture is the
// bottom row of the picture, so v grows upwards.
GpuTexture& gpu_texture(const std::string& path) {
    auto found = g_context.textures.find(path);
    if (found != g_context.textures.end()) return found->second;
    GpuTexture& t = g_context.textures[path];

    SDL_Surface* loaded = IMG_Load(path.c_str());
    if (!loaded) { t.why_not = SDL_GetError(); return t; }
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    const int w = loaded->w, h = loaded->h;
    if (w < 1 || h < 1 || w > limit || h > limit) {
        SDL_DestroySurface(loaded);
        t.why_not = "the picture is " + std::to_string(w) + " x " + std::to_string(h) +
                    ", this GL context takes up to " + std::to_string(limit);
        return t;
    }
    SDL_Surface* rgba = loaded;
    if (loaded->format != SDL_PIXELFORMAT_RGBA32) {
        rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(loaded);
        if (!rgba) { t.why_not = SDL_GetError(); return t; }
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
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    t.bytes = (int64_t)w * (int64_t)h * 4;
    return t;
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
}

// One drawing, from the first clear to the last mesh: it resets the stats,
// times the drawing and closes the books when it goes.
struct Drawing {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    bool timed = false;

    Drawing() {
        g_stats = Stats();
        g_frame++;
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
        g_stats.cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    Drawing(const Drawing&) = delete;
    Drawing& operator=(const Drawing&) = delete;
};

double current_aspect() {
    if (!gl_is_active()) return 0;
    SDL_Window* window = SDL_GL_GetCurrentWindow();
    int w = 0, h = 0;
    if (!window || !SDL_GetWindowSizeInPixels(window, &w, &h) || h <= 0) return 0;
    return (double)w / (double)h;
}

void draw_mesh(int64_t handle, const Object& mesh, const double world[16], const double view[16],
               const double projection[16], View mode) {
    const Object* geometry = find(mesh.geometry);
    const Object* material = find(mesh.material);
    if (!geometry || !material) return;
    for (int i = 0; i < 16; i++) {
        if (std::isfinite(world[i])) continue;
        g_stats.skipped++;
        if (g_stats.warnings.size() >= kMostWarnings) { g_stats.warning_count++; return; }
        warn(label_of(handle) + ": the transform is not finite, not drawn");
        return;
    }

    double model_view[16], mvp[16], inverse[16];
    mat4_multiply(model_view, view, world);
    if (!mat4_invert(inverse, model_view)) return;
    mat4_multiply(mvp, projection, model_view);

    double world_inverse[16];
    if (!mat4_invert(world_inverse, world)) return;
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
    glFrontFace(det < 0 ? GL_CW : GL_CCW);

    int shader_mode = material->kind == Kind::Normal ? 1 : 0;
    switch (mode) {
        case View::Materials: break;
        case View::Normals:   shader_mode = 5; break;
        case View::Uv:        shader_mode = 2; break;
        case View::Wireframe: shader_mode = 3; break;
        case View::Overdraw:  shader_mode = 4; break;
    }
    gl.UniformMatrix4fv(g_context.u_mvp, 1, GL_FALSE, mvp_f);
    gl.UniformMatrix3fv(g_context.u_normal_matrix, 1, GL_FALSE, normal_f);
    gl.UniformMatrix3fv(g_context.u_world_normal_matrix, 1, GL_FALSE, world_normal_f);
    gl.Uniform1i(g_context.u_mode, shader_mode);
    GLfloat color[3] = {(GLfloat)(material->color[0] / 255.0), (GLfloat)(material->color[1] / 255.0),
                        (GLfloat)(material->color[2] / 255.0)};
    bool has_map = shader_mode == 0 && !material->map.empty();
    if (has_map) {
        GpuTexture& texture = gpu_texture(material->map);
        texture.last_frame = g_frame;
        if (texture.id) {
            glBindTexture(GL_TEXTURE_2D, texture.id);
        } else {
            glBindTexture(GL_TEXTURE_2D, checker_texture());
            color[0] = color[1] = color[2] = 1.0f;
            warn(label_of(mesh.material) + ": cannot load the map " + material->map + " (" + texture.why_not +
                 "), drawn as a checker");
        }
        gl.Uniform1i(g_context.u_map, 0);
    }
    gl.Uniform1i(g_context.u_has_map, has_map ? 1 : 0);
    gl.Uniform3f(g_context.u_color, color[0], color[1], color[2]);

    GpuGeometry& g = gpu_geometry(mesh.geometry, *geometry);
    gl.BindVertexArray(g.vao);
    glDrawArrays(GL_TRIANGLES, 0, g.vertex_count);
    g_stats.draw_calls++;
    g_stats.triangles += g.vertex_count / 3;
}

struct Visit {
    int64_t handle;
    double world[16];
};

void clear_to(const double background[3], View mode) {
    if (mode == View::Overdraw) glClearColor(0, 0, 0, 1);
    else glClearColor((GLfloat)(background[0] / 255.0), (GLfloat)(background[1] / 255.0),
                      (GLfloat)(background[2] / 255.0), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

// Draws the visible meshes of `root` and below into the viewport that is set.
void draw_tree(int64_t root, const double root_world[16], const double view[16],
               const double projection[16], View mode) {
    GLboolean blend_before = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    if (mode == View::Wireframe || mode == View::Overdraw) glDisable(GL_CULL_FACE);
    if (mode == View::Overdraw) {
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
    }
    gl.UseProgram(g_context.program);
    GLint unit_before = GL_TEXTURE0, texture_before = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_before);
    gl.ActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_before);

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
        if (!node || !node->visible) continue;
        if (node->kind == Kind::Mesh) draw_mesh(at.handle, *node, at.world, view, projection, mode);
        for (int64_t kid : node->children) {
            const Object* child = find(kid);
            if (!child) continue;
            Visit next;
            next.handle = kid;
            double local[16];
            local_matrix(*child, local);
            mat4_multiply(next.world, at.world, local);
            pending.push_back(next);
        }
    }

    glFrontFace(GL_CCW);
    glBlendFunc(GL_ONE, GL_ZERO);
    if (blend_before) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture_before);
    gl.ActiveTexture((GLenum)unit_before);
    gl.BindVertexArray(0);
    gl.UseProgram(0);
}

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

void camera_matrices(const Object& camera, int64_t camera_handle, double aspect_for_zero,
                     double projection[16], double view[16], const char* fn) {
    projection_matrix(camera, projection, fn, aspect_for_zero);
    double camera_world[16];
    world_matrix(camera_handle, camera_world);
    if (!mat4_invert(view, camera_world)) fail(fn, "the camera's transform cannot be inverted (a scale of 0)");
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

}  // namespace

void install_backend() { viewport_aspect = current_aspect; }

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

void render(int64_t scene_handle, int64_t camera_handle, const char* fn) {
    const Object& root = checked_scene(scene_handle, fn);
    const Object& camera = checked_camera(camera_handle, fn);
    SDL_Window* window = gl_is_active() ? SDL_GL_GetCurrentWindow() : nullptr;
    if (!window) fail(fn, "no GL window (call GL.WINDOW first)");

    sync_context(fn);

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    glViewport(0, 0, width, height);

    double projection[16], view[16], root_world[16];
    camera_matrices(camera, camera_handle, 0, projection, view, fn);
    world_matrix(scene_handle, root_world);

    {
        Drawing drawing;
        clear_to(root.background, root.view);
        draw_tree(scene_handle, root_world, view, projection, root.view);
    }
    drop_freed_geometries();
}

void snapshot(int64_t scene_handle, int64_t camera_handle, const std::string& path,
              int width, int height, const View* view_or_null, const char* fn) {
    const Object& root = checked_scene(scene_handle, fn);
    const Object& camera = checked_camera(camera_handle, fn);
    View mode = view_or_null ? *view_or_null : root.view;

    double projection[16], view[16], root_world[16];
    camera_matrices(camera, camera_handle, (double)width / (double)height, projection, view, fn);
    world_matrix(scene_handle, root_world);

    picture_context(fn);
    {
        Picture picture(width, height, fn);
        glViewport(0, 0, width, height);
        {
            Drawing drawing;
            clear_to(root.background, mode);
            draw_tree(scene_handle, root_world, view, projection, mode);
        }
        picture.write_png(path, fn);
    }
    drop_freed_geometries();
}

void sheet(int64_t node_handle, const std::string& path, int cell, View mode, const char* fn) {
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
        Picture picture(cell * 4, cell * 2, fn);
        glViewport(0, 0, cell * 4, cell * 2);
        {
            Drawing drawing;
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

}  // namespace scene
#endif
