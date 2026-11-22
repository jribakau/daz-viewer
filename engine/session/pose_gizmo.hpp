#pragma once

#include "engine/daz/pose.hpp"
#include "engine/doc/document.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/gizmo.hpp"
#include "engine/session/gizmo_options.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv::session {

/// Where a figure's bone stands as the document's version draws it (its prop's model, pose and shape)
struct BoneFrame {
  glm::vec3   joint = glm::vec3(0.0f);  ///< in the world
  glm::mat3   parent{1.0f};             ///< its parent's turn in the world: its columns unit
  glm::vec3   parentScale{1.0f};        ///< the world's metres in a metre along each of its parent's axes
  glm::vec3   orientation{0.0f};        ///< its joint's axes, posed (degrees about its rotation order's)
  std::string order = "XYZ";            ///< its rotation order
  glm::vec3   rotation{0.0f};           ///< its rotation channels as posed, formulas taken in, degrees
  glm::vec3   own{0.0f};                ///< of those what the shape's values set (the user's, its files'), degrees
};

/// The frame of `bone` of figure `prop` in `scene`, as its model was posed (Prop::shape); none for a
/// prop that isn't a posed figure
std::optional<BoneFrame> boneFrame(const doc::Scene& scene, const doc::Prop& prop, const daz::PoseBone& bone);

/// The rotate and move handle of a bone: its gizmo, and what each of its handles poses
struct BoneGizmo {
  /// What a handle poses: a ring a rotation channel (or, about the world's axes, the world's axis
  /// `axis`), an arrow a move channel along its parent's axis, a plane two move channels (`axis` and
  /// `across`) across its parent's plane of their two axes
  struct Role {
    daz::Motion motion = daz::Motion::Rotation;
    int         axis   = 0;
    int         across = -1;  ///< a plane's second move channel; -1 for a ring's or an arrow's
  };
  scene::Gizmo      gizmo;
  std::vector<Role> roles;  ///< one a handle
};

/// How a handle of axis `axis` (0 to 2: x, y, z) is coloured: the old renderer's muted red, green and
/// blue, sRGB-encoded
glm::vec3 gizmoAxisColor(int axis);
/// How a plane handle across the two axes other than `normal` (0 to 2) is coloured: the old renderer's
/// yellow for XY, magenta for XZ, cyan for YZ, sRGB-encoded
glm::vec3 gizmoPlaneColor(int normal);
/// The gizmo of `bone` standing at `frame`: a ring for each rotation channel it poses, about its joint's
/// axes as they turn (each ring that channel alone), or about the world's three (`world`); an arrow
/// along its parent's axis for each move channel it poses, and a plane across each two of them (the old
/// renderer's eTranslateXY, XZ and YZ). `radius` and `width` as scene::Gizmo's.
BoneGizmo boneGizmo(const BoneFrame& frame, const daz::PoseBone& bone, bool world, float radius, float width);

/// A drag of a bone's gizmo, from the press that took a handle to its release: what each move of the
/// pointer sets the bone's channels to. A ring's drag turns the bone by the angle the pointer sweeps
/// round its centre, whole turns too (a ring seen nearly edge-on, by how far it goes along the ring);
/// an arrow's moves it as far as the pointer goes along the arrow, a plane's as far as it goes across
/// the plane. Snapped, it goes in whole steps from where it started. It starts from the channels the
/// document sets at the press (`values`), what formulas add to them as the bone was last posed.
class GizmoDrag {
public:
  /// A press at `at` (pixels of a picture `size` across, seen through `ray`) took handle `handle` of
  /// `gizmo`, a gizmo of `bone` standing at `frame`; `values` pose the figure as the press found it
  GizmoDrag(const daz::PoseBone&    bone,
            const BoneFrame&        frame,
            const BoneGizmo&        gizmo,
            uint32_t                handle,
            bool                    world,
            const daz::ShapeValues& values,
            const scene::RayFrame&  ray,
            glm::vec2               size,
            glm::vec2               at);

  /// The pointer at `at`: the values of the bone's channels the drag sets now (each a change, by its
  /// bone's id), as `options` snap them
  std::vector<daz::PoseValue> moveTo(const scene::RayFrame& ray, glm::vec2 size, glm::vec2 at, const GizmoOptions& options);
  /// The handle it drags
  uint32_t handle() const { return m_handle; }
  /// The turn it has swept, to draw: none for an arrow's, or before it moved
  std::optional<scene::Gizmo::Arc> arc() const;
  /// What the edit says it did ("Turn Left Upper Arm", "Move Hip")
  std::string label() const;

private:
  /// The angle about the ring's axis of where the ray through `at` meets its plane; none when it
  /// meets it nowhere near (edge-on)
  std::optional<float> ringAngle(const scene::RayFrame& ray, glm::vec2 size, glm::vec2 at) const;
  /// Where the ray through `at` meets the move's drag plane (an arrow's across it, facing the eye; a
  /// plane handle's own); none for none
  std::optional<glm::vec3> moveHit(const scene::RayFrame& ray, glm::vec2 size, glm::vec2 at) const;
  /// The change of move channel `axis` that moves the bone `metres` along its parent's axis
  float centimetresOf(int axis, float metres) const;

  daz::PoseBone   m_bone;
  BoneFrame       m_frame;
  BoneGizmo::Role m_role;
  uint32_t        m_handle = 0;
  bool            m_world  = false;
  glm::vec3       m_axis{0.0f};          // the handle's, in the world
  glm::vec3       m_u{0.0f}, m_v{0.0f};  // a ring's plane
  glm::vec3       m_rotation{0.0f};      // the rotation channels the values set at the press
  glm::vec3       m_added{0.0f};         // what formulas add to them, as the bone was last posed
  glm::vec3       m_translation{0.0f};   // the move channels the values set at the press
  // a ring's: the angle the pointer was last at, the turn swept, and for one seen edge-on the way
  // along it on screen and its radius in pixels
  float     m_lastAngle = 0.0f;
  float     m_swept     = 0.0f;
  float     m_shown     = 0.0f;  // the turn as the channels took it: snapped
  bool      m_moved     = false;
  bool      m_edgeOn    = false;
  glm::vec2 m_pressAt{0.0f};
  glm::vec2 m_tangent{0.0f};
  float     m_ringPixels = 1.0f;
  glm::vec3 m_from{1.0f, 0.0f, 0.0f};  // where on the ring the press took it
  // a move's (an arrow's, a plane's): where the press met its drag plane, and the plane's normal
  glm::vec3 m_pressHit{0.0f};
  glm::vec3 m_planeNormal{0.0f};
  glm::vec3 m_across{0.0f};  // a plane handle's second axis, in the world
};

}  // namespace fv::session
