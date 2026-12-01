#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/gait.hpp"
#include "engine/doc/document.hpp"
#include "engine/session/session.hpp"
#include "engine/session/walker.hpp"

#include <glm/glm.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

/// What walking a figure by the keys (session_walk.cpp) keeps between its steps
namespace fv::session::detail {

/// A DAZ figure walked by the keys (Session::startWalking): its gaits and the controller that moves it,
/// what it stands in, and what it was as it set off, which stopping it puts back
struct Walk {
  uint32_t                            prop = 0;  ///< the figure's prop
  std::shared_ptr<const daz::GaitRig> rig;       ///< its gaits
  Walker                              walker;
  WalkTuning                          tuning;                           ///< its paces, its own gaits'
  float                               walkStride    = 0.0f;             ///< metres a cycle of its walk carries it
  float                               runStride     = 0.0f;             ///< and of its run
  float                               metresPerUnit = 0.0f;             ///< its rig's centimetre in the world
  glm::vec3                           scale         = glm::vec3(1.0f);  ///< its own size in the world
  glm::mat4                           parentWorld   = glm::mat4(1.0f);  ///< where what it stands in stands
  /// The document's version as it set off, and the history's mark then: a walk that went nowhere and
  /// met no edit puts this back, so the document is as it was, saved or not
  std::shared_ptr<const doc::Scene>     startScene;
  uint64_t                              startMark = 0;
  doc::Prop                             before;                    ///< the figure as it set off
  std::vector<daz::PoseValue>           channels;                  ///< the channels its gaits move, as they stood then
  Session::WalkInput                    input;                     ///< what the keys ask now
  std::chrono::steady_clock::time_point last;                      ///< when it last stepped
  glm::vec3                             lookAt = glm::vec3(0.0f);  ///< what the view looks at, following it
};

/// Where `walk`'s walker puts its figure in what the figure stands in: at the walker's feet, facing where
/// it faces, at its own size
scene::Transform walkedPlacement(const Walk& walk);
/// The channels of `walk`'s figure its gaits pose at the walker's pace: the idle, the walk and the run
/// mixed by it, the feet on the floor
std::vector<daz::PoseValue> walkedPose(const Walk& walk);

}  // namespace fv::session::detail
