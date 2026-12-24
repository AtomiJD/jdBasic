#pragma once

// Picking and the orbit of a camera: rays against the triangles of the
// meshes of a tree, on the CPU. No GL in here.

#include <cstdint>
#include <vector>

namespace scene {

// A ray in the world: a start, a direction of length 1 and how far it reaches.
struct Ray {
    double origin[3] = {0, 0, 0};
    double direction[3] = {0, 0, 1};
    double reach = 0;  // infinity for a ray without end
};

// A front face a ray met.
struct Hit {
    int64_t node = 0;
    double distance = -1;
    double point[3] = {0, 0, 0};
    double normal[3] = {0, 0, 0};
    double uv[2] = {0, 0};
    int64_t triangle = -1;
    int64_t instance = -1;
};

// The ray through the point x, y of a picture of width x height drawn from the
// camera, from the near plane to the far plane. A width of 0 takes the GL window.
Ray picture_ray(int64_t camera, double x, double y, double width, double height, const char* fn);

// A ray from origin along direction, checked; reach above 0 or infinity.
Ray world_ray(const double origin[3], const double direction[3], double reach, const char* fn);

// The nearest front face below root; false when there is none.
bool nearest_hit(int64_t root, const Ray& ray, Hit& out, const char* fn);

// Every front face below root, the nearest first, at most `limit`.
std::vector<Hit> all_hits(int64_t root, const Ray& ray, size_t limit, const char* fn);

// Turns, zooms and pans a camera around target; writes the camera and
// answers the new target.
// Turns a camera on its place by degrees and moves it: ahead, to its right, up.
void fly(int64_t camera, double turnx, double turny, const double move[3], double place[3], const char* fn);
void orbit(int64_t camera, const double target[3], double turnx, double turny, double zoom,
           double panx, double pany, double new_target[3], const char* fn);

}  // namespace scene
