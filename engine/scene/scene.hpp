#pragma once

#include "engine/scene/math.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::scene {

/// An image a material reads, as the GPU takes it: each level of detail, the largest first, in its
/// format's own layout (a block-compressed format's blocks)
struct Image {
  /// Where a channel comes from (swizzle): one of the image's, 0 to 3, or a constant
  static constexpr uint8_t kZero = 4;
  static constexpr uint8_t kOne  = 5;

  uint32_t               format  = 0;  ///< a VkFormat (the scene's types don't depend on Vulkan)
  uint32_t               width   = 0;  ///< the largest level's
  uint32_t               height  = 0;
  std::array<uint8_t, 4> swizzle = {0, 1, 2, 3};  ///< where its red, green, blue and alpha come from
  /// Its colour is sRGB-encoded in a format that has no sRGB form to decode it (BC4, BC5, R8): the
  /// shader decodes it, after filtering
  bool                                decodeSrgb = false;
  std::vector<std::vector<std::byte>> levels;
};

/// A material's use of an image: which, and how its texture coordinates are moved first
/// (KHR_texture_transform: scaled, rotated, then offset)
struct TextureRef {
  std::optional<uint32_t> image;  ///< of the scene's images; none: the material's factor alone
  glm::vec2               offset   = glm::vec2(0.0f);
  glm::vec2               scale    = glm::vec2(1.0f);
  float                   rotation = 0.0f;  ///< radians, counter-clockwise
};

/// A surface's look, as glTF's metallic-roughness model gives it: its factors, each times its
/// texture where it has one (the base colour's sRGB, the others' linear)
struct Material {
  /// What its base colour's alpha means (glTF's alphaMode): nothing, a cut-off between there and
  /// not, or how much of the light it stops (a layer seen through: lashes, a hair card's strands)
  enum class Alpha : uint8_t { Opaque, Mask, Blend };

  std::string name;
  Alpha       alpha       = Alpha::Opaque;
  float       alphaCutoff = 0.5f;  ///< Mask: where alpha is this or more, the surface is there
  /// Blend: a sheet seen through (a pane, a lens, sheer cloth), not strands: a moving view keeps it
  /// and lets its open share through, where strands are cut by fixed cells of each triangle
  /// (FV's fvFilm, as the old renderer's Material::film). Untagged, a sheet is still taken as one
  /// wherever its triangles' cells would be a pixel or more wide (path_trace.slang's keptAsFilm).
  bool film = false;
  /// Blend: a weave of threads, whose gaps close as the surface turns away from the ray, so sheer
  /// cloth darkens toward its outline (FV's fvWoven, the old renderer's Material::woven; read along
  /// its tangents, woven_opacity.h). Holes and solid cloth stay as they are.
  bool       woven     = false;
  glm::vec4  baseColor = glm::vec4(1.0f);
  float      metallic  = 1.0f;
  float      roughness = 1.0f;
  TextureRef baseColorTexture;
  TextureRef metallicRoughnessTexture;  ///< roughness in green, metallic in blue
  /// Its normals in its vertices' tangent space (Vertices::tangents): x in red, y in green, z in
  /// blue, or made from x and y where the image has two channels
  TextureRef normalTexture;
  float      normalScale = 1.0f;  ///< what the map's x and y are scaled by (glTF's normalTexture.scale)
  /// How much its dielectric reflects (KHR_materials_specular's factor): its reflection's share,
  /// the rest going under it to the diffuse; a metal's isn't touched
  float      specular      = 1.0f;
  glm::vec3  specularColor = glm::vec3(1.0f);  ///< the dielectric's reflectance head-on is this times ior's
  TextureRef specularTexture;                  ///< alpha: times `specular`
  TextureRef specularColorTexture;             ///< rgb, sRGB: times `specularColor`
  /// The index of refraction its dielectric reflects by (KHR_materials_ior): ((ior - 1) / (ior + 1))^2
  /// head-on, 0.04 at glTF's 1.5
  float ior = 1.5f;
  /// A second, sharper reflection over the first, on the same normal (FV_materials_specular2: DAZ's
  /// dual lobe, skin's wet highlight over its broad one): its weight, which adds to the first's and
  /// darkens nothing under it, and its roughness, perceptual. 0: none.
  float      specular2          = 0.0f;
  float      specular2Roughness = 0.0f;
  TextureRef specular2Texture;           ///< red: times `specular2`
  TextureRef specular2RoughnessTexture;  ///< green: times `specular2Roughness`

  /// Every texture it reads, for a pass over them all
  std::array<TextureRef*, 7> textures() {
    return {&baseColorTexture, &metallicRoughnessTexture, &normalTexture, &specularTexture, &specularColorTexture,
            &specular2Texture, &specular2RoughnessTexture};
  }
  std::array<const TextureRef*, 7> textures() const {
    return {&baseColorTexture, &metallicRoughnessTexture, &normalTexture, &specularTexture, &specularColorTexture,
            &specular2Texture, &specular2RoughnessTexture};
  }
};

/// Vertices in their own space that parts index: a glTF mesh's vertex arrays, which its primitives
/// share (a skinned mesh's posed into the world's space, once flattened: model.hpp).
struct Vertices {
  std::vector<glm::vec3> positions;
  std::vector<glm::vec3> normals;    ///< one a position, or none: then each face is shaded flat (glTF's rule)
  std::vector<glm::vec2> texCoords;  ///< TEXCOORD_0, one a position, or none: then textures read their corner
  /// glTF's TANGENT, one a position, or none (a normal map then bends the normal about a direction of
  /// its own): xyz the way texture u grows, perpendicular to the normal; w the bitangent's sign, its
  /// direction w * cross(normal, tangent)
  std::vector<glm::vec4> tangents;
};

/// Triangles of one material: one glTF primitive. Its indices are into a vertex set other parts may
/// share (0, 1, 2, ... where the file gives none).
struct Part {
  uint32_t              vertices = 0;  ///< the vertex set it indexes, of those beside it
  std::vector<uint32_t> indices;
  uint32_t              material = 0;

  size_t triangleCount() const { return indices.size() / 3; }
};

/// A part placed in the scene. A part placed more than once (a mesh several nodes use) is stored once.
struct Placement {
  uint32_t  part    = 0;
  glm::mat4 toWorld = glm::mat4(1.0f);
};

/// What the renderer draws: the scene's props posed and placed in the world (scene::flatten), as
/// materials, vertex sets, the parts that index them and where the parts are placed.
struct RenderScene {
  std::string                               name;
  std::vector<Material>                     materials;
  std::vector<std::shared_ptr<const Image>> images;  ///< shared with the models they came from, never changed
  std::vector<Vertices>                     vertices;
  std::vector<Part>                         parts;
  std::vector<Placement>                    placements;

  /// The placed triangles' bounds in world space
  Bounds bounds() const;
  /// Triangles as drawn: a part placed twice counts twice
  uint64_t placedTriangleCount() const;
  /// What makes this scene unfit to render (an index past a part's vertices, a part or material
  /// that doesn't exist, ...), or empty when it is fine
  [[nodiscard]] std::string firstProblem() const;
};

}  // namespace fv::scene
