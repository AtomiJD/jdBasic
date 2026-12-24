#pragma once

#include "scene_core.h"

#include <cstdint>
#include <string>
#include <vector>

namespace scene {

// Hooks the backend into the core (the window's aspect ratio).
void install_backend();

// Closes the context that SCENE draws in without a GL window, if there is one.
void close_hidden_context();

// What the last drawing did. Reading it waits for the graphics card's time.
const Stats& stats();

// The bytes the pictures of one GL context may take together.
int64_t texture_limit();
void set_texture_limit(int64_t bytes);

// Draws the tree below `scene_handle` as seen from `camera_handle` into the
// current GL window.
void render(int64_t scene_handle, int64_t camera_handle, const char* fn);

// Draws the same into a picture of width x height and writes it as a PNG.
// Without a GL window it draws in a context of its own. view_or_null
// replaces the scene's view.
void snapshot(int64_t scene_handle, int64_t camera_handle, const std::string& path,
              int width, int height, const View* view_or_null, const char* fn);

// What SCENE.PRELOAD is asked for beyond the scene and the camera: the size
// of the pictures (0 is the GL window's), the lens steps to make ready beyond
// those the camera has on, and whether the hidden lights shine in one more drawing.
struct PreloadOptions {
    int width = 0, height = 0;
    std::vector<std::string> lens;
    bool lights = false;
};

// Draws the tree below `scene_handle`, what is hidden and what lies outside
// the picture included, into a picture that is thrown away, so the GL context
// holds every program, buffer, texture, shadow picture, atlas and lens
// picture that a drawing of it needs.
void preload(int64_t scene_handle, int64_t camera_handle, const PreloadOptions& options, const char* fn);

// Writes eight views of a node and what is below it as one PNG of 4 x 2 cells.
void sheet(int64_t node_handle, const std::string& path, int cell, View mode, const char* fn);

// How two picture files differ, pixel by pixel.
struct Compared {
    int width = 0, height = 0;
    int64_t differing = 0;
    double share = 0;
    int largest = 0;
    bool sizes_differ = false;
};
// A pixel differs when one of its four parts is more than `tolerance` apart.
// Needs no GL.
Compared compare_pictures(const std::string& path_a, const std::string& path_b, int tolerance, const char* fn);

// What make_picture makes of a picture file.
enum class Making { Resize, Tile, Normal, Roughness, Occlusion };
struct PictureOptions {
    int width = 0, height = 0;  // 0 keeps the size of the source
    bool wrap = true;
    double blend = 0.25;
    double strength = 1;
    double low = 0.4, high = 1;
    int radius = 0;  // 0 takes a 64th of the longer side
    bool alone = false;
};
// Writes `target` (a PNG) and puts its size into the options. Needs no GL.
void make_picture(const std::string& source, const std::string& target, Making making, PictureOptions& options, const char* fn);

}  // namespace scene
