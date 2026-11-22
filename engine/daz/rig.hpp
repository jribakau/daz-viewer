#pragma once

#include "engine/daz/dson.hpp"
#include "engine/daz/formula.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv::daz {

/// What a channel of a bone moves
enum class Motion : uint8_t { Rotation, Translation, Scale };
/// The axis of a scale channel that scales all three (DSON's general_scale)
constexpr int kGeneralAxis = 3;
/// A bone's channels: three rotations, three translations, three scales and the general one
constexpr size_t kBoneChannels = 10;
/// Where the channel of `motion` about `axis` is among a bone's kBoneChannels (rotation x, y, z, then
/// translation's, then scale's, then the general scale)
constexpr size_t channelSlot(Motion motion, int axis) {
  return motion == Motion::Scale && axis == kGeneralAxis ? kBoneChannels - 1 : size_t(motion) * 3 + size_t(axis);
}
/// What a channel's limits are where its definition gives none (DSON's): as good as none
constexpr float kUnlimited = 10000.0f;

/// How a channel of a bone may be posed, as its definition says (a DSON channel's label, min, max,
/// clamped, locked and visible); a channel the definition doesn't list is free and shown
struct ChannelControl {
  std::string label;                  ///< what DAZ Studio calls it ("Bend", "Twist"); empty where none is given
  float       min     = -kUnlimited;  ///< its value's least, where it is clamped
  float       max     = kUnlimited;
  bool        clamped = false;  ///< its value is held between min and max
  bool        locked  = false;  ///< no one may change it
  bool        visible = true;   ///< DAZ Studio lists it among the bone's parameters
};

/// A bone's channels: its rotation (degrees about its axes), its translation (centimetres in its
/// parent) and its scale (each axis, then all three by the general one)
struct BoneChannels {
  glm::vec3 rotation     = glm::vec3(0.0f);
  glm::vec3 translation  = glm::vec3(0.0f);
  glm::vec3 scale        = glm::vec3(1.0f);
  float     generalScale = 1.0f;

  /// The channel of `motion` about `axis` (0 to 2, or kGeneralAxis for a scale's general one); none
  /// for an axis a motion hasn't
  float* at(Motion motion, int axis);
  /// Its scale on each axis, the general one taken in
  glm::vec3 ownScale() const { return scale * generalScale; }
};

/// A bone of a DAZ skeleton: one of a figure's node_library's bone and figure nodes
struct Bone {
  std::string             id;
  std::string             name;
  std::optional<uint32_t> parent;                           ///< a bone before it
  glm::vec3               center        = glm::vec3(0.0f);  ///< its joint at rest, centimetres in the figure
  glm::vec3               end           = glm::vec3(0.0f);  ///< its end at rest, as its file has it
  glm::vec3               orientation   = glm::vec3(0.0f);  ///< its axes, degrees about the rotation order's
  std::string             rotationOrder = "XYZ";            ///< DSON's: its axes outermost first
  bool                    inheritsScale = true;             ///< its parent's own scale sizes it too
  BoneChannels            channels;                         ///< as its definition sets them
  std::string             label;  ///< what DAZ Studio calls it ("Left Upper Arm"); empty where its file gives none
  /// How each channel may be posed, at channelSlot's place
  std::array<ChannelControl, kBoneChannels> controls{};
};

/// A DAZ figure's skeleton, as its .dsf defines it
struct Skeleton {
  std::vector<Bone>    bones;       ///< parents before children; the figure itself first
  std::vector<Formula> formulas;    ///< its nodes' (Genesis 9's twist bones turned by a share of their limbs')
  size_t               unread = 0;  ///< formulas left out: ones that use an op not read yet

  /// The bone of that id, else of that name
  std::optional<uint32_t> find(std::string_view idOrName) const;
};

/// A node_library entry as a bone (a figure's, a bone's, a prop's, a group's): its id, name, label,
/// joint centre, axes, rotation order, whether it inherits scale, and its channels and how each may
/// be posed
Bone readBone(Element node);

/// The skeleton `file`'s node_library defines: its bone and figure nodes, parents first, with their
/// formulas (but those that move end points, which nothing reads); none when it has no bones
std::optional<Skeleton> readSkeleton(const DsonFile& file);

/// Takes the channel values a DSON node sets (a scene's node over its definition): its rotation,
/// translation, scale and general_scale, each axis's current_value over its value
void takeChannels(Element node, BoneChannels& into);

/// What a formula's output says it drives: a joint's end point, which nothing here reads
bool drivesEndPoint(std::string_view property);

/// The channel of a bone's `motion` about `axis` as formulas name it ("hip?rotation/x", "scale/general")
ChannelKey boneChannel(std::string_view bone, Motion motion, int axis);
/// The channel of a bone's joint centre or orientation along `axis` ("center_point/x")
ChannelKey jointChannel(std::string_view bone, std::string_view property, int axis);
/// Gives `values` each bone's channels (one a bone) as their own values
void giveOwn(const Skeleton& skeleton, const std::vector<BoneChannels>& channels, ChannelValues& values);
/// Each bone's channels as `values`' formulas leave them
std::vector<BoneChannels> drivenChannels(const Skeleton& skeleton, ChannelValues& values);
/// Each bone's joint centre and orientation moved by what `values`' formulas drive into them (a
/// character's shape moves its joints)
void moveJoints(Skeleton& skeleton, ChannelValues& values);

/// A bone's turn about its joint, from its rotation (degrees) in its axes: for a rotation order
/// "ABC", O R_C R_B R_A O^-1 with O = R_A R_B R_C of its orientation (the twist axis innermost)
glm::mat3 boneTurn(const Bone& bone, const glm::vec3& rotation);

/// Each bone's transform in its parent, in metres (`metresPerUnit` a centimetre's): moved to its
/// joint and by its translation, turned about its joint, and scaled, a bone that doesn't inherit
/// scale having its parent's own divided out
std::vector<glm::mat4> boneLocals(const Skeleton& skeleton, const std::vector<BoneChannels>& channels, float metresPerUnit);

/// A geometry's skin: the bones (ids of its file's skeleton) that move each of its vertices, and by
/// how much
struct SkinWeights {
  std::vector<std::string>                             joints;
  std::vector<std::vector<std::pair<uint32_t, float>>> ofVertex;  ///< each vertex's joints and weights
  /// Each vertex's share of dual quaternion skinning (its skin_settings: all of it in DualQuat mode, the
  /// blend_weights map's in BlendLinearDualQuat); none: linear
  std::vector<float> dualQuaternion;
};

/// The skin `file`'s modifier_library binds geometry `geometryId` with: its joints' node weights, a
/// vertex's added up per joint and set to add up to one, and its dual quaternion shares; none when no
/// modifier skins it
std::optional<SkinWeights> readSkin(const DsonFile& file, std::string_view geometryId, size_t vertexCount);

}  // namespace fv::daz
