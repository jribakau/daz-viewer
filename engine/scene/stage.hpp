#pragma once

#include "engine/scene/backdrop.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/surroundings.hpp"
#include "engine/scene/look.hpp"

namespace fv::scene {

/// What a scene is seen with, apart from what is in it: the view, the look, its surroundings (the light
/// round it, the sun and the ground) and its backdrop (the land round it: a planet under it). A document's
/// stage is saved with it; its view and look aren't undo steps, its surroundings and its backdrop are
/// (doc::Scene::surroundings and backdrop, the old app's journaled lighting.set and backdrop.set); the
/// renderer draws with a copy.
struct Stage {
  CameraView   view;
  Look         look;
  Surroundings surroundings;
  Backdrop     backdrop;
};

}  // namespace fv::scene
