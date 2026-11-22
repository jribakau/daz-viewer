#include "engine/render/strand_settle.hpp"

#include "engine/scene/strands.hpp"

#include <algorithm>
#include <cmath>

namespace fv::render {

SettleTables settleTables(const scene::RenderScene& scene, std::span<const size_t> positionOffset, std::span<const size_t> normalOffset) {
  SettleTables out;
  out.partLive.assign(scene.parts.size(), 0);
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
            d.shapeRoot + (d.shapeTip - d.shapeRoot) * scene::biasGain(strands.along[c], d.shapeBias, d.shapeGain);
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
    const auto strandBase = uint32_t(out.strands.size());
    for(size_t i = 0; i < strands.strandCount(); ++i)
      out.strands.push_back({.first  = pointBase + strands.start[i],
                             .count  = strands.start[i + 1] - strands.start[i],
                             .set    = setIndex,
                             .middle = uint32_t(strands.points.size() + strands.start[i] - i)});
    // and the share of them drawn while it moves: the strands at the head of its parts' triangles, so
    // what the ribbons draw is what the live BLAS is built over
    const float share     = liveShare(strands);
    const auto  liveFirst = uint32_t(out.live.size());
    if(strands.lodOrdered) {
      std::vector<uint32_t> walked;
      for(size_t p = 0; p < scene.parts.size(); ++p)
        if(scene.parts[p].vertices == settling.vertices)
          out.partLive[p] = liveTriangles(strands, scene.parts[p].indices.items(), share, &walked);
      std::ranges::sort(walked);
      walked.erase(std::ranges::unique(walked).begin(), walked.end());  // a part drawn twice draws them once
      for(const uint32_t i : walked)
        out.live.push_back(strandBase + i);
    }
    out.setLive.push_back({.first = liveFirst, .count = uint32_t(out.live.size()) - liveFirst, .share = share});
    for(size_t c = 0; c < strands.points.size(); ++c) {
      out.pointCage.push_back(cageBase + strands.points[c]);
      out.halfWidth.push_back(strands.halfWidth[c]);
      out.shift.push_back(strands.shift.empty() ? glm::vec2(0.0f) : strands.shift[c]);
    }
    out.drawnVertices += strands.drawnCount();
  }
  return out;
}

float liveShare(const scene::Strands& strands) {
  // two triangles a piece of a segment (Strands::appendTriangles)
  const size_t triangles = strands.segmentCount() * 2 * strands.pieces;
  if(triangles <= kLiveTriangles)
    return 1.0f;
  return std::max(float(double(kLiveTriangles) / double(triangles)), kLeastLiveShare);
}

uint32_t liveTriangles(const scene::Strands& strands, std::span<const uint32_t> indices, float share, std::vector<uint32_t>* walked) {
  const size_t count = indices.size() / 3;
  size_t       at    = 0;
  while(at < count) {
    // a strand's triangles start at its root's first edge vertex (2 c of point c: appendTriangles)
    const uint32_t vertex = indices[at * 3];
    if(vertex % 2 != 0)
      break;
    const auto root = std::ranges::lower_bound(strands.start, vertex / 2);
    if(root == strands.start.end() || *root != vertex / 2 || root + 1 == strands.start.end())
      break;
    const auto   strand = size_t(root - strands.start.begin());
    const size_t its    = size_t(root[1] - root[0] - 1) * 2 * strands.pieces;
    if((at > 0 && scene::lodPlace(strand) >= share) || at + its > count)
      break;
    at += its;
    if(walked)
      walked->push_back(uint32_t(strand));
  }
  return uint32_t(at);
}

void SettlePace::frame(bool fresh, bool asked, bool watched) {
  if(fresh) {
    m_live = asked && watched;
    m_owed = 0.0;
  } else if(!watched)
    m_live = false;
}

uint32_t SettlePace::steps(double gap, double left) {
  const auto   step = double(shaderio::kSettleStep);
  const double most = std::max(std::ceil(left / step), 1.0);
  if(!m_live)
    return uint32_t(std::min(most, double(kSettleStepsAFrame)));
  m_owed           = std::min(m_owed + gap, double(kLiveStepsAFrame) * step);
  const auto steps = uint32_t(std::clamp(std::floor(m_owed / step), 1.0, std::min(most, double(kLiveStepsAFrame))));
  m_owed           = std::max(m_owed - double(steps) * step, 0.0);
  return steps;
}

}  // namespace fv::render
