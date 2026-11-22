#pragma once

#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace fv::render {

/// The rain's cells a frame draws (the old renderer's rain_cells: RainPass, shaders/rain.h): those of
/// `cellSize` metres round the eye within `reach` that the view of `ray` sees, in the drops' sheared
/// coordinates: x and z along the ground sheared by `shear` (a drop at height y is at x + shear.x y,
/// z + shear.y y), y up. At most `limit`, the nearest kept.
inline std::vector<glm::ivec4> rainCells(const scene::RayFrame& ray, glm::vec2 shear, float cellSize, float reach, size_t limit) {
  std::vector<glm::ivec4> cells;
  if(cellSize <= 0.0f || reach <= 0.0f || limit == 0)
    return cells;
  // the view's planes through the eye, their normals inward, and the eye's own across the view
  const glm::vec3          forward = glm::normalize(ray.forward);
  std::array<glm::vec3, 5> planes{};
  const auto               inward = [&](glm::vec3 n) { return glm::dot(n, forward) < 0.0f ? -n : n; };
  for(int s = 0; s < 2; ++s) {
    const float sign      = s == 0 ? 1.0f : -1.0f;
    planes[size_t(s)]     = inward(glm::cross(ray.forward + sign * ray.right, ray.up));
    planes[size_t(2 + s)] = inward(glm::cross(ray.forward + sign * ray.up, ray.right));
  }
  planes[4]          = forward;
  const auto outside = [&](const glm::vec3& lo, const glm::vec3& hi) {
    for(const glm::vec3& n : planes) {
      // the box's corner farthest along the plane's normal
      const glm::vec3 c(n.x >= 0.0f ? hi.x : lo.x, n.y >= 0.0f ? hi.y : lo.y, n.z >= 0.0f ? hi.z : lo.z);
      if(glm::dot(n, c - ray.eye) < 0.0f)
        return true;
    }
    return false;
  };

  const glm::vec3& eye = ray.eye;
  const int        y0  = int(std::floor((eye.y - reach) / cellSize));
  const int        y1  = int(std::floor((eye.y + reach) / cellSize));
  struct Found {
    glm::ivec4 cell;
    float      distance;
  };
  std::vector<Found> found;
  for(int j = y0; j <= y1; ++j) {
    const float lowY = float(j) * cellSize, highY = lowY + cellSize;
    // the sheared ground's square under the eye's sphere at these heights
    const float hx = eye.x - shear.x * eye.y, hz = eye.z - shear.y * eye.y;
    const float slantX = std::abs(shear.x) * (reach + cellSize), slantZ = std::abs(shear.y) * (reach + cellSize);
    const int i0 = int(std::floor((hx - reach - slantX) / cellSize)), i1 = int(std::floor((hx + reach + slantX) / cellSize));
    const int l0 = int(std::floor((hz - reach - slantZ) / cellSize)), l1 = int(std::floor((hz + reach + slantZ) / cellSize));
    for(int i = i0; i <= i1; ++i)
      for(int l = l0; l <= l1; ++l) {
        // the cell's box in the world: its square sheared over its height
        const float ax = float(i) * cellSize, az = float(l) * cellSize;
        const glm::vec3 lo(ax + std::min(shear.x * lowY, shear.x * highY), lowY, az + std::min(shear.y * lowY, shear.y * highY));
        const glm::vec3 hi(ax + cellSize + std::max(shear.x * lowY, shear.x * highY), highY,
                           az + cellSize + std::max(shear.y * lowY, shear.y * highY));
        const float     d = glm::length(glm::clamp(eye, lo, hi) - eye);
        if(d > reach || outside(lo, hi))
          continue;
        found.push_back({glm::ivec4(i, j, l, 0), d});
      }
  }
  if(found.size() > limit) {
    std::nth_element(found.begin(), found.begin() + std::ptrdiff_t(limit), found.end(),
                     [](const Found& a, const Found& b) { return a.distance < b.distance; });
    found.resize(limit);
  }
  cells.reserve(found.size());
  for(const Found& f : found)
    cells.push_back(f.cell);
  return cells;
}

}  // namespace fv::render
