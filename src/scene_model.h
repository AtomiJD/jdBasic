#pragma once

// SCENE.MODEL: shapes built from a few numbers, answered as a "geometry".
// No GL and no VM types.

#include "scene_core.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace scene {

// The options of one call. An option whose value is an array of arrays of
// numbers is in `lists`, every other one in `values`.
struct ModelOptions {
    std::vector<std::pair<std::string, Prop>> values;
    std::vector<std::pair<std::string, std::vector<std::vector<double>>>> lists;
};

// Builds the shape and answers the handle of a new "geometry". Raises a
// jdError that starts with `fn`; nothing is left behind then.
int64_t model(const std::string& operation, const ModelOptions& options, const char* fn);

}  // namespace scene
