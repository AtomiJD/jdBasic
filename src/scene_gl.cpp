#ifdef OPENGL
#include "scene_gl.h"
#include "scene_core.h"
#include "errors.h"

#include <SDL3/SDL.h>

#define NOMINMAX
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <GL/gl.h>

#include <cstddef>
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
};

GlFunctions gl;

struct GpuGeometry {
    GLuint vao = 0, vbo = 0;
    GLsizei vertex_count = 0;
    double width = 0, height = 0, depth = 0;
};

// What lives in the GL context. It is rebuilt when GL.WINDOW makes a new one.
struct Context {
    uint64_t generation = 0;
    GLuint program = 0;
    GLint u_mvp = -1, u_normal_matrix = -1, u_mode = -1, u_color = -1;
    std::unordered_map<int64_t, GpuGeometry> geometries;
};

Context g_context;

#ifdef __EMSCRIPTEN__
const char* kShaderHeader = "#version 300 es\nprecision highp float;\n";
#else
const char* kShaderHeader = "#version 330 core\n";
#endif

const char* kVertexShader =
    "layout(location = 0) in vec3 aPosition;\n"
    "layout(location = 1) in vec3 aNormal;\n"
    "uniform mat4 uMvp;\n"
    "uniform mat3 uNormalMatrix;\n"
    "out vec3 vNormal;\n"
    "void main() {\n"
    "    vNormal = uNormalMatrix * aNormal;\n"
    "    gl_Position = uMvp * vec4(aPosition, 1.0);\n"
    "}\n";

// uMode 0: one colour. uMode 1: the view-space normal as a colour.
const char* kFragmentShader =
    "in vec3 vNormal;\n"
    "uniform int uMode;\n"
    "uniform vec3 uColor;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    if (uMode == 1) fragColor = vec4(normalize(vNormal) * 0.5 + 0.5, 1.0);\n"
    "    else fragColor = vec4(uColor, 1.0);\n"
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
    #undef LOAD
}

GLuint compile_shader(GLenum type, const char* body, const char* fn) {
    GLuint shader = gl.CreateShader(type);
    const ShaderChar* parts[2] = {kShaderHeader, body};
    gl.ShaderSource(shader, 2, parts, nullptr);
    gl.CompileShader(shader);
    GLint ok = 0;
    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint len = 0;
        gl.GetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        std::vector<char> log((size_t)(len > 0 ? len : 0) + 1, '\0');
        gl.GetShaderInfoLog(shader, len, nullptr, log.data());
        gl.DeleteShader(shader);
        fail(fn, std::string("shader compile failed: ") + log.data());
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
    g_context.u_mode = gl.GetUniformLocation(program, "uMode");
    g_context.u_color = gl.GetUniformLocation(program, "uColor");
}

// The ids of a context that is gone are dropped, not deleted.
void sync_context(const char* fn) {
    uint64_t generation = gl_context_generation();
    if (g_context.generation == generation && g_context.program != 0) return;
    g_context = Context();
    g_context.generation = generation;
    load_functions(fn);
    build_program(fn);
}

// 36 vertices, position and normal interleaved, counter-clockwise from outside.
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
    out.reserve(36 * 6);
    for (auto& face : faces) {
        for (auto& sign : corner_signs) {
            for (int axis = 0; axis < 3; axis++) {
                double unit = face[0][axis] + sign[0] * face[1][axis] + sign[1] * face[2][axis];
                out.push_back((float)(unit * half[axis]));
            }
            for (int axis = 0; axis < 3; axis++) out.push_back((float)face[0][axis]);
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
    const GLsizei stride = 6 * sizeof(float);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)0);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (const void*)(3 * sizeof(float)));
    gl.EnableVertexAttribArray(1);
    g.vertex_count = (GLsizei)(data.size() / 6);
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

double current_aspect() {
    if (!gl_is_active()) return 0;
    SDL_Window* window = SDL_GL_GetCurrentWindow();
    int w = 0, h = 0;
    if (!window || !SDL_GetWindowSizeInPixels(window, &w, &h) || h <= 0) return 0;
    return (double)w / (double)h;
}

void draw_mesh(const Object& mesh, const double world[16], const double view[16], const double projection[16]) {
    const Object* geometry = find(mesh.geometry);
    const Object* material = find(mesh.material);
    if (!geometry || !material) return;

    double model_view[16], mvp[16], inverse[16];
    mat4_multiply(model_view, view, world);
    if (!mat4_invert(inverse, model_view)) return;
    mat4_multiply(mvp, projection, model_view);

    GLfloat mvp_f[16], normal_f[9];
    for (int i = 0; i < 16; i++) mvp_f[i] = (GLfloat)mvp[i];
    for (int col = 0; col < 3; col++)
        for (int row = 0; row < 3; row++) normal_f[col*3 + row] = (GLfloat)inverse[row*4 + col];

    // A mirrored transform turns the triangles the other way round.
    double det = world[0] * (world[5]*world[10] - world[9]*world[6])
               - world[4] * (world[1]*world[10] - world[9]*world[2])
               + world[8] * (world[1]*world[6]  - world[5]*world[2]);
    glFrontFace(det < 0 ? GL_CW : GL_CCW);

    gl.UniformMatrix4fv(g_context.u_mvp, 1, GL_FALSE, mvp_f);
    gl.UniformMatrix3fv(g_context.u_normal_matrix, 1, GL_FALSE, normal_f);
    gl.Uniform1i(g_context.u_mode, material->kind == Kind::Normal ? 1 : 0);
    gl.Uniform3f(g_context.u_color, (GLfloat)(material->color[0] / 255.0),
                 (GLfloat)(material->color[1] / 255.0), (GLfloat)(material->color[2] / 255.0));

    GpuGeometry& g = gpu_geometry(mesh.geometry, *geometry);
    gl.BindVertexArray(g.vao);
    glDrawArrays(GL_TRIANGLES, 0, g.vertex_count);
}

struct Visit {
    int64_t handle;
    double world[16];
};

}  // namespace

void install_backend() { viewport_aspect = current_aspect; }

void render(int64_t scene_handle, int64_t camera_handle, const char* fn) {
    const Object& root = object_at(scene_handle, fn);
    if (root.kind != Kind::Scene)
        fail(fn, "the first argument must be a \"scene\", " + std::to_string(scene_handle) +
                 " is a \"" + kind_name(root.kind) + "\"");
    const Object& camera = object_at(camera_handle, fn);
    if (!is_camera(camera.kind))
        fail(fn, "the second argument must be a camera, " + std::to_string(camera_handle) +
                 " is a \"" + kind_name(camera.kind) + "\"");
    SDL_Window* window = gl_is_active() ? SDL_GL_GetCurrentWindow() : nullptr;
    if (!window) fail(fn, "no GL window (call GL.WINDOW first)");

    sync_context(fn);

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    glViewport(0, 0, width, height);

    double projection[16], camera_world[16], view[16];
    projection_matrix(camera, projection, fn);
    world_matrix(camera_handle, camera_world);
    if (!mat4_invert(view, camera_world)) fail(fn, "the camera's transform cannot be inverted (a scale of 0)");

    glClearColor((GLfloat)(root.background[0] / 255.0), (GLfloat)(root.background[1] / 255.0),
                 (GLfloat)(root.background[2] / 255.0), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);

    gl.UseProgram(g_context.program);

    std::vector<Visit> pending;
    {
        Visit first;
        first.handle = scene_handle;
        local_matrix(root, first.world);
        pending.push_back(first);
    }
    while (!pending.empty()) {
        Visit at = pending.back();
        pending.pop_back();
        const Object* node = find(at.handle);
        if (!node || !node->visible) continue;
        if (node->kind == Kind::Mesh) draw_mesh(*node, at.world, view, projection);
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
    gl.BindVertexArray(0);
    gl.UseProgram(0);
    drop_freed_geometries();
}

}  // namespace scene
#endif
