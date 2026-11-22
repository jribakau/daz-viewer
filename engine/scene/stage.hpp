#pragma once

#include "engine/scene/camera.hpp"
#include "engine/scene/surroundings.hpp"
#include "engine/scene/look.hpp"

namespace fv::scene {

/// What a scene is seen with, apart from what is in it: the view, the look, and its surroundings
/// (the light round it, the sun and the ground). A document's stage is saved with it; its view and
/// look aren't undo steps, its surroundings are (doc::Scene::surroundings, the old app's journaled
/// lighting); the renderer draws with a copy.
struct Stage {
  CameraView   view;
  Look         look;
  Surroundings surroundings;
};

}  // namespace fv::scene
