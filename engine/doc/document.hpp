#pragma once

#include "engine/scene/model.hpp"
#include "engine/scene/stage.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace fv::doc {

/// A thing in the scene: so far a model read from a file, standing where its transform puts it, its
/// nodes as its pose has them.
struct Prop {
  uint32_t                            id = 0;  ///< the scene's own, never reused
  std::string                         name;
  std::filesystem::path               source;  ///< the file it was read from
  std::shared_ptr<const scene::Model> model;   ///< as read, shared by every version that has it
  glm::mat4                           toWorld = glm::mat4(1.0f);
  scene::NodePose                     pose;  ///< each node's transform in its parent; none: as the file has them
  bool settleHair = false;  ///< its dForce strand hair settles under gravity as it is drawn (a scene file's dForce on)
};

/// What is in the scene: its props. Never changed once made: an edit makes a new version that shares
/// what it leaves alone (a prop's model is shared, not copied), so a version handed to another thread
/// stays as it was, and comparing two versions' pointers says whether anything changed.
struct Scene {
  std::vector<Prop> props;
};

/// The scene being worked on, as Figure Viewer saves it: its stage (the view, the look, the light),
/// which isn't an undo step, and the version of what is in it.
struct Document {
  scene::Stage                 stage;
  std::shared_ptr<const Scene> scene = std::make_shared<const Scene>();
};

}  // namespace fv::doc
