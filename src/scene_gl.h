#pragma once

#include "scene_core.h"

#include <cstdint>
#include <string>

namespace scene {

// Hooks the backend into the core (the window's aspect ratio).
void install_backend();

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

}  // namespace scene
