#include "engine/scene/skin_rain.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace fv::scene {

namespace {

using Vec3 = glm::dvec3;

constexpr double kPi = std::numbers::pi;

// The old renderer's rain_sim, each number as it set it by eye.
// The step, s: a run moves at most 4 mm a step, less than it is wide, so it passes no bead by.
constexpr double kStep = 1.0 / 30.0;
// A bead meets the skin at this angle (rain sits a little higher than sweat on skin that isn't oily).
constexpr double kContactAngle = 70.0 * kPi / 180.0;
// A bead runs once its contact radius squared times the sine of the slope passes this squared: on a
// wall, one wider than 3.2 mm. On a wet track the pinning is this share of a dry skin's. A run stops a
// little below where it starts, as a bead's advancing and receding angles differ.
constexpr double kStick = 1.6e-3, kWetStick = 0.6, kStopBelow = 0.85;
// how fast the heaviest run, m/s
constexpr double kRunSpeed = 0.12;
// the film a run leaves along its way, on dry skin and on a wet track, m
constexpr double kDryFilm = 10e-6, kWetFilm = 2e-6;
// on dry skin a run leaves a small bead every so far (m), of a contact radius between these (m)
constexpr double kResidueGap[2] = {4e-3, 12e-3}, kResidueRadius[2] = {0.25e-3, 0.5e-3};
// it wanders across its way by up to this share of it, over a noise this far across (m)
constexpr double kWander = 0.35, kWanderScale = 15e-3;
// Hanging straight down, a bead this heavy falls (m^3: a drop about 3.9 mm across); less face down, a
// heavier one, and none that faces down less than this. What falls leaves a little of itself.
constexpr double kDripVolume = 30e-9, kDripFacing = 0.3, kDripLeft = 0.6e-3;
// what of a drip's volume it leaves at most
constexpr double kDripKept = 0.2;
// After the rain: a bead's contact radius dries by this a second (a 1 mm one in about 45 s, as DripSim
// has it), the tracks in this long and the damp in this long (s)
constexpr double kEvaporate = 0.022e-3, kTrackDry = 25.0, kDampDry = 90.0;
// A track: its half width as a share of the run's contact radius, its height as it flowed as a share of
// that, the film it thins to (m) and how soon (s); a stretch no longer than this (m), so a run's wander
// shows; and no more stretches than this.
constexpr double kTrackWidth = 0.7, kTrackFresh = 0.3, kTrackFilm = 25e-6, kTrackThin = 1.5, kStretch = 6e-3;
constexpr size_t kMaxTracks = 20000;
// a track shorter than this isn't drawn (m)
constexpr double kShortestTrack = 0.2e-3;
// a bead smaller than this is gone (m); at most this many beads, and runs at once
constexpr double kGone     = 0.08e-3;
constexpr size_t kMaxBeads = 4000, kMaxRunners = 64;
// Rain slants by up to this, in gusts from any side, so the front and the back get some.
constexpr double kGust = 35.0 * kPi / 180.0;
// Drops a square metre a second at amount 1. Across, in mm: the smallest, the mean over that at amount
// 0 and 1 (an exponential, Marshall and Palmer's shape) and the largest; and the share of one that stays
// on the skin, the rest splashing off.
constexpr double kFlux = 400.0, kDropMin = 0.4, kDropMean[2] = {0.3, 1.2}, kDropMax = 4.0, kKept = 0.6;
// once the rain stops, at most this long for the runs to end (s)
constexpr double kSettle = 12.0;
// the damp all over at amount 0 and 1, reached in this long (s)
constexpr double kDamp[2] = {0.35, 1.0}, kDampTime = 8.0;
// the cells that find beads near a point (wider than two of the largest beads' radii), and those that
// say where a track went (about its width), m
constexpr double kBeadCell = 8e-3, kWetCell = 2.5e-3;
// how far ahead of a bead's edge the skin is looked at for a track, m
constexpr double kAheadOfEdge = 0.5e-3;
// how many rounds a bead that came merges with what it touches, at most
constexpr int kMergeRounds = 8;
// a walk's hops across edges in a step, at most
constexpr int kMostHops = 32;
// a drop falls from twice the body's radius out, and its ray reaches four
constexpr double kFallFrom = 2.0, kFallReach = 4.0;
// a slope under this is level: nothing runs
constexpr double kLevel = 1e-6;
// a run's speed by how far past sticking it is: from this past it, between these shares of its fastest
constexpr double kRunPastStick = 0.6, kRunSlowest = 0.15, kRunFastest = 1.0;
// a run leaves a small bead only while it has four times its volume
constexpr double kResidueRoom = 4.0;
// the random numbers' seed by the rain's (splitmix64's state), and the wander noise's place by it
constexpr uint64_t kSeedScale      = 0x5EEDull;
constexpr double   kWanderAt[3][2] = {{7.31, 97.0}, {3.17, 89.0}, {5.23, 83.0}};
// the bits each of a cell key's coordinates keeps
constexpr int     kKeyBits = 21;
constexpr int64_t kKeyMask = (int64_t(1) << kKeyBits) - 1;

// V = kCap a^3 for a cap of contact radius a at kContactAngle
const double kCap = [] {
  const double c = std::cos(kContactAngle), s = std::sin(kContactAngle);
  return kPi * (2.0 - 3.0 * c + c * c * c) / (3.0 * s * s * s);
}();

double radiusOf(double volume) {
  return std::cbrt(std::max(volume, 0.0) / kCap);
}
double volumeOf(double radius) {
  return kCap * radius * radius * radius;
}
double heightOf(double radius) {
  return radius * (1.0 - std::cos(kContactAngle)) / std::sin(kContactAngle);
}

// Value noise in [0, 1], a lattice cell a unit across (the old renderer's noise3: a hashed lattice blended
// smoothly, so it has no seams on a surface)
double lattice(int x, int y, int z) {
  uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u ^ uint32_t(z) * 0xcb1ab31fu;
  h ^= h >> 16;
  h *= 0x7feb352du;
  h ^= h >> 15;
  h *= 0x846ca68bu;
  h ^= h >> 16;
  return double(h >> 8) / double(1u << 24);
}
double noise3(double x, double y, double z) {
  const double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
  const int    ix = int(fx), iy = int(fy), iz = int(fz);
  const auto   fade = [](double t) { return t * t * (3.0 - 2.0 * t); };
  const double sx = fade(x - fx), sy = fade(y - fy), sz = fade(z - fz);
  const auto   at  = [&](int dx, int dy, int dz) { return lattice(ix + dx, iy + dy, iz + dz); };
  const auto   mix = [](double a, double b, double t) { return a + (b - a) * t; };
  return mix(mix(mix(at(0, 0, 0), at(1, 0, 0), sx), mix(at(0, 1, 0), at(1, 1, 0), sx), sy),
             mix(mix(at(0, 0, 1), at(1, 0, 1), sx), mix(at(0, 1, 1), at(1, 1, 1), sx), sy), sz);
}

// splitmix64: the same numbers on every compiler, which <random>'s distributions don't promise
struct Random {
  uint64_t s;
  double   next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z          = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z          = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return double(z >> 11) * 0x1.0p-53;
  }
  double in(const double (&range)[2]) { return range[0] + (range[1] - range[0]) * next(); }
};

using CellKey = int64_t;
CellKey cellKey(const Vec3& p, double size) {
  const auto c = [&](double v) { return CellKey(std::floor(v / size)) & kKeyMask; };
  return c(p.x) | (c(p.y) << kKeyBits) | (c(p.z) << (2 * kKeyBits));
}

// A uniform grid of a surface's triangles for the drops' rays (the old renderer's SurfaceIndex): about one
// triangle a cell, the cells a ray passes through walked in order (Amanatides and Woo)
class TriangleGrid {
public:
  // the most cells it has: a few million
  static constexpr double kMostCells = 4e6;
  // a cell is this many times the side of a cube of a triangle's share of the box
  static constexpr double kCellScale = 1.5;
  // the least extent of the box on an axis, m
  static constexpr double kLeastExtent = 1e-3;

  TriangleGrid(std::span<const Vec3> p, std::span<const uint32_t> tris)
      : m_p(p)
      , m_tris(tris)
      , m_count(tris.size() / 3) {
    if(m_count == 0)
      return;
    m_lo = Vec3(std::numeric_limits<double>::infinity());
    m_hi = -m_lo;
    for(uint32_t i : tris) {
      m_lo = glm::min(m_lo, p[i]);
      m_hi = glm::max(m_hi, p[i]);
    }
    const Vec3   extent = glm::max(m_hi - m_lo, Vec3(kLeastExtent));
    const double volume = extent.x * extent.y * extent.z;
    m_cell              = std::max(std::cbrt(volume / double(m_count)) * kCellScale, std::cbrt(volume / kMostCells));
    for(int a = 0; a < 3; ++a)
      m_n[a] = std::max(1, int(std::ceil(extent[a] / m_cell)));
    m_start.assign(size_t(m_n[0]) * m_n[1] * m_n[2] + 1, 0);
    std::vector<glm::ivec3> lo(m_count), hi(m_count);
    for(size_t t = 0; t < m_count; ++t) {
      const Vec3 &a = p[tris[t * 3]], &b = p[tris[t * 3 + 1]], &c = p[tris[t * 3 + 2]];
      lo[t] = cellOf(glm::min(a, glm::min(b, c)));
      hi[t] = cellOf(glm::max(a, glm::max(b, c)));
      for(int z = lo[t].z; z <= hi[t].z; ++z)
        for(int y = lo[t].y; y <= hi[t].y; ++y)
          for(int x = lo[t].x; x <= hi[t].x; ++x)
            ++m_start[index(x, y, z) + 1];
    }
    for(size_t i = 1; i < m_start.size(); ++i)
      m_start[i] += m_start[i - 1];
    std::vector<uint32_t> fill(m_start.begin(), m_start.end() - 1);
    m_cells.resize(m_start.back());
    for(size_t t = 0; t < m_count; ++t)
      for(int z = lo[t].z; z <= hi[t].z; ++z)
        for(int y = lo[t].y; y <= hi[t].y; ++y)
          for(int x = lo[t].x; x <= hi[t].x; ++x)
            m_cells[fill[index(x, y, z)]++] = uint32_t(t);
    m_stamp.assign(m_count, 0);
  }

  struct Hit {
    int64_t tri = -1;
    double  t   = std::numeric_limits<double>::infinity();
  };

  // The nearest triangle the ray from o along d meets ahead of o within maxT (in units of d's length)
  Hit firstHit(const Vec3& o, const Vec3& d, double maxT) {
    Hit best;
    if(m_count == 0)
      return best;
    ++m_search;
    // where the ray is inside the grid's box: slabs
    const Vec3 hiBox = m_lo + Vec3(m_n[0], m_n[1], m_n[2]) * m_cell;
    double     t0 = 0.0, t1 = std::numeric_limits<double>::infinity();
    for(int a = 0; a < 3; ++a) {
      if(std::abs(d[a]) < std::numeric_limits<double>::min()) {
        if(o[a] < m_lo[a] || o[a] > hiBox[a])
          return best;
        continue;
      }
      double ta = (m_lo[a] - o[a]) / d[a], tb = (hiBox[a] - o[a]) / d[a];
      if(ta > tb)
        std::swap(ta, tb);
      t0 = std::max(t0, ta);
      t1 = std::min(t1, tb);
    }
    if(t0 > t1)
      return best;
    glm::ivec3 c, step;
    Vec3       next, delta;
    for(int a = 0; a < 3; ++a) {
      const double at   = o[a] + d[a] * t0;
      c[a]              = std::clamp(int(std::floor((at - m_lo[a]) / m_cell)), 0, m_n[a] - 1);
      step[a]           = d[a] > 0.0 ? 1 : d[a] < 0.0 ? -1 : 0;
      delta[a]          = step[a] != 0 ? m_cell / std::abs(d[a]) : std::numeric_limits<double>::infinity();
      const double wall = m_lo[a] + (c[a] + (step[a] > 0 ? 1 : 0)) * m_cell;
      next[a]           = step[a] != 0 ? t0 + (wall - at) / d[a] : std::numeric_limits<double>::infinity();
    }
    for(;;) {
      const int    a      = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : (next[1] < next[2] ? 1 : 2);
      const double leaves = std::min(next[a], t1);
      const size_t cell   = index(c.x, c.y, c.z);
      for(uint32_t s = m_start[cell], e = m_start[cell + 1]; s < e; ++s) {
        const uint32_t t = m_cells[s];
        if(m_stamp[t] == m_search)
          continue;
        m_stamp[t]   = m_search;
        double along = 0.0;
        if(hits(o, d, t, along) && along <= maxT && along < best.t)
          best = {int64_t(t), along};
      }
      // a hit no further than where the ray leaves this cell: no later cell holds a nearer one
      if(best.t <= leaves || leaves > maxT || next[a] > t1)
        return best;
      c[a] += step[a];
      if(c[a] < 0 || c[a] >= m_n[a])
        return best;
      next[a] += delta[a];
    }
  }

private:
  // the least a triangle's determinant is, and how far ahead of the origin a hit counts
  static constexpr double kFlat  = 1e-18;
  static constexpr double kAhead = 1e-9;

  glm::ivec3 cellOf(const Vec3& v) const {
    glm::ivec3 c;
    for(int a = 0; a < 3; ++a)
      c[a] = std::clamp(int(std::floor((v[a] - m_lo[a]) / m_cell)), 0, m_n[a] - 1);
    return c;
  }
  size_t index(int x, int y, int z) const {
    return (size_t(z) * size_t(m_n[1]) + size_t(y)) * size_t(m_n[0]) + size_t(x);
  }
  // whether the ray o + t d meets triangle t ahead of o (Moller and Trumbore), and where along it
  bool hits(const Vec3& o, const Vec3& d, size_t t, double& at) const {
    const Vec3&  a  = m_p[m_tris[t * 3]];
    const Vec3   e1 = m_p[m_tris[t * 3 + 1]] - a, e2 = m_p[m_tris[t * 3 + 2]] - a;
    const Vec3   p   = glm::cross(d, e2);
    const double det = glm::dot(e1, p);
    if(std::abs(det) < kFlat)
      return false;
    const double inv = 1.0 / det;
    const Vec3   s   = o - a;
    const double u   = glm::dot(s, p) * inv;
    if(u < 0.0 || u > 1.0)
      return false;
    const Vec3   q = glm::cross(s, e1);
    const double v = glm::dot(d, q) * inv;
    if(v < 0.0 || u + v > 1.0)
      return false;
    at = glm::dot(e2, q) * inv;
    return at > kAhead;
  }

  std::span<const Vec3>     m_p;
  std::span<const uint32_t> m_tris;
  size_t                    m_count = 0;
  Vec3                      m_lo{0.0}, m_hi{0.0};
  double                    m_cell = 1.0;
  glm::ivec3                m_n{1};
  std::vector<uint32_t>     m_start, m_cells;
  std::vector<uint32_t>     m_stamp;  // the search that last looked at each triangle
  uint32_t                  m_search = 0;
};

// Beads by where they are, in cells; a point's neighbours are in the 27 cells around it, in the order
// they came (so a seeded pass runs the same each time)
class BeadCells {
public:
  void add(uint32_t id, const Vec3& p) { m_cells[cellKey(p, kBeadCell)].push_back(id); }
  void remove(uint32_t id, const Vec3& p) {
    if(auto it = m_cells.find(cellKey(p, kBeadCell)); it != m_cells.end())
      std::erase(it->second, id);
  }
  template <class Visit>
  void around(const Vec3& p, Visit&& visit) const {
    for(int dz = -1; dz <= 1; ++dz)
      for(int dy = -1; dy <= 1; ++dy)
        for(int dx = -1; dx <= 1; ++dx)
          if(auto it = m_cells.find(cellKey(p + Vec3(dx, dy, dz) * kBeadCell, kBeadCell)); it != m_cells.end())
            for(uint32_t id : it->second)
              visit(id);
  }

private:
  std::unordered_map<CellKey, std::vector<uint32_t>> m_cells;
};

struct Drop {
  uint32_t tri = 0;
  double   b1 = 0.0, b2 = 0.0;
  Vec3     at{0.0};  // where it rests, as the cells have it
  double   volume    = 0.0;
  bool     alive     = true;
  bool     running   = false;
  int      track     = -1;   // the stretch of track it draws out
  double   toResidue = 0.0;  // dry skin to go before it leaves a small bead
  int      leftBy    = -1;   // a small bead's run, which doesn't take it back
};

struct Track {
  uint32_t tri = 0;
  double   a1 = 0.0, a2 = 0.0, b1 = 0.0, b2 = 0.0;
  double   run    = 0.0;  // the contact radius of the run that made it, m
  double   made   = 0.0;  // when it last flowed, s
  double   length = 0.0;
};

class Sim {
public:
  Sim(const RainSurface& surface, const RainInput& in, const SkinRain& settings)
      : m_s(surface)
      , m_set(settings.clamped())
      , m_rng{kSeedScale * (uint64_t(m_set.seed) + 1)} {
    const size_t nv = in.posed.size();
    for(uint32_t v : m_s.tris)
      if(v >= nv)
        return;
    if(m_s.tris.size() != m_s.triangles() * 3 || m_s.uv.size() != m_s.triangles() * 6 || m_s.across.size() != m_s.tris.size())
      return;
    if(nv == 0 || m_s.triangles() == 0)
      return;
    m_p.resize(nv);
    Vec3 lo(std::numeric_limits<double>::infinity()), hi = -lo;
    for(size_t v = 0; v < nv; ++v) {
      m_p[v] = Vec3(in.posed[v]);
      lo     = glm::min(lo, m_p[v]);
      hi     = glm::max(hi, m_p[v]);
    }
    m_centre = (lo + hi) * 0.5;
    m_radius = std::max(1e-3, glm::length(hi - lo) * 0.5);
    m_fn.resize(m_s.triangles());
    m_vn.assign(nv, Vec3(0.0));
    for(size_t t = 0; t < m_s.triangles(); ++t) {
      const uint32_t* c = &m_s.tris[t * 3];
      const Vec3      n = glm::cross(m_p[c[1]] - m_p[c[0]], m_p[c[2]] - m_p[c[0]]);
      for(int k = 0; k < 3; ++k)
        m_vn[c[k]] += n;
      m_fn[t] = glm::length(n) > 0.0 ? glm::normalize(n) : Vec3(0.0);
    }
    for(Vec3& n : m_vn)
      n = glm::length(n) > 0.0 ? glm::normalize(n) : Vec3(0.0);
    m_down  = glm::length(in.down) > 0.0 ? glm::normalize(in.down) : Vec3(0.0, -1.0, 0.0);
    m_index = std::make_unique<TriangleGrid>(m_p, m_s.tris);
    // the wander's noise differs with the seed
    m_wanderAt = Vec3(std::fmod(m_set.seed * kWanderAt[0][0], kWanderAt[0][1]),
                      std::fmod(m_set.seed * kWanderAt[1][0], kWanderAt[1][1]),
                      std::fmod(m_set.seed * kWanderAt[2][0], kWanderAt[2][1]));
    m_ok       = true;
  }

  RainResult run(const std::stop_token& cancel) {
    RainResult out;
    if(!m_ok || !m_set.on)
      return out;
    const double rainTime = m_set.timeS;
    for(m_time = 0.0;; m_time += kStep) {
      if(cancel.stop_requested())
        return {};  // let go: what it made so far is of no use
      if(m_time < rainTime)
        land();
      else if((m_runners.empty() && m_waiting.empty()) || m_time > rainTime + kSettle)
        break;
      stepRuns();
    }

    // after the rain, as long as it has dried
    const double dried = m_set.driedS;
    for(const Drop& d : m_drops) {
      if(!d.alive)
        continue;
      const double a = radiusOf(d.volume) - kEvaporate * dried;
      if(a < kGone)
        continue;
      out.beads.push_back({d.tri, float(d.b1), float(d.b2), float(a), float(heightOf(a))});
    }
    const double trackLeft = std::max(0.0, 1.0 - dried / kTrackDry);
    if(trackLeft > 0.0)
      for(const Track& t : m_tracks) {
        if(t.length < kShortestTrack)
          continue;
        const double age = m_time - t.made + dried;
        const double h   = std::max(kTrackFilm, kTrackFresh * t.run * std::exp(-age / kTrackThin)) * trackLeft;
        out.tracks.push_back({t.tri, float(t.a1), float(t.a2), float(t.b1), float(t.b2), float(kTrackWidth * t.run), float(h)});
      }
    const double amount = m_set.amount;
    out.damp            = float((kDamp[0] + (kDamp[1] - kDamp[0]) * amount) * std::min(1.0, rainTime / kDampTime)
                                * std::max(0.0, 1.0 - dried / kDampDry));
    out.landed          = m_landed;
    out.runs            = m_runs;
    out.dripped         = m_dripped;
    return out;
  }

private:
  Vec3 pointOf(uint32_t tri, double b1, double b2) const {
    const uint32_t* c = &m_s.tris[size_t(tri) * 3];
    return m_p[c[0]] * (1.0 - b1 - b2) + m_p[c[1]] * b1 + m_p[c[2]] * b2;
  }
  Vec3 normalAt(uint32_t tri, double b1, double b2) const {
    const uint32_t* c = &m_s.tris[size_t(tri) * 3];
    const Vec3      n = m_vn[c[0]] * (1.0 - b1 - b2) + m_vn[c[1]] * b1 + m_vn[c[2]] * b2;
    return glm::length(n) > 1e-9 ? glm::normalize(n) : m_fn[tri];
  }
  bool wetAt(const Vec3& p) const { return m_wet.contains(cellKey(p, kWetCell)); }

  // How far past sticking a bead is where it is (above 1 it runs), and the way down the skin there
  double push(uint32_t id, const Vec3& at, const Vec3& normal, Vec3& down) const {
    const Vec3   along = m_down - normal * glm::dot(normal, m_down);
    const double slope = glm::length(along);
    if(slope < kLevel) {
      down = Vec3(0.0);
      return 0.0;
    }
    down               = along * (1.0 / slope);
    const double a     = radiusOf(m_drops[id].volume);
    const double stick = kStick * (wetAt(at + down * (a + kAheadOfEdge)) ? kWetStick : 1.0);
    return a * a * slope / (stick * stick);
  }
  // Hanging under the skin and too heavy to stay
  bool falls(uint32_t id, const Vec3& normal) const {
    const double facing = glm::dot(normal, m_down);
    return facing > kDripFacing && m_drops[id].volume * facing > kDripVolume;
  }

  // A bead where a drop landed or a run left one; it merges with what it touches
  void add(uint32_t tri, double b1, double b2, double volume, int leftBy = -1) {
    if(m_resting >= kMaxBeads || volume <= 0.0)
      return;
    const auto id = uint32_t(m_drops.size());
    Drop       d;
    d.tri    = tri;
    d.b1     = b1;
    d.b2     = b2;
    d.at     = pointOf(tri, b1, b2);
    d.volume = volume;
    d.leftBy = leftBy;
    m_drops.push_back(d);
    m_cells.add(id, d.at);
    ++m_resting;
    settle(id);
  }
  void kill(uint32_t id) {
    Drop& d = m_drops[id];
    if(!d.alive)
      return;
    if(!d.running) {
      m_cells.remove(id, d.at);
      --m_resting;
    }
    d.alive   = false;
    d.running = false;
  }
  // A bead at rest that grew or came: the beads it touches go into the biggest, which keeps its place,
  // and then it may fall or run
  void settle(uint32_t id) {
    for(int round = 0; round < kMergeRounds; ++round) {
      const Drop&  d     = m_drops[id];
      const double a     = radiusOf(d.volume);
      int64_t      other = -1;
      m_cells.around(d.at, [&](uint32_t o) {
        const Drop& e = m_drops[o];
        if(other < 0 && o != id && e.alive && !e.running && glm::distance(d.at, e.at) < a + radiusOf(e.volume))
          other = o;
      });
      if(other < 0)
        break;
      auto o = uint32_t(other);
      if(m_drops[o].volume > m_drops[id].volume)
        std::swap(id, o);
      m_drops[id].volume += m_drops[o].volume;
      m_drops[id].leftBy = -1;
      kill(o);
    }
    const Drop& d      = m_drops[id];
    const Vec3  normal = normalAt(d.tri, d.b1, d.b2);
    Vec3        down;
    if(falls(id, normal))
      drip(id);
    else if(push(id, d.at, normal, down) > 1.0) {
      if(m_runners.size() < kMaxRunners)
        start(id);
      else
        m_waiting.push_back(id);
    }
  }
  void start(uint32_t id) {
    Drop& d = m_drops[id];
    m_cells.remove(id, d.at);
    --m_resting;
    d.running   = true;
    d.track     = -1;
    d.toResidue = m_rng.in(kResidueGap);
    m_runners.push_back(id);
    ++m_runs;
  }
  // it falls off, leaving a little of itself
  void drip(uint32_t id) {
    const Drop   d    = m_drops[id];
    const double left = std::min(d.volume * kDripKept, volumeOf(kDripLeft));
    kill(id);
    ++m_dripped;
    add(d.tri, d.b1, d.b2, left);
  }

  void land() {
    m_toLand += kFlux * m_set.amount * kPi * m_radius * m_radius * kStep;
    for(; m_toLand >= 1.0; m_toLand -= 1.0) {
      // a gust tilts it towards a side
      const double tilt = kGust * m_rng.next(), turn = 2.0 * kPi * m_rng.next();
      Vec3         side1, side2;
      across(m_down, side1, side2);
      const Vec3 dir = glm::normalize(m_down + (side1 * std::cos(turn) + side2 * std::sin(turn)) * std::tan(tilt));
      // from a point on the disc across it around the body, behind the body
      across(dir, side1, side2);
      const double r = m_radius * std::sqrt(m_rng.next()), at = 2.0 * kPi * m_rng.next();
      const Vec3   o = m_centre + (side1 * std::cos(at) + side2 * std::sin(at)) * r - dir * (kFallFrom * m_radius);
      // the drop's size, drawn whether it lands or not, so the sizes don't hang on what the rays meet
      const double            mean = kDropMean[0] + (kDropMean[1] - kDropMean[0]) * m_set.amount;
      const double            D    = std::min(kDropMax, kDropMin - mean * std::log(1.0 - m_rng.next())) * 1e-3;
      const TriangleGrid::Hit hit  = m_index->firstHit(o, dir, kFallReach * m_radius);
      if(hit.tri < 0)
        continue;
      ++m_landed;
      double b1, b2;
      baryOf(uint32_t(hit.tri), o + dir * hit.t, b1, b2);
      add(uint32_t(hit.tri), b1, b2, kPi / 6.0 * D * D * D * kKept);
    }
  }
  static void across(const Vec3& n, Vec3& a, Vec3& b) {
    a = glm::normalize(std::abs(n.x) < 0.9 ? glm::cross(n, Vec3(1.0, 0.0, 0.0)) : glm::cross(n, Vec3(0.0, 1.0, 0.0)));
    b = glm::cross(n, a);
  }
  void baryOf(uint32_t tri, const Vec3& p, double& b1, double& b2) const {
    const uint32_t* c  = &m_s.tris[size_t(tri) * 3];
    const Vec3      e1 = m_p[c[1]] - m_p[c[0]], e2 = m_p[c[2]] - m_p[c[0]], q = p - m_p[c[0]];
    const double    d00 = glm::dot(e1, e1), d01 = glm::dot(e1, e2), d11 = glm::dot(e2, e2), d20 = glm::dot(q, e1),
                    d21 = glm::dot(q, e2);
    const double    det = d00 * d11 - d01 * d01;
    b1                  = det > 0.0 ? (d11 * d20 - d01 * d21) / det : 1.0 / 3.0;
    b2                  = det > 0.0 ? (d00 * d21 - d01 * d20) / det : 1.0 / 3.0;
    b1                  = std::clamp(b1, 0.0, 1.0);
    b2                  = std::clamp(b2, 0.0, 1.0 - b1);
  }

  void stepRuns() {
    std::vector<uint32_t> moving;
    moving.swap(m_runners);
    for(uint32_t id : moving)
      if(m_drops[id].alive && m_drops[id].running) {
        step(id);
        if(m_drops[id].alive && m_drops[id].running)
          m_runners.push_back(id);
      }
    // two runs that meet go on as one, the bigger
    for(size_t i = 0; i < m_runners.size(); ++i)
      for(size_t j = i + 1; j < m_runners.size(); ++j) {
        Drop &a = m_drops[m_runners[i]], &b = m_drops[m_runners[j]];
        if(!a.alive || !b.alive)
          continue;
        if(glm::distance(pointOf(a.tri, a.b1, a.b2), pointOf(b.tri, b.b1, b.b2)) < radiusOf(a.volume) + radiusOf(b.volume)) {
          Drop& big   = a.volume >= b.volume ? a : b;
          Drop& small = &big == &a ? b : a;
          big.volume += small.volume;
          small.alive   = false;
          small.running = false;
        }
      }
    std::erase_if(m_runners, [&](uint32_t id) { return !m_drops[id].alive; });
    // beads that were too many to run start as others stop
    while(m_runners.size() < kMaxRunners && !m_waiting.empty()) {
      const uint32_t id = m_waiting.front();
      m_waiting.erase(m_waiting.begin());
      const Drop& d = m_drops[id];
      Vec3        down;
      if(d.alive && !d.running && push(id, d.at, normalAt(d.tri, d.b1, d.b2), down) > 1.0)
        start(id);
    }
  }

  void step(uint32_t id) {
    const Drop&  d      = m_drops[id];
    const Vec3   at     = pointOf(d.tri, d.b1, d.b2);
    const Vec3   normal = normalAt(d.tri, d.b1, d.b2);
    Vec3         down;
    const double pushed = push(id, at, normal, down);
    if(falls(id, normal)) {
      drip(id);
      return;
    }
    if(pushed < kStopBelow) {
      stop(id);
      return;
    }
    const double a   = radiusOf(d.volume);
    const bool   wet = wetAt(at + down * (a + kAheadOfEdge));
    // it wanders across its way by a noise over the body
    const Vec3     q       = at * (1.0 / kWanderScale) + m_wanderAt;
    const double   wander  = (noise3(q.x, q.y, q.z) * 2.0 - 1.0) * kWander;
    const Vec3     dir     = glm::normalize(down + glm::cross(normal, down) * wander);
    const double   dist    = kRunSpeed * std::clamp(pushed - kRunPastStick, kRunSlowest, kRunFastest) * kStep;
    const uint32_t fromTri = d.tri;
    const double   from1 = d.b1, from2 = d.b2;
    uint32_t       tri = d.tri;
    double         b1 = d.b1, b2 = d.b2;
    const bool     onSkin = walk(tri, b1, b2, dir, dist, [&](uint32_t t, double a1, double a2, double c1, double c2) {
      draw(id, t, a1, a2, c1, c2, a);
    });
    {
      Drop& w = m_drops[id];
      w.tri   = tri;
      w.b1    = b1;
      w.b2    = b2;
      w.volume -= dist * 2.0 * a * (wet ? kWetFilm : kDryFilm);
    }
    // on dry skin it leaves a small bead now and then, where it was
    if(!wet) {
      m_drops[id].toResidue -= dist;
      const double r = m_rng.in(kResidueRadius);
      if(m_drops[id].toResidue <= 0.0 && m_drops[id].volume > kResidueRoom * volumeOf(r)) {
        m_drops[id].volume -= volumeOf(r);
        m_drops[id].toResidue = m_rng.in(kResidueGap);
        add(fromTri, from1, from2, volumeOf(r), int(id));
      }
    }
    // it swallows the beads it meets
    const Vec3            now   = pointOf(tri, b1, b2);
    const double          reach = radiusOf(m_drops[id].volume) + 0.5 * dist;
    std::vector<uint32_t> met;
    m_cells.around(now, [&](uint32_t o) {
      const Drop& e = m_drops[o];
      if(e.alive && !e.running && e.leftBy != int(id) && glm::distance(now, e.at) < reach + radiusOf(e.volume))
        met.push_back(o);
    });
    for(uint32_t o : met) {
      m_drops[id].volume += m_drops[o].volume;
      kill(o);
    }
    if(m_drops[id].volume < volumeOf(kGone))
      kill(id);
    else if(!onSkin)
      stop(id);
  }
  void stop(uint32_t id) {
    Drop& d   = m_drops[id];
    d.running = false;
    d.track   = -1;
    d.at      = pointOf(d.tri, d.b1, d.b2);
    m_cells.add(id, d.at);
    ++m_resting;
    // what it stops on goes into it; it doesn't start again on that alone
    for(int round = 0; round < kMergeRounds; ++round) {
      const Drop&  s     = m_drops[id];
      const double a     = radiusOf(s.volume);
      int64_t      other = -1;
      m_cells.around(s.at, [&](uint32_t o) {
        const Drop& e = m_drops[o];
        if(other < 0 && o != id && e.alive && !e.running && glm::distance(s.at, e.at) < a + radiusOf(e.volume))
          other = o;
      });
      if(other < 0)
        break;
      m_drops[id].volume += m_drops[size_t(other)].volume;
      kill(uint32_t(other));
    }
  }

  // The stretch of track a run draws out in a triangle: the one it is on goes on while it stays in the
  // triangle and short; else a new one
  void draw(uint32_t id, uint32_t tri, double a1, double a2, double b1, double b2, double runRadius) {
    // a stretch goes on from where the last ended: within this of it
    constexpr double kSamePlace = 1e-9;
    Drop&            d          = m_drops[id];
    if(d.track >= 0) {
      Track& t = m_tracks[size_t(d.track)];
      if(t.tri == tri && t.length < kStretch && std::abs(t.b1 - a1) + std::abs(t.b2 - a2) < kSamePlace) {
        t.b1     = b1;
        t.b2     = b2;
        t.run    = std::max(t.run, runRadius);
        t.made   = m_time;
        t.length = glm::distance(pointOf(tri, t.a1, t.a2), pointOf(tri, b1, b2));
        markWet(tri, a1, a2, b1, b2);
        return;
      }
    }
    if(m_tracks.size() >= kMaxTracks) {
      d.track = -1;
      return;
    }
    d.track = int(m_tracks.size());
    m_tracks.push_back({tri, a1, a2, b1, b2, runRadius, m_time, glm::distance(pointOf(tri, a1, a2), pointOf(tri, b1, b2))});
    markWet(tri, a1, a2, b1, b2);
  }
  void markWet(uint32_t tri, double a1, double a2, double b1, double b2) {
    const Vec3 a = pointOf(tri, a1, a2), b = pointOf(tri, b1, b2);
    const int  n = std::max(1, int(std::ceil(glm::distance(a, b) / (0.5 * kWetCell))));
    for(int k = 0; k <= n; ++k)
      m_wet.insert(cellKey(a + (b - a) * (double(k) / n), kWetCell));
  }

  // Moves a point on the skin `dist` metres along `dir` (each triangle takes it into its own plane), across
  // edges into the triangles beyond, telling `stretch` each piece inside one triangle. Where the skin on
  // both sides of an edge falls towards it (a crease: the spine, under the breasts), it goes on along the
  // edge. False when it reached an edge with nothing across, where it stays.
  template <class Stretch>
  bool walk(uint32_t& tri, double& b1, double& b2, Vec3 dir, double dist, Stretch&& stretch) const {
    // what is none: a triangle's area in its Gram determinant, a way along it, a step
    constexpr double kNoArea = 1e-30, kNoWay = 1e-12, kNoStep = 1e-9, kOnEdge = 1e-6;
    int              entered = -1;  // the edge it came in by
    for(int hop = 0; hop < kMostHops && dist > kNoStep; ++hop) {
      const uint32_t* c  = &m_s.tris[size_t(tri) * 3];
      const Vec3      e1 = m_p[c[1]] - m_p[c[0]], e2 = m_p[c[2]] - m_p[c[0]];
      const Vec3&     n = m_fn[tri];
      const double    a = glm::dot(e1, e1), b = glm::dot(e1, e2), cc = glm::dot(e2, e2), det = a * cc - b * b;
      if(det <= kNoArea)
        return true;
      Vec3 d = dir - n * glm::dot(n, dir);
      if(glm::length(d) < kNoWay)
        return true;
      d        = d * (dist / glm::length(d));
      double x = 0.0, y = 0.0, f = 1.0;
      int    out = -1;
      for(int attempt = 0; attempt < 2; ++attempt) {
        const double r1 = glm::dot(e1, d), r2 = glm::dot(e2, d);
        x                    = (cc * r1 - b * r2) / det;
        y                    = (a * r2 - b * r1) / det;
        const double bary[3] = {1.0 - b1 - b2, b1, b2}, delta[3] = {-(x + y), x, y};
        f   = 1.0;
        out = -1;
        for(int k = 0; k < 3; ++k)
          if(delta[k] < 0.0) {
            const double fk = std::max(0.0, bary[k]) / -delta[k];
            if(fk < f) {
              f   = fk;
              out = k;
            }
          }
        // straight back out by the edge it came in by: along the edge instead
        if(out < 0 || (out + 1) % 3 != entered || f > kOnEdge || attempt == 1)
          break;
        const Vec3 edge = m_p[c[(entered + 1) % 3]] - m_p[c[entered]];
        d               = edge * (glm::dot(d, edge) / glm::dot(edge, edge));
        dist            = glm::length(d);
        if(dist < kNoStep)
          return true;
      }
      double n1 = b1 + x * f, n2 = b2 + y * f;
      if(out < 0) {
        stretch(tri, b1, b2, n1, n2);
        b1 = n1;
        b2 = n2;
        return true;
      }
      // on the edge across from corner `out`
      if(out == 1)
        n1 = 0.0;
      else if(out == 2)
        n2 = 0.0;
      else if(n1 + n2 > 0.0) {
        const double s = n1 + n2;
        n1 /= s;
        n2 /= s;
      }
      n1 = std::clamp(n1, 0.0, 1.0);
      n2 = std::clamp(n2, 0.0, 1.0 - n1);
      stretch(tri, b1, b2, n1, n2);
      dist *= 1.0 - f;
      dir = d;
      // edge k runs from corner k to k + 1: the one across from corner `out`
      const int     edge = (out + 1) % 3;
      const int32_t next = m_s.across[size_t(tri) * 3 + size_t(edge)];
      if(next < 0) {
        b1 = n1;
        b2 = n2;
        return false;
      }
      const double    w[3] = {1.0 - n1 - n2, n1, n2};
      const uint32_t  va = c[edge], vb = c[(edge + 1) % 3];
      const uint32_t* u     = &m_s.tris[size_t(next / 3) * 3];
      double          nb[3] = {0.0, 0.0, 0.0};
      for(int k = 0; k < 3; ++k)
        nb[k] = u[k] == va ? w[edge] : u[k] == vb ? w[(edge + 1) % 3] : 0.0;
      tri     = uint32_t(next / 3);
      b1      = nb[1];
      b2      = nb[2];
      entered = next % 3;
    }
    return true;
  }

  const RainSurface&            m_s;
  SkinRain                      m_set;
  Random                        m_rng;
  bool                          m_ok = false;
  std::vector<Vec3>             m_p, m_vn, m_fn;  // posed (m), smooth normals per vertex, normals per triangle
  std::unique_ptr<TriangleGrid> m_index;
  Vec3                          m_centre{0.0}, m_down{0.0, -1.0, 0.0}, m_wanderAt{0.0};
  double                        m_radius = 1.0;

  double                      m_time   = 0.0;
  double                      m_toLand = 0.0;
  std::vector<Drop>           m_drops;
  std::vector<Track>          m_tracks;
  BeadCells                   m_cells;  // the beads at rest
  size_t                      m_resting = 0;
  std::vector<uint32_t>       m_runners;  // the beads running, in the order they started
  std::vector<uint32_t>       m_waiting;  // heavy enough to run once there is room
  std::unordered_set<CellKey> m_wet;      // where tracks went
  int                         m_landed = 0, m_runs = 0, m_dripped = 0;
};

// The least a texture offset of length 1 can be on the skin, m: toTangent's smaller singular value
double leastStretch(const std::array<float, 4>& m) {
  const double a = m[0], b = m[1], c = m[2], d = m[3];
  const double f = a * a + b * b + c * c + d * d, det = std::abs(a * d - b * c);
  return std::sqrt(std::max(0.0, (f - std::sqrt(std::max(0.0, f * f - 4.0 * det * det))) / 2.0));
}

float median(std::vector<float>& v) {
  std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
  return v[v.size() / 2];
}

}  // namespace

RainSurface rainSurface(std::vector<uint32_t> tris, std::vector<float> uv, std::vector<int32_t> group) {
  RainSurface  s{.tris = std::move(tris), .uv = std::move(uv), .group = std::move(group)};
  const size_t n = s.triangles();
  s.across.assign(n * 3, -1);
  if(s.tris.size() != n * 3)
    return s;
  // an edge's first triangle, kShared once it has two
  constexpr int32_t                     kShared = -2;
  std::unordered_map<uint64_t, int32_t> first;
  first.reserve(n * 2);
  for(size_t t = 0; t < n; ++t)
    for(size_t k = 0; k < 3; ++k) {
      const uint32_t a = s.tris[t * 3 + k], b = s.tris[t * 3 + (k + 1) % 3];
      if(a == b)
        continue;
      const uint64_t key  = (uint64_t(std::min(a, b)) << 32) | std::max(a, b);
      const auto     here = int32_t(t * 3 + k);
      auto [it, fresh]    = first.try_emplace(key, here);
      if(fresh)
        continue;
      if(it->second >= 0) {
        s.across[size_t(here)]       = it->second;
        s.across[size_t(it->second)] = here;
      }
      it->second = kShared;
    }
  return s;
}

RainResult simulateRain(const RainSurface& surface, const RainInput& in, const SkinRain& settings, std::stop_token stop) {
  return Sim(surface, in, settings).run(stop);
}

bool uvToTangent(const std::array<glm::dvec3, 3>& p, const std::array<std::array<float, 2>, 3>& uv, std::array<float, 4>& out) {
  // a triangle of no area in its texture coordinates, or in space
  constexpr double kNoUvArea = 1e-14, kNoArea = 1e-18, kNoTangent = 1e-12;
  const Vec3       e1 = p[1] - p[0], e2 = p[2] - p[0];
  const double du1 = uv[1][0] - uv[0][0], dv1 = uv[1][1] - uv[0][1], du2 = uv[2][0] - uv[0][0], dv2 = uv[2][1] - uv[0][1];
  const double det = du1 * dv2 - du2 * dv1;
  const Vec3   n   = glm::cross(e1, e2);
  if(std::abs(det) < kNoUvArea || glm::length(n) < kNoArea)
    return false;
  const Vec3 pu = (e1 * dv2 - e2 * dv1) * (1.0 / det);  // dP/du
  const Vec3 pv = (e2 * du1 - e1 * du2) * (1.0 / det);  // dP/dv
  const Vec3 nn = glm::normalize(n);
  const Vec3 t0 = pu - nn * glm::dot(nn, pu);
  if(glm::length(t0) < kNoTangent)
    return false;
  const Vec3 t = glm::normalize(t0);
  // the bitangent on dP/dv's side, as the path tracer's own tangent frame has it (path_trace.slang)
  const double hand = glm::dot(glm::cross(pu, pv), nn) > 0.0 ? 1.0 : -1.0;
  const Vec3   b    = glm::cross(nn, t) * hand;
  out               = {float(glm::dot(pu, t)), float(glm::dot(pv, t)), float(glm::dot(pu, b)), float(glm::dot(pv, b))};
  return true;
}

std::map<int32_t, WaterLayer> waterLayers(const RainSurface& surface, const RainInput& in, const RainResult& result) {
  std::map<int32_t, WaterLayer> out;
  const size_t                  nv = in.posed.size();
  for(uint32_t v : surface.tris)
    if(v >= nv)
      return out;
  // every group the skin has is damp, beads or none
  for(int32_t g : surface.group)
    if(g >= 0 && !out.contains(g))
      out[g].damp = result.damp;
  std::unordered_map<uint32_t, std::optional<std::array<float, 4>>> frames;
  const auto frameOf = [&](uint32_t tri) -> const std::optional<std::array<float, 4>>& {
    auto [it, fresh] = frames.try_emplace(tri);
    if(fresh) {
      const uint32_t*                     c = &surface.tris[size_t(tri) * 3];
      std::array<std::array<float, 2>, 3> uv;
      for(size_t k = 0; k < 3; ++k)
        uv[k] = {surface.uv[size_t(tri) * 6 + k * 2], surface.uv[size_t(tri) * 6 + k * 2 + 1]};
      std::array<float, 4> m;
      if(uvToTangent({Vec3(in.posed[c[0]]), Vec3(in.posed[c[1]]), Vec3(in.posed[c[2]])}, uv, m))
        it->second = m;
    }
    return it->second;
  };
  const auto uvAt = [&](uint32_t tri, float b1, float b2) {
    const float* t  = &surface.uv[size_t(tri) * 6];
    const float  b0 = 1.0f - b1 - b2;
    return std::array<float, 2>{t[0] * b0 + t[2] * b1 + t[4] * b2, t[1] * b0 + t[3] * b1 + t[5] * b2};
  };
  const auto put = [&](uint32_t tri, std::array<float, 2> a, std::array<float, 2> b, float radius, float height) {
    if(tri >= surface.triangles() || surface.group[tri] < 0 || radius <= 0.0f || height <= 0.0f)
      return;
    const auto& m = frameOf(tri);
    if(!m)
      return;
    out[surface.group[tri]].items.push_back({.a = a, .b = b, .toTangent = *m, .radius = radius, .height = height});
  };
  for(const RainBead& bead : result.beads) {
    const auto at = uvAt(bead.tri, bead.b1, bead.b2);
    put(bead.tri, at, at, bead.radius, bead.height);
  }
  for(const RainTrack& t : result.tracks)
    put(t.tri, uvAt(t.tri, t.a1, t.a2), uvAt(t.tri, t.b1, t.b2), t.radius, t.height);
  return out;
}

WaterTables packWater(uint32_t materials, std::span<const std::pair<uint32_t, const WaterLayer*>> layers) {
  // the least stretch, radius and height a dome is drawn with, and the least extent of a grid in uv
  constexpr double kLeastStretch = 1e-6;
  constexpr float  kLeastExtent  = 1e-6f;
  WaterTables      out;
  out.grids.assign(materials, WaterTables::Grid{});
  for(const auto& [material, layer] : layers) {
    if(material >= materials || !layer)
      continue;
    WaterTables::Grid& grid = out.grids[material];
    grid.damp               = std::clamp(layer->damp, 0.0f, 1.0f);

    // each dome's box in uv, out to its halo
    struct Box {
      glm::vec2 lo, hi;
    };
    std::vector<Box>      boxes;
    std::vector<uint32_t> kept;
    std::vector<float>    perU, perV;  // metres a uv unit along u and v
    glm::vec2             lo(std::numeric_limits<float>::infinity()), hi = -lo;
    for(uint32_t i = 0; i < layer->items.size(); ++i) {
      const WaterItem& item  = layer->items[i];
      const double     least = leastStretch(item.toTangent);
      if(!(least > kLeastStretch) || !(item.radius > 0.0f) || !(item.height > 0.0f))
        continue;
      const auto      reach = float(kWaterHalo * item.radius / least);
      const glm::vec2 a(item.a[0], item.a[1]), b(item.b[0], item.b[1]);
      const Box       box{glm::min(a, b) - reach, glm::max(a, b) + reach};
      if(!std::isfinite(box.lo.x) || !std::isfinite(box.lo.y) || !std::isfinite(box.hi.x) || !std::isfinite(box.hi.y))
        continue;
      lo = glm::min(lo, box.lo);
      hi = glm::max(hi, box.hi);
      boxes.push_back(box);
      kept.push_back(i);
      const auto& m = item.toTangent;
      perU.push_back(std::sqrt(m[0] * m[0] + m[2] * m[2]));
      perV.push_back(std::sqrt(m[1] * m[1] + m[3] * m[3]));
    }
    if(kept.empty())
      continue;

    // cells about kWaterCell across on the skin, as the domes' coordinates mostly stretch
    const glm::vec2 extent = glm::max(hi - lo, glm::vec2(kLeastExtent));
    const glm::vec2 scale(median(perU) / kWaterCell, median(perV) / kWaterCell);
    const uint32_t  w = std::clamp(uint32_t(std::ceil(extent.x * scale.x)), 1u, kWaterCellsMost);
    const uint32_t  h = std::clamp(uint32_t(std::ceil(extent.y * scale.y)), 1u, kWaterCellsMost);
    grid.uvMin        = lo;
    grid.cellsPerUv   = glm::vec2(float(w), float(h)) / extent;
    grid.width        = w;
    grid.height       = h;
    grid.firstCell    = uint32_t(out.cells.size());

    const auto firstItem = uint32_t(out.items.size());
    for(uint32_t k : kept)
      out.items.push_back(layer->items[k]);
    // the cells each dome reaches into: counted, then filled in their runs
    const auto span = [&](const Box& b, glm::uvec2& from, glm::uvec2& to) {
      const auto at = [](float v, float low, float per, uint32_t n) {
        return uint32_t(std::clamp(int64_t(std::floor((v - low) * per)), int64_t(0), int64_t(n) - 1));
      };
      from = {at(b.lo.x, lo.x, grid.cellsPerUv.x, w), at(b.lo.y, lo.y, grid.cellsPerUv.y, h)};
      to   = {at(b.hi.x, lo.x, grid.cellsPerUv.x, w), at(b.hi.y, lo.y, grid.cellsPerUv.y, h)};
    };
    std::vector<uint32_t> count(size_t(w) * h, 0);
    for(const Box& b : boxes) {
      glm::uvec2 from, to;
      span(b, from, to);
      for(uint32_t y = from.y; y <= to.y; ++y)
        for(uint32_t x = from.x; x <= to.x; ++x)
          ++count[size_t(y) * w + x];
    }
    auto at = uint32_t(out.refs.size());
    out.cells.resize(size_t(grid.firstCell) + count.size());
    for(size_t c = 0; c < count.size(); ++c) {
      out.cells[grid.firstCell + c] = {at, count[c]};
      at += count[c];
    }
    out.refs.resize(at);
    std::ranges::fill(count, 0u);
    for(uint32_t j = 0; j < boxes.size(); ++j) {
      glm::uvec2 from, to;
      span(boxes[j], from, to);
      for(uint32_t y = from.y; y <= to.y; ++y)
        for(uint32_t x = from.x; x <= to.x; ++x) {
          const size_t c                                         = size_t(y) * w + x;
          out.refs[out.cells[grid.firstCell + c].x + count[c]++] = firstItem + j;
        }
    }
  }
  return out;
}

}  // namespace fv::scene
