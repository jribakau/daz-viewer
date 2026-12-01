#include "engine/session/walker.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace fv::session {

namespace {
// The least share of a stride's length a slow walker takes: shortened as it slows (so its feet keep their
// cadence and don't slide), but not to nothing, where a step would take no time at all
constexpr float kShortestStride = 0.35f;
// The least share of its pace a walker keeps while it turns, at a half turn: it turns nearly on the spot,
// stepping round, rather than stopping dead
constexpr float kTurningPace = 0.15f;
// A way asked shorter than this is none: the keys let go
constexpr float kNoWay = 1e-3f;

constexpr float kPi = std::numbers::pi_v<float>;

// `angle` within half a turn either way
float wrapped(float angle) {
  return std::remainder(angle, 2.0f * kPi);
}
}  // namespace

glm::vec2 facing(float heading) {
  return {std::sin(heading), std::cos(heading)};
}

GaitShares gaitShares(const Walker& walker, const WalkTuning& tuning) {
  const float walk = std::max(tuning.walkSpeed, kNoWay);
  return {.stride = std::clamp(walker.speed / walk, 0.0f, 1.0f),
          .run    = std::clamp((walker.speed - walk) / std::max(tuning.runSpeed - walk, kNoWay), 0.0f, 1.0f)};
}

void stepWalker(Walker& walker, const WalkWish& wish, float seconds, const WalkTuning& tuning, float walkStride, float runStride, float idleCycle) {
  const float asked = std::min(glm::length(wish.way), 1.0f);
  float       pace  = 0.0f;
  if(asked > kNoWay) {
    // turned toward the way asked, at most its turn rate; going slower the further it has to turn
    const float want  = std::atan2(wish.way.x, wish.way.y);
    const float off   = wrapped(want - walker.heading);
    const float turn  = std::clamp(off, -tuning.turnRate * seconds, tuning.turnRate * seconds);
    walker.heading    = wrapped(walker.heading + turn);
    const float ahead = 0.5f + 0.5f * std::cos(off - turn);
    pace              = asked * (wish.run ? tuning.runSpeed : tuning.walkSpeed) * std::max(ahead, kTurningPace);
  }
  // sped up or slowed toward that pace, as a walk's is reached in `speedUp` and left in `slowDown`
  const float rise = tuning.walkSpeed / std::max(tuning.speedUp, kNoWay) * seconds;
  const float fall = tuning.walkSpeed / std::max(tuning.slowDown, kNoWay) * seconds;
  walker.speed     = pace > walker.speed ? std::min(pace, walker.speed + rise) : std::max(pace, walker.speed - fall);
  const float     went  = walker.speed * seconds;
  const glm::vec2 ahead = facing(walker.heading);
  walker.position += glm::vec3(ahead.x, 0.0f, ahead.y) * went;
  // its stride on by as far as it went, a cycle a stride, shortened as it slows
  const GaitShares shares = gaitShares(walker, tuning);
  const float length = (walkStride + (runStride - walkStride) * shares.run) * std::max(shares.stride, kShortestStride);
  if(length > kNoWay)
    walker.stride = walker.stride + went / length - std::floor(walker.stride + went / length);
  if(idleCycle > kNoWay)
    walker.idle = walker.idle + seconds / idleCycle - std::floor(walker.idle + seconds / idleCycle);
}

}  // namespace fv::session
