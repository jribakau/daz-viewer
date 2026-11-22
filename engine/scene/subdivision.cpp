#include "engine/scene/subdivision.hpp"

#include <format>

namespace fv::scene {

namespace {
// A vector shorter than this has no direction: a frame axis along it is none
constexpr float kLeastLength = 1e-12f;

glm::vec3 unitOr0(const glm::vec3& v) {
  const float length = glm::length(v);
  return length > kLeastLength ? v / length : glm::vec3(0.0f);
}
}  // namespace

std::string Subdivision::firstProblem() const {
  size_t parents = cageCount;
  for(size_t k = 0; k < levels.size(); ++k) {
    const Stencils& level = levels[k];
    if(level.rowStart.empty() || level.rowStart.back() != level.column.size() || level.column.size() != level.weight.size())
      return std::format("its level {}'s rows don't match its columns and weights", k + 1);
    for(const uint32_t column : level.column)
      if(column >= parents)
        return std::format("its level {} reads vertex {} of the {} before it", k + 1, column, parents);
    parents = level.rows();
  }
  const size_t finest = finestCount();
  for(const glm::uvec4& quad : quads)
    for(glm::length_t c = 0; c < 4; ++c)
      if(quad[c] >= finest)
        return std::format("a quad of its has vertex {} of the finest level's {}", quad[c], finest);
  for(const uint32_t v : vertexOf)
    if(v >= finest)
      return std::format("a drawn vertex of its stands at vertex {} of the finest level's {}", v, finest);
  if(!texCoords.empty() && texCoords.size() != vertexOf.size())
    return std::format("it has {} texture coordinates for {} drawn vertices", texCoords.size(), vertexOf.size());
  return {};
}

std::string SubdivisionDetail::firstProblem(const Subdivision& subdivision) const {
  if(levels.size() > subdivision.levels.size())
    return std::format("it has detail for {} levels but makes {}", levels.size(), subdivision.levels.size());
  for(size_t k = 0; k < levels.size(); ++k) {
    const Level& d = levels[k];
    if(d.frame.size() != d.vertex.size() || d.offset.size() != d.vertex.size())
      return std::format("its level {}'s detail doesn't have a frame and an offset a vertex", k + 1);
    for(size_t i = 0; i < d.vertex.size(); ++i)
      if(d.vertex[i] >= subdivision.levels[k].rows() || d.frame[i] >= frames.size())
        return std::format("its level {}'s detail moves vertex {} in frame {}, which it hasn't", k + 1, d.vertex[i], d.frame[i]);
  }
  for(const Frame& frame : frames)
    for(const uint32_t v : frame)
      if(v >= subdivision.cageCount)
        return std::format("a frame of its is made from cage vertex {} of {}", v, subdivision.cageCount);
  return {};
}

glm::mat3 frameOf(std::span<const glm::vec3> cage, const SubdivisionDetail::Frame& frame) {
  const glm::vec3 n = unitOr0(glm::cross(cage[frame[1]] - cage[frame[0]], cage[frame[2]] - cage[frame[0]]));
  const glm::vec3 x = unitOr0(cage[frame[4]] - cage[frame[3]]);
  const glm::vec3 y = unitOr0(glm::cross(n, x));
  return glm::mat3(x, n, -y);
}

Vertices refine(const Subdivision& subdivision, std::span<const glm::vec3> cage, const SubdivisionDetail* detail, float detailScale) {
  // the detail's frames as the cage stands, each made once however many offsets are in it
  std::vector<glm::mat3> frames;
  if(detail) {
    frames.reserve(detail->frames.size());
    for(const SubdivisionDetail::Frame& frame : detail->frames)
      frames.push_back(frameOf(cage, frame) * detailScale);
  }

  // each level from the one before, then its detail on it
  std::vector<glm::vec3> level(cage.begin(), cage.end()), next;
  for(size_t k = 0; k < subdivision.levels.size(); ++k) {
    const Subdivision::Stencils& stencils = subdivision.levels[k];
    next.assign(stencils.rows(), glm::vec3(0.0f));
    for(size_t r = 0; r < next.size(); ++r)
      for(uint32_t i = stencils.rowStart[r]; i < stencils.rowStart[r + 1]; ++i)
        next[r] += stencils.weight[i] * level[stencils.column[i]];
    if(detail && k < detail->levels.size()) {
      const SubdivisionDetail::Level& moves = detail->levels[k];
      for(size_t i = 0; i < moves.vertex.size(); ++i)
        next[moves.vertex[i]] += frames[moves.frame[i]] * moves.offset[i];
    }
    std::swap(level, next);
  }

  // each finest vertex's normal: its quads' cross products of their diagonals, twice their areas
  std::vector<glm::vec3> normals(level.size(), glm::vec3(0.0f));
  for(const glm::uvec4& q : subdivision.quads) {
    const glm::vec3 area = glm::cross(level[q.z] - level[q.x], level[q.w] - level[q.y]);
    for(glm::length_t c = 0; c < 4; ++c)
      normals[q[c]] += area;
  }
  Vertices out;
  out.positions.reserve(subdivision.vertexOf.size());
  out.normals.reserve(subdivision.vertexOf.size());
  for(const uint32_t v : subdivision.vertexOf) {
    out.positions.push_back(level[v]);
    const glm::vec3 n = unitOr0(normals[v]);
    out.normals.push_back(n == glm::vec3(0.0f) ? glm::vec3(0.0f, 1.0f, 0.0f) : n);
  }
  out.texCoords = subdivision.texCoords;
  return out;
}

}  // namespace fv::scene
