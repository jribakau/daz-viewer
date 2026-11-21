#include "engine/render/strand_settle.hpp"

#include "engine/scene/strands.hpp"

#include <algorithm>
#include <cmath>

namespace fv::render {

namespace {
// Perlin's bias and gain at an even blend, and the nearest to 0 or 1 a bias is taken at (its power
// would be endless there), as daz::biasGain has them
constexpr double kEvenBlend  = 0.5;
constexpr double kLeastBlend = 1e-4;

double biasOf(double t, double b) {
  return b == kEvenBlend ? t : std::pow(t, std::log(std::clamp(b, kLeastBlend, 1.0 - kLeastBlend)) / std::log(kEvenBlend));
}
double gainOf(double t, double g) {
  return t < kEvenBlend ? biasOf(2.0 * t, 1.0 - g) / 2.0 : 1.0 - biasOf(2.0 - 2.0 * t, 1.0 - g) / 2.0;
}
}  // namespace

float settleBiasGain(float t, float bias, float gain) {
  return float(gainOf(biasOf(std::clamp(double(t), 0.0, 1.0), bias), gain));
}

SettleTables settleTables(const scene::RenderScene& scene, std::span<const size_t> positionOffset, std::span<const size_t> normalOffset) {
  SettleTables out;
  for(const scene::SettlingStrands& settling : scene.settling) {
    const scene::Strands& strands   = *settling.strands;
    const auto            cageBase  = uint32_t(out.cage.size());
    const auto            pointBase = uint32_t(out.pointCage.size());
    const auto            dynBase   = uint32_t(out.dynamics.size());
    const auto            setIndex  = uint32_t(out.sets.size());
    for(const glm::vec3& p : settling.cage)
      out.cage.emplace_back(p, 0.0f);
    for(const scene::Strands::Dynamics& d : strands.dynamics)
      out.dynamics.push_back(
          {.damping = d.damping, .friction = d.friction, .offset = d.offset, .strength = d.strength, .collides = d.collides ? 1u : 0u});

    // each guide that settles: a chain of its points, none of them another's
    std::vector<bool> taken(settling.cage.size(), false);
    for(size_t i = 0; i < strands.strandCount(); ++i) {
      if(i >= strands.dynamicsOf.size() || strands.dynamicsOf[i] == scene::Strands::kStill)
        continue;
      const uint32_t first = strands.start[i], last = strands.start[i + 1];
      if(std::any_of(strands.points.begin() + first, strands.points.begin() + last, [&](uint32_t p) { return taken[p]; }))
        continue;  // a hair grown about a guide: it moves with it
      const scene::Strands::Dynamics& d = strands.dynamics[strands.dynamicsOf[i]];
      out.chains.push_back(
          {.first = uint32_t(out.position.size()), .count = last - first, .dynamics = dynBase + strands.dynamicsOf[i]});
      const auto at = [&](uint32_t c) { return settling.cage[strands.points[c]]; };
      for(uint32_t c = first; c < last; ++c) {
        taken[strands.points[c]] = true;
        // its segment to the next point keeps its shape as firmly as its place along the strand says;
        // the root stays
        const float stiffness =
            d.shapeRoot + (d.shapeTip - d.shapeRoot) * settleBiasGain(strands.along[c], d.shapeBias, d.shapeGain);
        out.position.emplace_back(at(c), c == first ? 0.0f : 1.0f);
        out.rest.emplace_back(
            at(c), c + 1 < last ? shaderio::settleShapeShare(stiffness, d.bend, glm::distance(at(c), at(c + 1))) : 0.0f);
        out.cageOf.push_back(cageBase + strands.points[c]);
      }
    }

    // its ribbons, every strand of it, drawn where the scene's positions and normals hold its set
    out.sets.push_back({.centre    = glm::vec4(scene::rootsMiddle(strands, settling.cage), 0.0f),
                        .positions = uint32_t(positionOffset[settling.vertices]),
                        .normals   = uint32_t(normalOffset[settling.vertices]),
                        .pieces    = strands.pieces,
                        .first     = pointBase});
    for(size_t i = 0; i < strands.strandCount(); ++i)
      out.strands.push_back({.first  = pointBase + strands.start[i],
                             .count  = strands.start[i + 1] - strands.start[i],
                             .set    = setIndex,
                             .middle = uint32_t(strands.points.size() + strands.start[i] - i)});
    for(size_t c = 0; c < strands.points.size(); ++c) {
      out.pointCage.push_back(cageBase + strands.points[c]);
      out.halfWidth.push_back(strands.halfWidth[c]);
      out.shift.push_back(strands.shift.empty() ? glm::vec2(0.0f) : strands.shift[c]);
    }
    out.drawnVertices += strands.drawnCount();
  }
  return out;
}

}  // namespace fv::render
