#pragma once

#include <cstdint>

namespace scene {

// Hooks the backend into the core (the window's aspect ratio).
void install_backend();

// Draws the tree below `scene_handle` as seen from `camera_handle` into the
// current GL window.
void render(int64_t scene_handle, int64_t camera_handle, const char* fn);

}  // namespace scene
