#include "engine/daz/follow.hpp"

#include "engine/core/parallel.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

namespace fv::daz {

namespace {
// A grid cell's edge, a multiple of the edge that would give each triangle a cell of its own: about
// three triangles filed in each. Smaller cells file a triangle in more of them; larger ones make a
// search try more triangles.
constexpr float kCellScale = 1.5f;
// The most cells a grid has, whatever its surface: a few megabytes of offsets
constexpr double kMostCells = 4e6;
// The least extent a grid's box has along an axis, in the positions' units: a flat surface's
constexpr float kLeastExtent = 1e-3f;
// Shaved off the distance to a cell's walls, so float error can't pass over a triangle in it that is
// the closest by less
constexpr float kWallSlack = 1e-4f;
// Points bound one after another on a thread: each starts from the triangle the one before found
// (a mesh's vertices follow each other over its surface), so the search passes over most cells
constexpr size_t kBindChunk = 1024;

// The words a limb's first bone's name starts with, once its side is off: Genesis 9's ("l_thigh",
// "l_upperarm"), Genesis 3 and 8's ("lThighBend", "lShldrBend") and Genesis 1 and 2's ("lThigh")
struct LimbWord {
  std::string_view word;
  Limb             left, right;
};
constexpr std::array kLimbWords = {
    LimbWord{"thigh", Limb::LeftThigh, Limb::RightThigh}, LimbWord{"shin", Limb::LeftShin, Limb::RightShin},
    LimbWord{"foot", Limb::LeftFoot, Limb::RightFoot},    LimbWord{"shldr", Limb::LeftArm, Limb::RightArm},
    LimbWord{"upperarm", Limb::LeftArm, Limb::RightArm},  LimbWord{"forearm", Limb::LeftArm, Limb::RightArm},
    LimbWord{"hand", Limb::LeftHand, Limb::RightHand},
};
// The head's bone, which has no side
constexpr std::string_view kHeadWord = "head";
// Genesis 9's side prefixes ("l_"), before the letter Genesis 3 and 8 use alone ("lShin")
constexpr std::string_view kLeftPrefix = "l_", kRightPrefix = "r_";

// The closest point to p of triangle abc (Ericson, Real-Time Collision Detection 5.1.5): a, b and c's
// weights, and its squared distance
struct OnTriangle {
  glm::vec3 weights;
  float     distance2;
};
OnTriangle closestOn(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
  const glm::vec3 ab = b - a, ac = c - a, ap = p - a, bp = p - b, cp = p - c;
  const float     d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
  const float     d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
  const float     d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
  const float     vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
  float           v = 0.0f, w = 0.0f;  // b's and c's weights; a has the rest
  if(d1 <= 0.0f && d2 <= 0.0f)
    v = w = 0.0f;
  else if(d3 >= 0.0f && d4 <= d3)
    v = 1.0f;
  else if(vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    v = d1 / (d1 - d3);
  else if(d6 >= 0.0f && d5 <= d6)
    w = 1.0f;
  else if(vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    w = d2 / (d2 - d6);
  else if(va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
    w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    v = 1.0f - w;
  } else {
    const float inside = 1.0f / (va + vb + vc);
    v                  = vb * inside;
    w                  = vc * inside;
  }
  const glm::vec3 off = a + ab * v + ac * w - p;
  return {glm::vec3(1.0f - v - w, v, w), glm::dot(off, off)};
}

// The triangles a search has tried, marked with its id: a thread's, for every search it runs. Ids
// only grow, so no mark an earlier search left can match.
struct Seen {
  std::vector<uint32_t> stamp;
  uint32_t              id = 0;

  uint32_t next(size_t triangles) {
    if(stamp.size() < triangles || id == std::numeric_limits<uint32_t>::max()) {
      stamp.assign(std::max(stamp.size(), triangles), 0);
      id = 0;
    }
    return ++id;
  }
};
Seen& seenOnThisThread() {
  thread_local Seen seen;
  return seen;
}
}  // namespace

Limb limbOfName(std::string_view name) {
  std::optional<bool> left;  // none: no side
  std::string_view    rest = name;
  if(name.starts_with(kLeftPrefix) || name.starts_with(kRightPrefix)) {
    left = name.starts_with(kLeftPrefix);
    rest = name.substr(kLeftPrefix.size());
  } else if(name.size() > 1 && (name[0] == 'l' || name[0] == 'r') && std::isupper(static_cast<unsigned char>(name[1]))) {
    left = name[0] == 'l';
    rest = name.substr(1);
  }
  std::string lower(rest);
  std::ranges::transform(lower, lower.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  if(!left)
    return lower.starts_with(kHeadWord) ? Limb::Head : Limb::None;
  for(const LimbWord& word : kLimbWords)
    if(lower.starts_with(word.word))
      return *left ? word.left : word.right;
  return Limb::None;
}

std::vector<Limb> limbsOf(const Skeleton& skeleton) {
  std::vector<Limb> out;
  out.reserve(skeleton.bones.size());
  for(const Bone& bone : skeleton.bones) {
    Limb limb = limbOfName(bone.id);
    if(limb == Limb::None)
      limb = limbOfName(bone.name);
    if(limb == Limb::None && bone.parent)
      limb = out[*bone.parent];
    out.push_back(limb);
  }
  return out;
}

std::vector<glm::uvec3> trianglesOf(const PolygonMesh& mesh) {
  std::vector<glm::uvec3> out;
  for(size_t p = 0; p < mesh.polygonCount(); ++p)
    for(uint32_t k = mesh.polygonStart[p] + 2; k < mesh.polygonStart[p + 1]; ++k)
      out.emplace_back(mesh.corners[mesh.polygonStart[p]], mesh.corners[k - 1], mesh.corners[k]);
  return out;
}

SurfaceIndex::SurfaceIndex(std::span<const glm::vec3> positions, std::span<const glm::uvec3> triangles, std::span<const Limb> limbs)
    : m_positions(positions)
    , m_triangles(triangles)
    , m_limbs(limbs) {
  if(triangles.empty())
    return;
  glm::vec3 lo(std::numeric_limits<float>::infinity()), hi(-std::numeric_limits<float>::infinity());
  for(const glm::uvec3& t : triangles)
    for(const uint32_t corner : {t.x, t.y, t.z}) {
      lo = glm::min(lo, positions[corner]);
      hi = glm::max(hi, positions[corner]);
    }
  const glm::vec3 extent = glm::max(hi - lo, glm::vec3(kLeastExtent));
  const double    volume = double(extent.x) * extent.y * extent.z;
  m_cell  = float(std::max(std::cbrt(volume / double(triangles.size())) * kCellScale, std::cbrt(volume / kMostCells)));
  m_min   = lo;
  m_cells = glm::max(glm::ivec3(glm::ceil(extent / m_cell)), glm::ivec3(1));

  // the triangles of each cell their boxes meet, as rows: counted, summed, filled
  const size_t            cells = size_t(m_cells.x) * m_cells.y * m_cells.z;
  std::vector<glm::ivec3> from(triangles.size()), to(triangles.size());
  m_start.assign(cells + 1, 0);
  const auto at = [&](int i, int j, int k) { return (size_t(k) * m_cells.y + j) * m_cells.x + i; };
  for(size_t t = 0; t < triangles.size(); ++t) {
    const glm::vec3 &a = positions[triangles[t].x], &b = positions[triangles[t].y], &c = positions[triangles[t].z];
    from[t] = cellOf(glm::min(a, glm::min(b, c)));
    to[t]   = cellOf(glm::max(a, glm::max(b, c)));
    for(int k = from[t].z; k <= to[t].z; ++k)
      for(int j = from[t].y; j <= to[t].y; ++j)
        for(int i = from[t].x; i <= to[t].x; ++i)
          ++m_start[at(i, j, k) + 1];
  }
  for(size_t c = 1; c < m_start.size(); ++c)
    m_start[c] += m_start[c - 1];
  std::vector<uint32_t> fill(m_start.begin(), m_start.end() - 1);
  m_filed.resize(m_start.back());
  for(size_t t = 0; t < triangles.size(); ++t)
    for(int k = from[t].z; k <= to[t].z; ++k)
      for(int j = from[t].y; j <= to[t].y; ++j)
        for(int i = from[t].x; i <= to[t].x; ++i)
          m_filed[fill[at(i, j, k)]++] = uint32_t(t);
}

glm::ivec3 SurfaceIndex::cellOf(const glm::vec3& p) const {
  return glm::clamp(glm::ivec3(glm::floor((p - m_min) / m_cell)), glm::ivec3(0), m_cells - 1);
}

bool SurfaceIndex::accepts(uint32_t triangle, Limb limb) const {
  if(limb == Limb::None || m_limbs.empty())
    return true;
  const glm::uvec3& t = m_triangles[triangle];
  return std::ranges::any_of(std::array{t.x, t.y, t.z}, [&](uint32_t corner) {
    const Limb own = corner < m_limbs.size() ? m_limbs[corner] : Limb::None;
    return own == Limb::None || own == limb;
  });
}

SurfaceIndex::Hit SurfaceIndex::closest(const glm::vec3& p, Limb limb, uint32_t hint) const {
  Hit hit;
  if(m_triangles.empty())
    return hit;
  Seen&          seen        = seenOnThisThread();
  const uint32_t id          = seen.next(m_triangles.size());
  const auto     tryTriangle = [&](uint32_t t) {
    seen.stamp[t] = id;
    if(!accepts(t, limb))
      return;
    const glm::uvec3& corners = m_triangles[t];
    const OnTriangle  on      = closestOn(p, m_positions[corners.x], m_positions[corners.y], m_positions[corners.z]);
    if(on.distance2 < hit.distance2)
      hit = {.triangle = t, .point = {.corners = corners, .weights = on.weights}, .distance2 = on.distance2};
  };
  if(hint < m_triangles.size())
    tryTriangle(hint);

  // ring after ring of cells about p's; the cells r rings out are at least r - 1 cells away from it
  const glm::ivec3 c    = cellOf(p);
  const int        most = std::max({m_cells.x, m_cells.y, m_cells.z});
  for(int r = 0; r <= most; ++r) {
    if(r > 1) {
      const float ring = float(r - 1) * m_cell;
      if(hit.distance2 <= ring * ring)
        break;
    }
    for(int k = std::max(c.z - r, 0); k <= std::min(c.z + r, m_cells.z - 1); ++k)
      for(int j = std::max(c.y - r, 0); j <= std::min(c.y + r, m_cells.y - 1); ++j) {
        // inside the ring's shell only its two ends along x are this ring's
        const bool shell = std::abs(k - c.z) == r || std::abs(j - c.y) == r;
        for(int i = c.x - r; i <= c.x + r; i += shell ? 1 : std::max(1, 2 * r)) {
          if(i < 0 || i >= m_cells.x)
            continue;
          if(r > 0) {
            // a cell further off than the closest point yet holds none closer
            const glm::vec3 lo  = m_min + glm::vec3(i, j, k) * m_cell;
            const glm::vec3 off = glm::max(glm::max(lo - p, p - (lo + m_cell)), glm::vec3(0.0f));
            const float     gap = std::max(glm::length(off) - kWallSlack, 0.0f);
            if(gap * gap > hit.distance2)
              continue;
          }
          const size_t cell = (size_t(k) * m_cells.y + j) * m_cells.x + i;
          for(uint32_t s = m_start[cell]; s < m_start[cell + 1]; ++s)
            if(const uint32_t t = m_filed[s]; seen.stamp[t] != id)
              tryTriangle(t);
        }
      }
  }
  return hit;
}

std::vector<SurfacePoint> bindToSurface(const SurfaceIndex& surface, std::span<const glm::vec3> points, std::span<const Limb> limbs) {
  std::vector<SurfacePoint> out(points.size());
  const size_t              chunks = (points.size() + kBindChunk - 1) / kBindChunk;
  core::parallelFor(chunks, core::backgroundThreads(), [&](size_t chunk) {
    uint32_t hint = SurfaceIndex::kNoTriangle;
    for(size_t i = chunk * kBindChunk; i < std::min(points.size(), (chunk + 1) * kBindChunk); ++i) {
      const Limb        limb = i < limbs.size() ? limbs[i] : Limb::None;
      SurfaceIndex::Hit hit  = surface.closest(points[i], limb, hint);
      // a limb the surface has no triangle of binds anywhere
      if(hit.triangle == SurfaceIndex::kNoTriangle && limb != Limb::None)
        hit = surface.closest(points[i], Limb::None, hint);
      if(hit.triangle != SurfaceIndex::kNoTriangle) {
        out[i] = hit.point;
        hint   = hit.triangle;
      }
    }
  });
  return out;
}

std::optional<Rigidity> readRigidity(Element geometry, size_t vertexCount) {
  const auto           rigidity = member(geometry, "rigidity");
  simdjson::dom::array groups;
  if(!rigidity)
    return std::nullopt;
  if(const auto held = member(*rigidity, "groups"); !held || held->get_array().get(groups) != simdjson::SUCCESS)
    return std::nullopt;
  // a group's list of vertices ({"count": n, "values": [...]}), those of the geometry
  const auto vertices = [&](Element group, std::string_view key) {
    std::vector<uint32_t> out;
    simdjson::dom::array  values;
    const auto            list = member(group, key);
    if(const auto held = list ? member(*list, "values") : std::nullopt; held && held->get_array().get(values) == simdjson::SUCCESS)
      for(const Element value : values)
        if(double v = -1.0; value.get_double().get(v) == simdjson::SUCCESS && v >= 0.0 && v < double(vertexCount))
          out.push_back(uint32_t(v));
    return out;
  };
  Rigidity out;
  for(const Element group : groups) {
    Rigidity::Group read{.references = vertices(group, "reference_vertices"), .members = vertices(group, "mask_vertices")};
    if(!read.references.empty() && !read.members.empty())
      out.groups.push_back(std::move(read));
  }
  if(out.groups.empty())
    return std::nullopt;
  // without a weight map its members are wholly rigid
  const auto weights = member(*rigidity, "weights");
  const auto values  = weights ? member(*weights, "values") : std::nullopt;
  out.weights.assign(vertexCount, values ? 0.0f : 1.0f);
  if(values)
    eachRow(*values, [&](std::span<const double> row) {
      if(row.size() >= 2 && row[0] >= 0.0 && row[0] < double(vertexCount))
        out.weights[size_t(row[0])] = float(row[1]);
    });
  return out;
}

void holdRigid(const Rigidity& rigidity, std::span<glm::vec3> moves) {
  for(const Rigidity::Group& group : rigidity.groups) {
    glm::vec3 average(0.0f);
    size_t    counted = 0;
    for(const uint32_t r : group.references)
      if(r < moves.size()) {
        average += moves[r];
        ++counted;
      }
    if(counted == 0)
      continue;
    average /= float(counted);
    for(const uint32_t m : group.members)
      if(m < moves.size() && m < rigidity.weights.size())
        moves[m] += (average - moves[m]) * rigidity.weights[m];
  }
}

}  // namespace fv::daz
