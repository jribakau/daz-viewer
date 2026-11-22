#include "engine/scene/scene.hpp"

#include "engine/scene/strands.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace fv::scene {

namespace {
constexpr double kDegreesPerSample = 1.0;  // LightProfile's samples' spacing
}  // namespace

float LightProfile::at(float cosAngle) const {
  if(samples.empty())
    return 1.0f;
  const double degrees = std::acos(std::clamp(double(cosAngle), -1.0, 1.0)) * 180.0 / std::numbers::pi;
  const double place   = std::clamp(degrees / kDegreesPerSample, 0.0, double(samples.size() - 1));
  const auto   below   = size_t(place);
  const size_t above   = std::min(below + 1, samples.size() - 1);
  const double share   = place - double(below);
  return float(double(samples[below]) + share * (double(samples[above]) - double(samples[below])));
}

float LightProfile::solidAngle() const {
  if(samples.size() < 2)
    return float(4.0 * std::numbers::pi);
  // 2 pi times the integral of the curve times sin over the angle: each sample's band of the sphere,
  // the curve taken linear across it (the trapezoid rule on f sin)
  const double step = kDegreesPerSample * std::numbers::pi / 180.0;
  double       sum  = 0.0;
  for(size_t i = 0; i + 1 < samples.size(); ++i) {
    const double a = double(i) * step, b = a + step;
    sum += 0.5 * (double(samples[i]) * std::sin(a) + double(samples[i + 1]) * std::sin(b)) * step;
  }
  return float(2.0 * std::numbers::pi * sum);
}

uint32_t packColor(const glm::vec4& linear) {
  constexpr float kSteps = 255.0f;
  const glm::vec4 held   = glm::clamp(linear, 0.0f, 1.0f) * kSteps + 0.5f;
  return uint32_t(held.x) | uint32_t(held.y) << 8u | uint32_t(held.z) << 16u | uint32_t(held.w) << 24u;
}

Bounds RenderScene::bounds() const {
  Bounds bounds;
  // a vertex set the parts of a mesh share is added once for each transform it is placed at, not once
  // a part: the port test's figure has 22 parts on one set of 2.45 M vertices
  std::vector<std::vector<glm::mat4>> added(vertices.size());
  for(const Placement& placement : placements) {
    if(placement.part >= parts.size() || parts[placement.part].vertices >= vertices.size())
      continue;
    std::vector<glm::mat4>& at = added[parts[placement.part].vertices];
    if(std::ranges::find(at, placement.toWorld) != at.end())
      continue;
    at.push_back(placement.toWorld);
    for(const glm::vec3& p : vertices[parts[placement.part].vertices].positions)
      bounds.add(glm::vec3(placement.toWorld * glm::vec4(p, 1.0f)));
  }
  return bounds;
}

uint64_t RenderScene::placedTriangleCount() const {
  uint64_t count = 0;
  for(const Placement& placement : placements)
    if(placement.part < parts.size())
      count += parts[placement.part].triangleCount();
  return count;
}

std::string RenderScene::firstProblem() const {
  return firstProblem([](size_t) { return false; });
}

std::string RenderScene::firstProblem(const std::function<bool(size_t set)>& checked) const {
  std::vector<bool> known(vertices.size());
  for(size_t i = 0; i < vertices.size(); ++i)
    known[i] = checked(i);
  for(size_t i = 0; i < vertices.size(); ++i) {
    if(known[i])
      continue;
    const Vertices& set = vertices[i];
    if(set.positions.empty())
      return std::format("vertex set {} is empty", i);
    if(!set.normals.empty() && set.normals.size() != set.positions.size())
      return std::format("vertex set {} has {} normals for {} positions", i, set.normals.size(), set.positions.size());
    if(!set.texCoords.empty() && set.texCoords.size() != set.positions.size())
      return std::format("vertex set {} has {} texture coordinates for {} positions", i, set.texCoords.size(),
                         set.positions.size());
    if(!set.tangents.empty() && set.tangents.size() != set.positions.size())
      return std::format("vertex set {} has {} tangents for {} positions", i, set.tangents.size(), set.positions.size());
    if(!set.colors.empty() && set.colors.size() != set.positions.size())
      return std::format("vertex set {} has {} colours for {} positions", i, set.colors.size(), set.positions.size());
  }
  for(size_t i = 0; i < images.size(); ++i)
    if(!images[i] || images[i]->levels.empty() || images[i]->width == 0 || images[i]->height == 0)
      return std::format("image {} is empty", i);
  for(size_t i = 0; i < materials.size(); ++i)
    for(const TextureRef* texture : materials[i].textures())
      if(texture->image && *texture->image >= images.size())
        return std::format("material {} reads image {}, of {}", i, *texture->image, images.size());
  for(size_t i = 0; i < parts.size(); ++i) {
    const Part& part = parts[i];
    if(part.vertices >= vertices.size())
      return std::format("part {} indexes vertex set {}, of {}", i, part.vertices, vertices.size());
    if(part.indices.empty())
      return std::format("part {} has no triangles", i);
    if(part.indices.size() % 3 != 0)
      return std::format("part {} has {} indices, not whole triangles", i, part.indices.size());
    if(part.material >= materials.size())
      return std::format("part {} uses material {}, of {}", i, part.material, materials.size());
    if(known[part.vertices])
      continue;
    const size_t count = vertices[part.vertices].positions.size();
    for(const uint32_t index : part.indices)
      if(index >= count)
        return std::format("part {} has an index {} past its {} vertices", i, index, count);
  }
  for(size_t i = 0; i < placements.size(); ++i)
    if(placements[i].part >= parts.size())
      return std::format("placement {} names part {}, of {}", i, placements[i].part, parts.size());
  for(size_t i = 0; i < settling.size(); ++i) {
    const SettlingStrands& s = settling[i];
    if(s.vertices >= vertices.size() || !s.strands)
      return std::format("settling strands {} draw vertex set {}, of {}", i, s.vertices, vertices.size());
    if(std::string problem = s.strands->firstProblem(s.cage.size()); !problem.empty())
      return std::format("settling strands {}: {}", i, problem);
    if(vertices[s.vertices].positions.size() != s.strands->drawnCount()
       || vertices[s.vertices].normals.size() != s.strands->drawnCount())
      return std::format("settling strands {} draw {} vertices, where vertex set {} has {}", i, s.strands->drawnCount(),
                         s.vertices, vertices[s.vertices].positions.size());
    for(size_t j = 0; j < i; ++j)
      if(settling[j].vertices == s.vertices)
        return std::format("vertex set {} settles twice", s.vertices);
  }
  return {};
}

}  // namespace fv::scene
