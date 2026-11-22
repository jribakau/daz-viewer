#include "engine/doc/document.hpp"

#include <algorithm>

namespace fv::doc {

const Prop* Scene::find(uint32_t id) const {
  const auto found = std::ranges::find(props, id, &Prop::id);
  return found == props.end() ? nullptr : &*found;
}

glm::mat4 toWorld(const Scene& scene, const Prop& prop) {
  glm::mat4 world = prop.placement.matrix();
  // no chain of parents is longer than the props: one that is has looped
  const Prop* at = &prop;
  for(size_t depth = 0; at->parent != kNoParent && depth < scene.props.size(); ++depth) {
    at = scene.find(at->parent);
    if(!at)
      break;
    world = at->placement.matrix() * world;
  }
  return world;
}

bool drawn(const Scene& scene, const Prop& prop) {
  const Prop* at = &prop;
  for(size_t depth = 0; at && depth <= scene.props.size(); ++depth) {
    if(!at->shown)
      return false;
    at = at->parent == kNoParent ? nullptr : scene.find(at->parent);
  }
  return true;
}

bool standsIn(const Scene& scene, uint32_t id, uint32_t ancestor) {
  const Prop* at = scene.find(id);
  for(size_t depth = 0; at && depth <= scene.props.size(); ++depth) {
    if(at->id == ancestor)
      return true;
    at = at->parent == kNoParent ? nullptr : scene.find(at->parent);
  }
  return false;
}

std::shared_ptr<const Scene> withProp(const Scene& scene, const Prop& prop) {
  auto next = std::make_shared<Scene>(scene);
  for(Prop& p : next->props)
    if(p.id == prop.id)
      p = prop;
  return next;
}

}  // namespace fv::doc
