#pragma once

#include "engine/scene/clip.hpp"
#include "engine/scene/material_edits.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scene/shared_vector.hpp"
#include "engine/scene/strands.hpp"
#include "engine/scene/subdivision.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/type_precision.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fv::scene {

/// A node of a model's hierarchy: where it stands in its parent. A node's parent comes before it in
/// Model::nodes, so a pass from the first node to the last meets every parent before its children.
struct Node {
  std::string             name;
  std::optional<uint32_t> parent;
  glm::mat4               local = glm::mat4(1.0f);  ///< in its parent, or in the model without one
};

/// The joints that pose skinned vertices: nodes, each with the matrix that takes a vertex from the
/// mesh's bind space into the joint's (glTF's inverse bind matrix).
struct Skin {
  std::vector<uint32_t>  joints;        ///< nodes
  std::vector<glm::mat4> inverseBinds;  ///< one a joint
};

/// Up to four of a skin's joints for each vertex and how much each moves it: one of a vertex set's
/// sets of influences (glTF's JOINTS_n and WEIGHTS_n).
struct Influences {
  std::vector<glm::u16vec4> joints;   ///< into the skin's joints
  std::vector<glm::vec4>    weights;  ///< shares of the move: they needn't add up to one
};

/// A vertex set as the file has it: in its mesh's space, or, skinned, in the skin's bind space with
/// what poses it. What doesn't change as a figure is reshaped (its weights, its refinement, its
/// strands) is shared by the sets made of it.
struct ModelVertices {
  Vertices                 vertices;
  std::optional<uint32_t>  skin;
  SharedVector<Influences> influences;  ///< none unless skinned
  /// Each vertex's share of dual quaternion skinning, 0 to 1, the rest linear (DAZ's blended dual
  /// quaternion): it keeps a twisting or bending joint's volume where a blend of matrices pinches
  /// it. None: linear for every vertex (glTF's).
  SharedVector<float> dualQuaternion;
  /// A subdivision surface's: `vertices` are its cage (their positions), which flatten() refines once
  /// posed, as DAZ Studio subdivides a figure, and its parts index the vertices drawn of that. None:
  /// drawn as they are.
  std::shared_ptr<const Subdivision> subdivision;
  /// A subdivision surface's detail (its HD morphs'), added to its levels as they are made; none: none
  std::shared_ptr<const SubdivisionDetail> detail;
  /// Strand hair's: `vertices` are its strands' points (their positions), which flatten() draws as
  /// ribbons once posed, and its parts index the ribbons' vertices. None: drawn as they are.
  std::shared_ptr<const Strands> strands;

  /// How many vertices its parts index: its subdivision's or its ribbons' drawn ones, else its own
  size_t drawnCount() const {
    return subdivision ? subdivision->vertexOf.size() : strands ? strands->drawnCount() : vertices.positions.size();
  }
};

/// A part placed at a node. A part on skinned vertices is posed by its skin instead, wherever its node
/// stands (glTF's rule).
struct NodePlacement {
  uint32_t part = 0;
  uint32_t node = 0;
};

/// A light at a node, shining down its -Z
struct NodeLight {
  Light    light;
  uint32_t node = 0;
};

/// What a model file holds, as it holds it: its node hierarchy at rest, its skins unposed, its vertex
/// sets and parts, and the nodes its parts and its lights are placed at. flatten() poses and places it for the
/// renderer, as often as its pose changes, without the file. A copy shares its vertex sets (each on its
/// own: SharedItems) and its parts with it until it changes one: a reshaped figure's new model holds
/// its own of what moved alone.
struct Model {
  std::string                               name;
  std::vector<Material>                     materials;
  std::vector<std::shared_ptr<const Image>> images;  ///< what its materials read, decoded once: flatten shares them
  std::vector<Node>                         nodes;
  std::vector<Skin>                         skins;
  SharedItems<ModelVertices>                vertices;
  SharedVector<Part>                        parts;
  std::vector<NodePlacement>                placements;
  std::vector<NodeLight>                    lights;
  /// What each material is a surface of (a DAZ asset's: its item, its kind, its maps), one a material;
  /// none when nothing is known of them (a glTF's)
  std::vector<SurfaceFacts> surfaces;
  /// Its animations (a glTF's), each moving its nodes over time (clipPose)
  std::vector<Clip> clips;

  /// What makes it unfit to pose or draw (a parent after its child, a joint that isn't a node, a
  /// vertex weighted to a joint its skin hasn't, ...), or empty when it is fine
  [[nodiscard]] std::string firstProblem() const;
};

/// How a model's nodes stand: each node's transform in its parent, one a node; none for the model's
/// own (Node::local)
using NodePose = std::vector<glm::mat4>;

/// What flatten() does beside posing and placing a model
struct FlattenOptions {
  /// Its skinned strand hair that settles (Strands::settles) is listed in RenderScene::settling, for
  /// the renderer to settle; otherwise it is drawn as it stands
  bool settleStrands = false;
  /// What its placements are of (Placement::prop): the document's prop, 0 for none
  uint32_t prop = 0;
  /// Its materials as the document has them (doc::PropMaterials: edited, or made again with other
  /// presets), in place of its own, with the images they read; none: its own
  const MaterialSet* materials = nullptr;
  /// Its vertex sets not drawn (a worn item hidden), in order: they aren't posed, refined or drawn as
  /// ribbons, and neither they nor their parts go into the scene (flattenProp keeps one made before, as
  /// RenderScene::hidden, for when it shows again)
  std::span<const uint32_t> hidden;
  /// Its lights not drawn (a worn item's hidden), in order
  std::span<const uint32_t> hiddenLights;
  /// Its skinned vertex sets posed in the model's own space and placed by `toWorld` as its other parts
  /// are, so a move of it moves none of its vertices (a settling strand set stays posed in the world,
  /// where it settles); otherwise posed into the world, placed where they are
  bool skinInPlace = false;
};

/// Poses `model` (its nodes as `pose` has them) and places it in the world by `toWorld`, appending it
/// to `into`: its materials and the images they read, its vertex sets (posed, if skinned: each vertex by its joints, blended by
/// its weights, its normal by their inverse transpose; by its share of their dual quaternions'
/// blend, their uniform scales blended beside it; a subdivision surface's cage posed, then refined;
/// strands posed, then drawn as ribbons),
/// its parts and its placements, numbered on from what `into` holds, and its lights where their nodes
/// stand. A vertex without weight stays as it is. `model` must be fit (firstProblem).
void flatten(const Model& model, const NodePose& pose, const glm::mat4& toWorld, RenderScene& into, const FlattenOptions& options = {});

}  // namespace fv::scene
