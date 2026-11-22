#pragma once

namespace fv::session {

/// How the rotate handle turns a bone, and how a drag of it goes: the Pose tab's choices
struct GizmoOptions {
  /// Its rings about the world's axes, a turn about one taken into the bone's channels as the old app
  /// took it; else about the bone's own joint, each ring one of its rotation channels (a gimbal's)
  bool  world      = false;
  bool  snap       = false;  ///< a drag goes in whole steps from where it started
  float rotateStep = 15.0f;  ///< a snapped turn's step, degrees (the old app's)
  float moveStep   = 0.1f;   ///< a snapped move's step, metres (the old app's)

  bool operator==(const GizmoOptions&) const = default;
};

}  // namespace fv::session
