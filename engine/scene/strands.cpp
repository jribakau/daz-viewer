#include "engine/scene/strands.hpp"

#include "engine/core/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace fv::scene {

namespace {
// A bias or gain that leaves its input as it is
constexpr double kEvenBlend = 0.5;
// The bias and gain a blend takes, kept off 0 and 1, where Perlin's functions are a step
constexpr double kLeastBlend = 1e-4;

double biasOf(double t, double b) {
  return b == kEvenBlend ? t : std::pow(t, std::log(std::clamp(b, kLeastBlend, 1.0 - kLeastBlend)) / std::log(kEvenBlend));
}
double gainOf(double t, double g) {
  return t < kEvenBlend ? biasOf(2.0 * t, 1.0 - g) / 2.0 : 1.0 - biasOf(2.0 - 2.0 * t, 1.0 - g) / 2.0;
}

// lodPlace's hash (SplitMix64's finalizer: Steele, Lea and Flood 2014), and the bits of it a place
// is made of: as many as a float holds exactly, so no place rounds up to 1
constexpr uint64_t kLodIncrement = 0x9E3779B97F4A7C15ull;
constexpr uint64_t kLodMixA      = 0xBF58476D1CE4E5B9ull;
constexpr uint64_t kLodMixB      = 0x94D049BB133111EBull;
constexpr int      kLodBits      = 24;

// lodPlace's place as the whole number of its bits: a place is this over 2^kLodBits, so the two sort alike
uint32_t lodKey(size_t strand) {
  uint64_t x = (uint64_t(strand) + 1) * kLodIncrement;
  x          = (x ^ (x >> 30)) * kLodMixA;
  x          = (x ^ (x >> 27)) * kLodMixB;
  x ^= x >> 31;
  return uint32_t(x >> (64 - kLodBits));
}
}  // namespace

float lodPlace(size_t strand) {
  return float(lodKey(strand)) / float(uint64_t(1) << kLodBits);
}

void sortByLod(std::vector<size_t>& strands) {
  // each strand's place hashed once (a group grows up to half a million hairs), not at every comparison
  std::vector<std::pair<uint32_t, size_t>> keyed;
  keyed.reserve(strands.size());
  for(const size_t strand : strands)
    keyed.emplace_back(lodKey(strand), strand);
  std::ranges::sort(keyed);
  for(size_t i = 0; i < keyed.size(); ++i)
    strands[i] = keyed[i].second;
}

float biasGain(float t, float bias, float gain) {
  return float(gainOf(biasOf(std::clamp(double(t), 0.0, 1.0), bias), gain));
}

void Strands::appendTriangles(size_t i, std::vector<uint32_t>& indices) const {
  const uint32_t first = start[i], last = start[i + 1];
  const uint32_t segmentBase = first - uint32_t(i);  // the strand's first segment among them all
  const auto     piece       = [&](uint32_t a, uint32_t b) {
    indices.insert(indices.end(), {2 * a, 2 * a + 1, 2 * b + 1, 2 * a, 2 * b + 1, 2 * b});
  };
  for(uint32_t c = first; c + 1 < last; ++c) {
    if(pieces < kMostPieces) {
      piece(c, c + 1);
      continue;
    }
    const auto middle = uint32_t(points.size()) + segmentBase + (c - first);
    piece(c, middle);
    piece(middle, c + 1);
  }
}

std::string Strands::firstProblem(size_t cageCount) const {
  if(pieces < 1 || pieces > kMostPieces)
    return std::format("its segments are drawn in {} pieces, not 1 to {}", pieces, kMostPieces);
  if(start.empty() || start.front() != 0 || start.back() != points.size())
    return "its strands don't cover its points";
  for(size_t i = 0; i + 1 < start.size(); ++i)
    if(start[i + 1] < start[i] + 2)
      return std::format("strand {} has fewer than two points", i);
  for(const uint32_t p : points)
    if(p >= cageCount)
      return std::format("a strand runs through point {} of {}", p, cageCount);
  if(halfWidth.size() != points.size() || along.size() != points.size())
    return std::format("{} widths and {} places along for {} points", halfWidth.size(), along.size(), points.size());
  if(!shift.empty() && shift.size() != points.size())
    return std::format("{} shifts for {} points", shift.size(), points.size());
  if(dynamics.empty() != dynamicsOf.empty() || (!dynamicsOf.empty() && dynamicsOf.size() != strandCount()))
    return std::format("{} strands' dynamics for {} strands, of {}", dynamicsOf.size(), strandCount(), dynamics.size());
  for(size_t i = 0; i < dynamicsOf.size(); ++i)
    if(dynamicsOf[i] != kStill && dynamicsOf[i] >= dynamics.size())
      return std::format("strand {} settles by dynamics {}, of {}", i, dynamicsOf[i], dynamics.size());
  return {};
}

glm::vec3 rootsMiddle(const Strands& strands, std::span<const glm::vec3> cage) {
  const size_t count = strands.strandCount();
  if(count == 0)
    return glm::vec3(0.0f);
  glm::dvec3 middle(0.0);
  for(size_t i = 0; i < count; ++i)
    middle += glm::dvec3(cage[strands.points[strands.start[i]]]);
  return glm::vec3(middle / double(count));
}

Vertices expandStrands(const Strands& strands, std::span<const glm::vec3> cage) {
  Vertices     out;
  const size_t drawn = strands.drawnCount();
  out.positions.resize(drawn);
  out.normals.resize(drawn);
  out.texCoords.resize(drawn);
  const size_t count = strands.strandCount();
  if(count == 0)
    return out;
  const glm::vec3 centre = rootsMiddle(strands, cage);

  std::vector<glm::vec3> across(strands.points.size());
  const auto             points  = uint32_t(strands.points.size());
  const bool             shifted = !strands.shift.empty();
  core::parallelFor(count, core::backgroundThreads(), [&](size_t i) {
    const uint32_t first = strands.start[i], last = strands.start[i + 1];
    glm::vec3      kept(0.0f);
    bool           have  = false;
    const auto     place = [&](uint32_t drawnPoint, const glm::vec3& at, const glm::vec3& side, const glm::vec3& normal,
                               float half, float v) {
      out.positions[2 * drawnPoint]     = at - side * half;
      out.positions[2 * drawnPoint + 1] = at + side * half;
      out.normals[2 * drawnPoint] = out.normals[2 * drawnPoint + 1] = normal;
      out.texCoords[2 * drawnPoint]                                 = glm::vec2(0.0f, v);
      out.texCoords[2 * drawnPoint + 1]                             = glm::vec2(1.0f, v);
    };
    const auto normalOf = [](const glm::vec3& side, const glm::vec3& along, const glm::vec3& outward) {
      glm::vec3 n = glm::cross(side, along);
      n           = glm::length(n) > 0.0f ? glm::normalize(n) : outward;
      return glm::dot(n, outward) < 0.0f ? -n : n;
    };
    std::vector<glm::vec3> centres;  // where its points are drawn about, off them by their shift
    if(shifted)
      centres.resize(last - first);
    for(uint32_t c = first; c < last; ++c) {
      glm::vec3       at = cage[strands.points[c]];
      const glm::vec3 t  = cage[strands.points[c + 1 < last ? c + 1 : c]] - cage[strands.points[c > first ? c - 1 : c]];
      const glm::vec3 r  = at - centre;
      glm::vec3       s  = glm::cross(t, r);
      const float     tl = glm::length(t);
      if(!(glm::length(s) > kRibbonLeastAcross * tl * glm::length(r))) {
        // straight out from the middle here: the last point's across, or any across the strand
        if(have)
          s = kept;
        else if(tl > 0.0f && std::abs(t.y) < kRibbonNotUpright * tl)
          s = glm::vec3(t.z, 0.0f, -t.x);
        else
          s = glm::vec3(0.0f, -t.z, t.y);
      }
      s         = glm::length(s) > 0.0f ? glm::normalize(s) : glm::vec3(1.0f, 0.0f, 0.0f);
      across[c] = kept       = s;
      have                   = true;
      const glm::vec3 normal = normalOf(s, t, r);
      if(shifted) {
        at += s * strands.shift[c].x + normal * strands.shift[c].y;
        centres[c - first] = at;
      }
      place(c, at, s, normal, strands.halfWidth[c], strands.along[c]);
    }
    if(strands.pieces < Strands::kMostPieces)
      return;
    // each segment's middle, on its chord, across between its ends' acrosses
    const uint32_t segmentBase = first - uint32_t(i);
    for(uint32_t c = first; c + 1 < last; ++c) {
      const glm::vec3 a  = shifted ? centres[c - first] : cage[strands.points[c]];
      const glm::vec3 b  = shifted ? centres[c + 1 - first] : cage[strands.points[c + 1]];
      const glm::vec3 at = (a + b) * 0.5f;
      glm::vec3       s  = across[c] + across[c + 1];
      s                  = glm::length(s) > 0.0f ? glm::normalize(s) : across[c];
      place(points + segmentBase + (c - first), at, s, normalOf(s, b - a, at - centre),
            (strands.halfWidth[c] + strands.halfWidth[c + 1]) * 0.5f, (strands.along[c] + strands.along[c + 1]) * 0.5f);
    }
  });
  return out;
}

}  // namespace fv::scene
