#pragma once

#include <glm/glm.hpp>

namespace fv::session {

/// How a figure walked by the keys moves (View › Walk the figure): its paces, how soon it gets to them and
/// how fast it turns
struct WalkTuning {
  float walkSpeed = 1.3f;  ///< metres a second at a walk: the figure's own, its walk's stride over its cycle
  float runSpeed  = 3.2f;  ///< and at a light run
  /// Seconds from standing to a walk's pace (a run's comes as fast): a step and a half, as a person sets off
  float speedUp = 0.5f;
  /// Seconds from a walk's pace to standing: a step, as a person stops
  float slowDown = 0.35f;
  /// How fast it turns toward the way asked, radians a second: half a turn in under half a second
  float turnRate = 7.0f;
};

/// A figure walked by the keys: where it stands and faces, how fast it goes, and where its gaits are in
/// their cycles
struct Walker {
  glm::vec3 position = glm::vec3(0.0f);  ///< its feet, metres in the world
  float     heading  = 0.0f;             ///< radians about +Y it faces, 0 along +Z (as a DAZ figure stands)
  float     speed    = 0.0f;             ///< metres a second along where it faces
  float     stride   = 0.0f;             ///< 0 to 1 through the stride's cycle (a walk's and a run's keep step)
  float     idle     = 0.0f;             ///< 0 to 1 through the idle's loop
};

/// What the walker is asked: which way on the ground (the world's x and z, at most 1 long: a share of its
/// pace), and whether it runs
struct WalkWish {
  glm::vec2 way = glm::vec2(0.0f);
  bool      run = false;
};

/// How much of each gait a walker is in
struct GaitShares {
  float stride = 0.0f;  ///< 0 standing at ease (the idle), 1 striding
  float run    = 0.0f;  ///< of the stride: 0 a walk, 1 a light run
};
/// How much of each gait `walker` is in at its speed: striding as it reaches a walk's pace, running as it
/// goes from a walk's to a run's
GaitShares gaitShares(const Walker& walker, const WalkTuning& tuning);

/// One step of `seconds`: `walker` turned toward the way `wish` asks, sped up or slowed toward its pace
/// (less the further it has to turn), moved along where it faces, its stride on by as far as it went
/// (`walkStride` and `runStride`, metres a cycle of each, mixed as it runs and shortened as it slows, so
/// its feet don't slide) and its idle by the time (`idleCycle` seconds a loop)
void stepWalker(Walker& walker, const WalkWish& wish, float seconds, const WalkTuning& tuning, float walkStride, float runStride, float idleCycle);

/// Where a walker faces on the ground for `heading`: a unit vector of the world's x and z
glm::vec2 facing(float heading);

}  // namespace fv::session
