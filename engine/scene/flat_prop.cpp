#include "engine/scene/flat_prop.hpp"

#include "engine/core/parallel.hpp"
#include "engine/scene/skinning.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace fv::scene {

namespace {

// The vertices a thread measures the bounds of at a time: a figure's hair is shared between the threads
constexpr size_t kBoundsRun = 65536;

// Each node's matrix as `pose` stands it (none: as the model has it), the model's roots at `root`: a parent
// comes before its children
std::vector<glm::mat4> nodesAt(const Model& model, const NodePose& pose, const glm::mat4& root) {
  const bool             posed = pose.size() == model.nodes.size();
  std::vector<glm::mat4> nodes(model.nodes.size());
  for(size_t i = 0; i < model.nodes.size(); ++i) {
    const glm::mat4& local = posed ? pose[i] : model.nodes[i].local;
    nodes[i]               = (model.nodes[i].parent ? nodes[*model.nodes[i].parent] : root) * local;
  }
  return nodes;
}

// What a hidden set that was never made stands in for, in a flatten's scene: nothing, never placed
const std::shared_ptr<const Vertices>& noVertices() {
  static const auto none = std::make_shared<const Vertices>();
  return none;
}

// The matrices of `joints` of a skin as `all` stand them
std::vector<glm::mat4> stoodAt(const detail::JointMatrices& all, const std::vector<uint16_t>& joints) {
  std::vector<glm::mat4> out;
  out.reserve(joints.size());
  for(const uint16_t j : joints)
    out.push_back(j < all.positions.size() ? all.positions[j] : glm::mat4(1.0f));
  return out;
}

}  // namespace

std::shared_ptr<const FlatProp> flattenProp(const Model&          model,
                                            const NodePose&       pose,
                                            const glm::mat4&      toWorld,
                                            const FlattenOptions& options,
                                            const FlatProp*       last) {
  auto         flat   = std::make_shared<FlatProp>();
  RenderScene& into   = flat->scene;
  flat->toWorld       = toWorld;
  flat->skinInPlace   = options.skinInPlace;
  flat->lightsInWorld = !options.skinInPlace;
  const bool inPlace  = options.skinInPlace;
  // what may be shared with the last flatten: one made the same way
  if(last && last->skinInPlace != inPlace)
    last = nullptr;

  // every node in the space it is flattened into: the world's, or for skinInPlace the model's own (a
  // settling set is posed in the world all the same, where it settles)
  const std::vector<glm::mat4> nodes   = nodesAt(model, pose, inPlace ? glm::mat4(1.0f) : toWorld);
  const auto                   settles = [&](const ModelVertices& set) {
    return options.settleStrands && set.strands && set.skin && set.strands->settles();
  };
  const bool anySettles = std::ranges::any_of(model.vertices, settles);
  const std::vector<glm::mat4> worldNodes = inPlace && anySettles ? nodesAt(model, pose, toWorld) : std::vector<glm::mat4>();
  std::vector<detail::JointMatrices> skins, worldSkins;
  for(const Skin& skin : model.skins) {
    skins.push_back(detail::jointsOf(skin, nodes));
    if(!worldNodes.empty())
      worldSkins.push_back(detail::jointsOf(skin, worldNodes));
  }
  // a set's joints: the world's for a settling set flattened in place, else those of the space flattened into
  const auto jointsFor = [&](const ModelVertices& set) -> const detail::JointMatrices& {
    return settles(set) && inPlace ? worldSkins[*set.skin] : skins[*set.skin];
  };
  // a subdivision's detail is sized as the space its posed cage is in sizes it
  const float worldScale = std::cbrt(std::abs(glm::determinant(glm::mat3(toWorld))));

  // where each of the model's sets was in the last flatten, by its object: an item taken off moves those
  // after it down a place, one put on adds its own
  std::map<const ModelVertices*, size_t> lastAt;
  if(last)
    for(size_t k = 0; k < last->sets.size() && k < last->scene.vertices.size(); ++k)
      lastAt.emplace(last->sets[k].from.get(), k);

  // each set: shared with the last flatten where it would come out the same, else made (on the pool's
  // threads); a hidden one is never made
  const size_t setCount = model.vertices.size();
  flat->sets.resize(setCount);
  std::vector<std::shared_ptr<const Vertices>> made(setCount);
  std::vector<std::vector<glm::vec3>>          cages(setCount);
  std::vector<size_t>                          toMake;
  for(size_t i = 0; i < setCount; ++i) {
    const ModelVertices& set  = model.vertices[i];
    FlatProp::Set&       kept = flat->sets[i];
    kept.from                 = model.vertices.item(i);
    kept.settles              = settles(set);
    kept.hidden               = std::ranges::binary_search(options.hidden, uint32_t(i));
    const auto           at   = lastAt.find(kept.from.get());
    const FlatProp::Set* was = at != lastAt.end() && !last->sets[at->second].unmade ? &last->sets[at->second] : nullptr;
    // a hidden set with nothing to keep: an empty stand-in, its joints not even looked at
    if(kept.hidden && !was) {
      made[i]     = noVertices();
      kept.unmade = true;
      continue;
    }
    if(set.skin) {
      kept.joints = was && was->joints ? was->joints : std::make_shared<const std::vector<uint16_t>>(detail::jointsUsed(set));
      kept.stood = stoodAt(jointsFor(set), *kept.joints);
    }
    if(was && was->settles == kept.settles && was->stood == kept.stood) {
      made[i] = last->scene.vertices.item(at->second);
      if(kept.settles)
        for(const SettlingStrands& settling : last->scene.settling)
          if(settling.vertices == at->second)
            cages[i] = settling.cage;
      continue;
    }
    if(kept.hidden) {
      made[i]     = noVertices();
      kept.unmade = true;
      continue;
    }
    // drawn as it is: its model's own, shared rather than copied
    if(!set.skin && !set.subdivision && !set.strands)
      made[i] = std::shared_ptr<const Vertices>(kept.from, &kept.from->vertices);
    else
      toMake.push_back(i);
  }
  flat->made = uint32_t(toMake.size());
  core::parallelFor(toMake.size(), core::backgroundThreads(), [&](size_t k) {
    const size_t         i   = toMake[k];
    const ModelVertices& set = model.vertices[i];
    Vertices             out = set.vertices;
    if(set.skin)
      detail::poseVertices(set, jointsFor(set), out);
    // a skinned set's cage is posed into the space it is drawn in: its detail is sized as that sizes it
    const bool inWorld = set.skin && (!inPlace || settles(set));
    if(set.subdivision)
      out = refine(*set.subdivision, out.positions, set.detail.get(), inWorld ? worldScale : 1.0f);
    if(set.strands) {
      if(settles(set))
        cages[i] = out.positions;
      out = expandStrands(*set.strands, out.positions);
    }
    out.posed = set.skin.has_value();
    made[i]   = std::make_shared<const Vertices>(std::move(out));
  });
  for(size_t i = 0; i < setCount; ++i) {
    into.vertices.share(std::move(made[i]));
    if(flat->sets[i].settles && !flat->sets[i].unmade)
      into.settling.push_back({.vertices = uint32_t(i), .strands = model.vertices[i].strands, .cage = std::move(cages[i])});
  }

  // its materials as the document has them, in place of its own, and the images they read
  const MaterialSet* edited = options.materials;
  into.materials            = edited ? edited->materials : model.materials;
  into.images               = edited ? edited->images : model.images;
  into.parts.reserve(model.parts.size());
  for(const Part& part : model.parts)
    into.parts.push_back(part);  // its indices shared, not copied
  // a skinned part is posed by its skin wherever its node stands (glTF's rule): where the set was posed,
  // the world (a settling set's, and any flattened otherwise) or the model's own space
  into.placements.reserve(model.placements.size());
  flat->inWorld.reserve(model.placements.size());
  for(const NodePlacement& placement : model.placements) {
    const ModelVertices& set     = model.vertices[model.parts[placement.part].vertices];
    const bool           skinned = set.skin.has_value();
    into.placements.push_back({.part      = placement.part,
                               .toWorld   = skinned ? glm::mat4(1.0f) : nodes[placement.node],
                               .prop      = options.prop,
                               .node      = placement.node,
                               .modelPart = placement.part});
    flat->inWorld.push_back(!inPlace || (skinned && settles(set)) ? 1 : 0);
  }
  // a light where its node stands, shining down its -Z; one whose node is scaled to nothing points
  // nowhere, and is left out, as is one of a worn item hidden
  for(size_t l = 0; l < model.lights.size(); ++l) {
    if(std::ranges::binary_search(options.hiddenLights, uint32_t(l)))
      continue;
    const NodeLight& light = model.lights[l];
    const glm::mat4& at    = nodes[light.node];
    const glm::vec3  down  = -glm::vec3(at[2]);
    if(!(glm::length(down) > 0.0f))
      continue;
    into.lights.push_back({.light = light.light, .position = glm::vec3(at[3]), .direction = glm::normalize(down)});
  }
  return flat;
}

void placeProp(const FlatProp& prop, const glm::mat4& toWorld, RenderScene& into) {
  const RenderScene& from         = prop.scene;
  const auto         materialBase = uint32_t(into.materials.size());

  // the images, each once however many props read it
  std::vector<uint32_t> imageAt(from.images.size());
  for(size_t i = 0; i < from.images.size(); ++i) {
    const auto found = std::ranges::find(into.images, from.images[i]);
    imageAt[i]       = uint32_t(found - into.images.begin());
    if(found == into.images.end())
      into.images.push_back(from.images[i]);
  }
  for(Material material : from.materials) {
    for(TextureRef* texture : material.textures())
      if(texture->image)
        texture->image = imageAt[*texture->image];
    into.materials.push_back(std::move(material));
  }
  // its sets drawn, each where it goes in `into`: none for a hidden one (kept as it was made, for when
  // it shows again), nor for its parts and placements
  std::vector<std::optional<uint32_t>> setAt(from.vertices.size());
  for(size_t v = 0; v < from.vertices.size(); ++v) {
    const bool hidden = v < prop.sets.size() && prop.sets[v].hidden;
    if(hidden && !prop.sets[v].unmade)
      into.hidden.vertices.push_back(from.vertices.item(v));
    if(hidden)
      continue;
    setAt[v] = uint32_t(into.vertices.size());
    into.vertices.share(from.vertices.item(v));
  }
  std::vector<std::optional<uint32_t>> partAt(from.parts.size());
  for(size_t p = 0; p < from.parts.size(); ++p) {
    const Part& part = from.parts[p];
    if(!setAt[part.vertices])
      continue;
    partAt[p] = uint32_t(into.parts.size());
    into.parts.push_back({.vertices = *setAt[part.vertices], .indices = part.indices, .material = materialBase + part.material});
  }
  for(size_t p = 0; p < from.placements.size(); ++p) {
    Placement placed = from.placements[p];
    if(!partAt[placed.part])
      continue;
    placed.part = *partAt[placed.part];
    if(p >= prop.inWorld.size() || !prop.inWorld[p])
      placed.toWorld = toWorld * placed.toWorld;
    into.placements.push_back(placed);
  }
  for(const PlacedLight& light : from.lights) {
    if(prop.lightsInWorld) {
      into.lights.push_back(light);
      continue;
    }
    const glm::vec3 down = glm::mat3(toWorld) * light.direction;
    if(!(glm::length(down) > 0.0f))
      continue;
    into.lights.push_back({.light     = light.light,
                           .position  = glm::vec3(toWorld * glm::vec4(light.position, 1.0f)),
                           .direction = glm::normalize(down)});
  }
  for(const SettlingStrands& settling : from.settling)
    if(settling.vertices < setAt.size() && setAt[settling.vertices])
      into.settling.push_back({.vertices = *setAt[settling.vertices], .strands = settling.strands, .cage = settling.cage});
}

bool BoundsCache::Key::operator<(const Key& other) const {
  if(set != other.set)
    return std::less<const Vertices*>()(set, other.set);
  return std::memcmp(&linear, &other.linear, sizeof(glm::mat3)) < 0;
}

Bounds BoundsCache::boundsOf(const RenderScene& scene) {
  Bounds bounds;
  for(const auto& [prop, drawn] : boundsByProp(scene)) {
    bounds.add(drawn.min);
    bounds.add(drawn.max);
  }
  return bounds;
}

std::map<uint32_t, Bounds> BoundsCache::boundsByProp(const RenderScene& scene) {
  for(auto& [key, kept] : m_kept)
    kept.used = false;
  // each set under each transform it is placed at by each prop, once: a mesh's parts share their set
  struct Placed {
    Kept*     kept = nullptr;
    glm::mat4 toWorld{1.0f};
    uint32_t  prop = 0;
  };
  struct Measure {
    Kept*     kept = nullptr;
    glm::mat3 linear{1.0f};
    uint32_t  set = 0;
  };
  std::vector<Placed>  placed;
  std::vector<Measure> toMeasure;
  for(const Placement& placement : scene.placements) {
    if(placement.part >= scene.parts.size() || scene.parts[placement.part].vertices >= scene.vertices.size())
      continue;
    const uint32_t                        v    = scene.parts[placement.part].vertices;
    const std::shared_ptr<const Vertices> item = scene.vertices.item(v);
    const Key                             key{.set = item.get(), .linear = glm::mat3(placement.toWorld)};
    auto [at, added] = m_kept.try_emplace(key);
    Kept& kept       = at->second;
    if(added || kept.set.lock() != item) {
      kept.set    = item;
      kept.bounds = {};
      toMeasure.push_back({.kept = &kept, .linear = key.linear, .set = v});
    }
    kept.used = true;
    placed.push_back({.kept = &kept, .toWorld = placement.toWorld, .prop = placement.prop});
  }
  // a set placed twice at one transform by one prop (a mesh's parts) counts once
  const auto order = [](const Placed& a, const Placed& b) {
    if(a.kept != b.kept)
      return std::less<Kept*>()(a.kept, b.kept);
    if(a.prop != b.prop)
      return a.prop < b.prop;
    return std::memcmp(&a.toWorld, &b.toWorld, sizeof(glm::mat4)) < 0;
  };
  std::ranges::sort(placed, order);
  const auto [first, last] = std::ranges::unique(placed, [](const Placed& a, const Placed& b) {
    return a.kept == b.kept && a.prop == b.prop && std::memcmp(&a.toWorld, &b.toWorld, sizeof(glm::mat4)) == 0;
  });
  placed.erase(first, last);
  // what isn't kept yet, measured on the pool's threads, a run of a set's vertices each (a hair's millions
  // shared out): a set under its transform's linear part
  struct Run {
    size_t measure = 0, first = 0, last = 0;
  };
  std::vector<Run> runs;
  for(size_t k = 0; k < toMeasure.size(); ++k) {
    const size_t count = scene.vertices[toMeasure[k].set].positions.size();
    for(size_t from = 0; from < count; from += kBoundsRun)
      runs.push_back({.measure = k, .first = from, .last = std::min(count, from + kBoundsRun)});
  }
  std::vector<Bounds> measured(runs.size());
  core::parallelFor(runs.size(), core::backgroundThreads(), [&](size_t r) {
    const Measure&                measure   = toMeasure[runs[r].measure];
    const std::vector<glm::vec3>& positions = scene.vertices[measure.set].positions;
    for(size_t v = runs[r].first; v < runs[r].last; ++v)
      measured[r].add(measure.linear * positions[v]);
  });
  for(size_t r = 0; r < runs.size(); ++r)
    if(!measured[r].empty()) {
      Bounds& bounds = toMeasure[runs[r].measure].kept->bounds;
      bounds.add(measured[r].min);
      bounds.add(measured[r].max);
    }
  std::erase_if(m_kept, [](const auto& entry) { return !entry.second.used; });
  // each placed: its linear part's bounds, moved by its translation (exactly: a move moves every point alike)
  std::map<uint32_t, Bounds> byProp;
  for(const Placed& p : placed)
    if(!p.kept->bounds.empty()) {
      const glm::vec3 move(p.toWorld[3]);
      Bounds&         bounds = byProp[p.prop];
      bounds.add(p.kept->bounds.min + move);
      bounds.add(p.kept->bounds.max + move);
    }
  return byProp;
}

}  // namespace fv::scene
