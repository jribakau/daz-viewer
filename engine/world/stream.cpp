#include "engine/world/stream.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::world {

namespace {

Quad parentOf(const Quad& q) {
  return {q.face, uint8_t(q.level - 1), q.x / 2, q.y / 2};
}

bool isUnder(const Quad& q, const Quad& over) {
  if(q.face != over.face || q.level <= over.level)
    return false;
  const int down = q.level - over.level;
  return (q.x >> down) == over.x && (q.y >> down) == over.y;
}

bool has(const std::vector<Quad>& sorted, const Quad& q) {
  return std::binary_search(sorted.begin(), sorted.end(), q);
}

/// A mesh as the renderer draws it: its positions, normals and colours, and its triangles
Chunk::Mesh meshOf(ChunkMesh&& m) {
  Chunk::Mesh out;
  out.centre = m.centre;
  if(m.indices.empty())
    return out;
  scene::Vertices v;
  v.positions = std::move(m.positions);
  v.normals   = std::move(m.normals);
  v.colors.reserve(m.colors.size());
  for(const glm::vec4& c : m.colors)
    v.colors.push_back(scene::packColor(c));
  out.vertices = std::make_shared<const scene::Vertices>(std::move(v));
  out.indices  = scene::SharedVector<uint32_t>(std::move(m.indices));
  return out;
}

uint64_t bytesOf(const Chunk::Mesh& m) {
  if(!m.vertices)
    return 0;
  const scene::Vertices& v = *m.vertices;
  return v.positions.size() * sizeof(glm::vec3) + v.normals.size() * sizeof(glm::vec3)
         + v.colors.size() * sizeof(uint32_t) + m.indices.size() * sizeof(uint32_t);
}

}  // namespace

uint64_t Chunk::bytes() const {
  return bytesOf(ground) + bytesOf(water) + (extra ? extra->bytes() : 0);
}

Chunk makeChunk(const World& world, const Quad& quad, const ChunkPlan& plan) {
  Chunk     c;
  ChunkMesh ground = groundMesh(world, quad, plan.lift ? plan.lift(world, quad) : LiftOf{});
  c.quad           = quad;
  c.lowest         = ground.lowest;
  c.highest        = ground.highest;
  if(plan.extra)
    c.extra = plan.extra(world, quad, ground);
  // a river's or a lake's water, cut at the ground's own points; the sea is no mesh (the path tracer's
  // sphere at its level)
  if(ground.inland)
    c.water = meshOf(waterMesh(world, quad));
  c.ground = meshOf(std::move(ground));
  return c;
}

Stream::Stream(std::shared_ptr<const World> world)
    : m_world(std::move(world)) {}

bool Stream::follow(const glm::dvec3& eye, double seconds) {
  // how it goes: its step since the last, smoothed; a jump is no speed
  if(m_eyeKnown) {
    const double dt   = seconds - m_eyeWasAt;
    const double step = glm::distance(eye, m_eyeWas);
    if(dt > kEyePauseLeast || step > std::max(kEyeJumpLeast, kEyeJump * m_eyeHeight))
      m_velocity = glm::dvec3(0.0);
    else if(dt > 1e-4)
      m_velocity += ((eye - m_eyeWas) / dt - m_velocity) * (1.0 - std::exp(-dt / kEyeSpeedOver));
    // standing, and all but stopped: stopped
    if(step == 0.0 && glm::length(m_velocity) < kEyeStill)
      m_velocity = glm::dvec3(0.0);
  }
  m_eyeWas   = eye;
  m_eyeWasAt = seconds;
  m_eyeKnown = true;
  // selected again once it, or where it will be, has gone a share of its height over the ground: a
  // quad's reach is kSplit of its widths, and the nearest is no nearer than that height
  const glm::dvec3 ahead = eye + m_velocity * kLead;
  const double gone = std::max({kReselectLeast, kReselectShare * m_eyeHeight, glm::length(m_velocity) * kReselectSeconds});
  if(m_selected && glm::distance(eye, m_selectedFor) <= gone && glm::distance(ahead, m_selectedAhead) <= gone)
    return false;
  m_selection     = select(*m_world, eye, m_selected ? &m_selection : nullptr, m_velocity);
  m_selectedFor   = eye;
  m_selectedAhead = ahead;
  m_eyeHeight     = std::abs(heightOver(*m_world, eye));
  m_selected      = true;
  if(!m_shown.empty())
    resolve();  // what has arrived may no longer be wanted
  return true;
}

std::vector<Quad> Stream::wanted() {
  std::vector<Quad> ask;
  if(!m_selected)
    return ask;
  const auto asked = [&](const Quad& q) {
    return m_arrived.contains(q) || std::ranges::find(m_making, q) != m_making.end();
  };
  if(m_shown.empty()) {
    for(const Quad& q : m_selection.leaves)
      if(!asked(q))
        ask.push_back(q);
  } else {
    // by family: what takes the place of one shown quad (its four children) or of several (the quad over
    // them), the family of the quad nearest the eye or where it will be first
    const glm::dvec3 ahead = m_selectedFor + m_velocity * kLead;
    const auto       away  = [&](const Quad& q) {
      const double     span = 2.0 / double(uint64_t(1) << q.level);
      const glm::dvec3 at =
          toScene(*m_world, direction(q.face, (double(q.x) + 0.5) * span - 1.0, (double(q.y) + 0.5) * span - 1.0), 0.0);
      return std::min(glm::distance(m_selectedFor, at), glm::distance(ahead, at));
    };
    std::map<Quad, std::vector<Quad>> families;  // by the quad that splits, or the one over
    for(const auto& [q, chunk] : m_shown) {
      if(has(m_selection.split, q)) {
        for(const Quad& child : children(q))
          if(!asked(child))
            families[q].push_back(child);
      } else if(!has(m_selection.leaves, q)) {
        Quad over = q;
        while(over.level > 0 && !has(m_selection.leaves, over))
          over = parentOf(over);
        if(has(m_selection.leaves, over) && !asked(over) && !families.contains(over))
          families[over].push_back(over);
      }
    }
    std::vector<std::pair<double, Quad>> byDistance;
    for(const auto& [of, quads] : families)
      if(!quads.empty())
        byDistance.emplace_back(away(of), of);
    std::ranges::sort(byDistance);
    for(const auto& [distance, of] : byDistance) {
      if(ask.size() >= kBatch)
        break;
      ask.insert(ask.end(), families[of].begin(), families[of].end());
    }
  }
  m_making.insert(m_making.end(), ask.begin(), ask.end());
  return ask;
}

bool Stream::land(std::vector<Chunk> made) {
  // one still waited for: of the first cut; a child of a shown quad the selection has split; one the
  // selection has whole over shown quads. (The eye has gone on since it was asked for: the rest is dropped.)
  const auto waited = [&](const Quad& q) {
    if(m_shown.empty())
      return has(m_selection.leaves, q);
    if(q.level > 0 && m_shown.contains(parentOf(q)) && has(m_selection.split, parentOf(q)))
      return true;
    return has(m_selection.leaves, q) && std::ranges::any_of(m_shown, [&](const auto& s) { return isUnder(s.first, q); });
  };
  for(Chunk& chunk : made) {
    std::erase(m_making, chunk.quad);
    if(m_arrived.contains(chunk.quad) || m_shown.contains(chunk.quad) || !waited(chunk.quad))
      continue;
    const Quad q = chunk.quad;
    m_arrived.emplace(q, std::move(chunk));
  }
  return resolve();
}

bool Stream::resolve() {
  bool       changed = false;
  const auto show    = [&](const Quad& q) {
    m_shown[q] = std::move(m_arrived.at(q));
    m_arrived.erase(q);
    changed = true;
  };
  if(m_shown.empty()) {
    // the first cut, whole
    for(const Quad& q : m_selection.leaves)
      if(!m_arrived.contains(q))
        return false;  // (another selection since it was asked for: the rest is on its way)
    for(const Quad& q : m_selection.leaves)
      show(q);
    m_arrived.clear();
    return changed;
  }
  // a shown quad the selection has split gives way to its four children, once all have arrived
  std::vector<Quad> shownQuads;
  for(const auto& [q, chunk] : m_shown)
    shownQuads.push_back(q);
  for(const Quad& q : shownQuads) {
    if(!has(m_selection.split, q))
      continue;
    const auto kids = children(q);
    if(!std::ranges::all_of(kids, [&](const Quad& k) { return m_arrived.contains(k); }))
      continue;
    for(const Quad& k : kids)
      show(k);
    m_shown.erase(q);
  }
  // shown quads under one the selection has whole give way to it
  std::vector<Quad> arrivedQuads;
  for(const auto& [q, chunk] : m_arrived)
    arrivedQuads.push_back(q);
  for(const Quad& over : arrivedQuads) {
    if(!has(m_selection.leaves, over))
      continue;
    std::vector<Quad> under;
    for(const auto& [q, chunk] : m_shown)
      if(isUnder(q, over))
        under.push_back(q);
    if(under.empty())
      continue;
    for(const Quad& q : under)
      m_shown.erase(q);
    show(over);
  }
  // what has arrived and is no longer waited for: a child of a quad no longer shown or no longer split, a
  // whole quad the selection no longer has
  for(auto it = m_arrived.begin(); it != m_arrived.end();) {
    const Quad& q     = it->first;
    const bool  child = q.level > 0 && m_shown.contains(parentOf(q)) && has(m_selection.split, parentOf(q));
    const bool  whole =
        has(m_selection.leaves, q) && std::ranges::any_of(m_shown, [&](const auto& s) { return isUnder(s.first, q); });
    it = child || whole ? std::next(it) : m_arrived.erase(it);
  }
  return changed;
}

size_t Stream::waiting() const {
  return size_t(std::ranges::count_if(m_selection.leaves, [&](const Quad& q) { return !m_shown.contains(q); }));
}

}  // namespace fv::world
