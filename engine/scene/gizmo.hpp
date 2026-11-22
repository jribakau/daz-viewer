#pragma once

#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace fv::scene {

/// A handle drawn over the picture at a point of the world (a posed bone's joint): rings a drag turns it
/// about, arrows a drag moves it along. Not part of the scene: no ray meets it, and a saved picture
/// hasn't it. Its size is the picture's, whatever the distance: its radius and its lines' width are
/// shares of the picture's height.
struct Gizmo {
  /// One of its handles
  struct Handle {
    enum class Kind : uint8_t {
      Ring,   ///< a circle about `axis`
      Arrow,  ///< a line out along `axis`, a head at its end
      Plane,  ///< a square out along `axis` and `across`, between them, which a drag moves across
    };
    Kind kind = Kind::Ring;
    glm::vec3 axis = glm::vec3(0.0f, 0.0f, 1.0f);  ///< a ring's axis, an arrow's or a plane's way: unit length, in the world
    glm::vec3 across                          = glm::vec3(0.0f);  ///< a plane's second way: unit length, in the world
    glm::vec3 color                           = glm::vec3(1.0f);  ///< sRGB-encoded, as the picture
    bool      lit                             = false;  ///< under the pointer, or dragged: drawn brighter and wider
    bool      operator==(const Handle&) const = default;
  };
  /// A turn under way on a ring: the arc it has swept, from where the drag took the ring
  struct Arc {
    uint32_t  ring  = 0;                      ///< the handle it is on
    glm::vec3 from  = glm::vec3(1.0f, 0, 0);  ///< where the drag took the ring: a unit vector in its plane
    float     angle = 0.0f;                   ///< radians swept about the ring's axis
    bool      operator==(const Arc&) const = default;
  };

  /// How many lines a ring is drawn as
  static constexpr uint32_t kRingSegments = 64;
  /// An arrow's length, and its head's, as shares of the rings' radius: inside the rings, as the old
  /// renderer's (its shaft 1 and cone 0.25 to a ring of 1.3)
  static constexpr float kArrowLength = 0.75f;
  static constexpr float kArrowHead   = 0.15f;
  /// The dot at its centre: its radius, a share of the rings'
  static constexpr float kDotRadius = 0.05f;
  /// A plane's square: its centre this far out along each of its two ways and its side this long, as
  /// shares of the rings' radius: the old renderer's (0.5 out and 0.22 across, to a ring of 1.3), so it
  /// sits between the arrows, inside them
  static constexpr float kPlaneOffset = 0.385f;
  static constexpr float kPlaneSide   = 0.17f;

  bool                shown  = false;            ///< it is drawn at all
  glm::vec3           center = glm::vec3(0.0f);  ///< in the world
  float               radius = 0.0f;             ///< a ring's: a share of the picture's height
  float               width  = 0.0f;             ///< its lines': a share of the picture's height
  std::vector<Handle> handles;
  std::optional<Arc>  arc;

  bool operator==(const Gizmo&) const = default;
};

/// A line of a gizmo across a picture, in its pixels from its top left corner
struct GizmoLine {
  enum class Part : uint8_t {
    Handle,  ///< of handle `handle`
    Arc,     ///< of the turn under way: its arc and the spokes to its ends
    Dot,     ///< of the dot at the centre
  };
  glm::vec2 from   = glm::vec2(0.0f);
  glm::vec2 to     = glm::vec2(0.0f);
  Part      part   = Part::Handle;
  uint32_t  handle = 0;
  bool      behind = false;  ///< on a ring's far side from the eye: drawn fainter
};

/// Where `point` (in the world) is in a picture of `size` pixels seen through `ray`, in pixels from its
/// top left corner; none for a point at the eye or behind it
std::optional<glm::vec2> projectToPicture(const RayFrame& ray, glm::vec2 size, const glm::vec3& point);
/// The way through the picture's point `at` (pixels from its top left corner) from the eye, unit
/// length: the camera's ray (shaders/camera_ray.h)
glm::vec3 rayThrough(const RayFrame& ray, glm::vec2 size, glm::vec2 at);
/// How long a share of the picture's height is in the world at `point`'s distance from the eye
float worldPerHeight(const RayFrame& ray, const glm::vec3& point);
/// Two unit vectors across a ring's plane, u x v = `axis`: where its angle 0 and a quarter turn lie
std::pair<glm::vec3, glm::vec3> ringBasis(const glm::vec3& axis);
/// `gizmo` as lines across a picture of `size` pixels seen through `ray`: each ring a polyline round
/// its angle (as it grows), each arrow a shaft and a head, each plane its square's four sides; none
/// when it isn't shown or its centre is behind the eye
std::vector<GizmoLine> gizmoLines(const Gizmo& gizmo, const RayFrame& ray, glm::vec2 size);
/// The corners of plane handle `handle`'s square in the world, in order round it, for a gizmo whose
/// rings' radius is `radius` in the world
std::array<glm::vec3, 4> gizmoPlaneCorners(const Gizmo& gizmo, const Gizmo::Handle& handle, float radius);
/// The distance from `at` to the line from `a` to `b`
float distanceToLine(glm::vec2 at, glm::vec2 a, glm::vec2 b);
/// The handle of `gizmo` whose lines pass nearest `at` (pixels), within `reach` pixels, or a plane whose
/// square holds it; none
std::optional<uint32_t> gizmoHandleAt(const Gizmo& gizmo, const RayFrame& ray, glm::vec2 size, glm::vec2 at, float reach);

}  // namespace fv::scene
