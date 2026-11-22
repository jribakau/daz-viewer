#pragma once

#include "engine/scene/math.hpp"
#include "engine/scene/shared_vector.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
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
  /// Where it was read from, as the Material tab names it: a library path, a glTF's image's name or
  /// file; empty for one made (a hair's colours)
  std::string source;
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
  /// The light it gives off (glTF's emissive, times KHR_materials_emissive_strength's): radiance in
  /// the scene's light, times its texture's (sRGB) where it has one. 0: none.
  glm::vec3 emissive = glm::vec3(0.0f);
  /// How much of `emissive` is its strength (KHR_materials_emissive_strength's, a DAZ emitter's
  /// brightness): its colour is `emissive` over it, as the Material tab splits it (scene::setEmission)
  float      emissiveStrength = 1.0f;
  TextureRef emissiveTexture;
  /// It gives light off its front alone, the side its triangles wind counter-clockwise toward (an Iray
  /// emitter that isn't Two Sided); else off both
  bool emitsFrontOnly = false;

  /// Whether it gives off light
  bool emits() const { return emissive.x > 0.0f || emissive.y > 0.0f || emissive.z > 0.0f; }
  /// Every texture it reads, for a pass over them all
  std::array<TextureRef*, 8> textures() {
    return {&baseColorTexture, &metallicRoughnessTexture,  &normalTexture,  &specularTexture, &specularColorTexture,
            &specular2Texture, &specular2RoughnessTexture, &emissiveTexture};
  }
  std::array<const TextureRef*, 8> textures() const {
    return {&baseColorTexture, &metallicRoughnessTexture,  &normalTexture,  &specularTexture, &specularColorTexture,
            &specular2Texture, &specular2RoughnessTexture, &emissiveTexture};
  }
};

/// How a light's intensity falls off away from its axis, as a photometric web gives it (an IES
/// LM-63 file, io::parseIesProfile: EXT_lights_ies's, a DAZ light's Light Profile): one curve over the
/// angle from the light's axis (its node's -Z, the web's nadir), every azimuth's averaged into it, its
/// peak 1. The light's intensity is its peak's.
struct LightProfile {
  /// Samples of the curve, one a degree from the axis (0) to straight back (180)
  static constexpr uint32_t kSamples = 181;

  std::vector<float> samples = std::vector<float>(kSamples, 1.0f);  ///< kSamples, the largest 1
  std::string        name;                                          ///< its file's name, as an export names it
  /// The file as it was read, which an export carries on (EXT_lights_ies's); empty for one made
  std::vector<std::byte> file;

  /// The curve at `cosAngle`, the cosine of the angle from the axis: between its samples, linearly
  float at(float cosAngle) const;
  /// The solid angle a light of it lights as a point of its peak would all round, steradians (4 pi for
  /// an even one): its peak intensity times this is its flux
  float solidAngle() const;
};

/// A light that isn't a surface (glTF's KHR_lights_punctual, with a size as the old renderer gave
/// one): a point or a spot, a sphere that lights as a point of its intensity would from afar, or a
/// directional light, a disk in the sky. A spot and a directional light shine down their node's -Z.
/// No ray meets one, so the camera doesn't see it; light samples alone find it.
struct Light {
  enum class Type : uint8_t { Point, Spot, Directional };

  static constexpr float kDefaultOuterCone = 0.785398163f;  ///< glTF's spot's: a quarter of a half turn
  /// How far off a directional light's radius is taken to be, km: the sun's distance (the old renderer
  /// read a directional light's radius as a sun's, in km)
  static constexpr double kSunDistanceKm = 149597870.0;

  /// A directional light's angular radius (`size`) from the radius a file gives it, as the old renderer
  /// read it: a sun's of that radius, in km, at the sun's distance (696,000 for the sun's half degree)
  static float directionalSize(float radius) { return float(std::atan(double(radius) / kSunDistanceKm)); }

  Type      type  = Type::Point;
  glm::vec3 color = glm::vec3(1.0f);  ///< linear
  /// What it gives a surface facing it, in the scene's light: a point or a spot (along its axis) at a
  /// metre, falling off with the distance squared (glTF's candela); a directional light anywhere (lux)
  float intensity = 1.0f;
  /// A point's or a spot's sphere's radius, metres; a directional light's disk's angular radius,
  /// radians. How soft its shadows are; 0: sharp.
  float size      = 0.0f;
  float innerCone = 0.0f;               ///< a spot's: radians from its axis to where its light starts to fall off
  float outerCone = kDefaultOuterCone;  ///< and to where it is gone (glTF's)
  /// A point's or a spot's photometric web, which shapes its light about its -Z (times a spot's
  /// cone); none: even all round
  std::shared_ptr<const LightProfile> profile;

  bool operator==(const Light&) const = default;
};

/// A light where the scene has it
struct PlacedLight {
  Light     light;
  glm::vec3 position  = glm::vec3(0.0f);
  glm::vec3 direction = glm::vec3(0.0f, 0.0f, -1.0f);  ///< the way a spot or a directional light shines, unit length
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
  /// A colour each position, linear, which the base colour is multiplied by (glTF's COLOR_0; a planet's
  /// ground, world/stream.hpp), or none: white. 8 bits a channel, red in the lowest byte, alpha in the
  /// highest (packColor), as the old renderer kept a planet's ground's: what makes it dithers it.
  std::vector<uint32_t> colors;
  /// Posed by a skin as it was flattened (scene::flatten): a pose or a reshape moves it on its own, so
  /// the renderer gives it an acceleration structure of its own, built again alone. False at rest.
  bool posed = false;
};

/// Triangles of one material: one glTF primitive. Its indices are into a vertex set other parts may
/// share (0, 1, 2, ... where the file gives none).
struct Part {
  uint32_t vertices = 0;  ///< the vertex set it indexes, of those beside it
  /// Shared by its copies (a model's versions, the scenes flattened of it) until one changes them
  SharedVector<uint32_t> indices;
  uint32_t               material = 0;

  size_t triangleCount() const { return indices.size() / 3; }
};

/// A part placed in the scene. A part placed more than once (a mesh several nodes use) is stored once.
struct Placement {
  uint32_t  part    = 0;
  glm::mat4 toWorld = glm::mat4(1.0f);
  /// What placed it, which a pick in the view reports and the selection's outline is drawn by: the
  /// document's prop (doc::Prop::id; FlattenOptions::prop), 0 for none, and its model's node
  uint32_t prop = 0;
  uint32_t node = 0;
  /// The part's place among its model's parts (Model::parts), which a pick reports: the surface a
  /// click met is that part's material
  uint32_t modelPart = 0;
  /// It may cast no shadow: a planet's grass, whose shadows the renderer leaves out unless asked
  /// (RenderSettings::grassShadows), a shadow ray passing through it
  bool shadowless = false;
};

struct Strands;
struct WaterTables;

/// Strand hair the renderer settles under gravity (Strands::dynamics): a vertex set drawn as its
/// strands' ribbons, posed into the world, which the renderer draws again as they settle
struct SettlingStrands {
  uint32_t                       vertices = 0;  ///< the vertex set its ribbons are, placed where they are (unmoved)
  std::shared_ptr<const Strands> strands;
  std::vector<glm::vec3>         cage;  ///< the points its strands run through, posed: where they settle from
};

/// What the renderer draws: the scene's props posed and placed in the world (scene::flatten), as
/// materials, vertex sets, the parts that index them and where the parts are placed.
/// A linear colour as Vertices::colors keeps it: each channel to the nearest of 255 steps, within 0 to 1
uint32_t packColor(const glm::vec4& linear);

struct WorldDraw;  // scene/world_draw.hpp

struct RenderScene {
  std::string                               name;
  std::vector<Material>                     materials;
  std::vector<std::shared_ptr<const Image>> images;  ///< shared with the models they came from, never changed
  /// Each shared, as flattened, with whoever holds it (the model it came from, drawn as it is; the last
  /// flatten of its prop, unmoved since): the renderer knows a set it has by the object
  SharedItems<Vertices>        vertices;
  std::vector<Part>            parts;
  std::vector<Placement>       placements;
  std::vector<PlacedLight>     lights;
  std::vector<SettlingStrands> settling;  ///< its strand hair that settles, one a vertex set
  /// What its props hidden drew when last shown, kept for when they are shown again (their flatten's sets
  /// and images, the same objects): never drawn, but what the GPU keeps of them while they are hidden
  struct Hidden {
    std::vector<std::shared_ptr<const Vertices>> vertices;
    std::vector<std::shared_ptr<const Image>>    images;
  };
  Hidden hidden;  ///< its props hidden, kept as they were drawn
  /// The water the rain left on its figures' skin and what each of its materials takes of the rain, one grid a
  /// material (scene/skin_rain.hpp, the session's draw's); none: none
  std::shared_ptr<const WaterTables> water;
  /// The planet it stands on, when one does (the backdrop's, world/stream.hpp: its ground and inland water
  /// among its parts): what the renderer draws of it beyond them, its sea and the sky's bodies; none for none
  std::shared_ptr<const WorldDraw> world;

  /// The placed triangles' bounds in world space
  Bounds bounds() const;
  /// Triangles as drawn: a part placed twice counts twice
  uint64_t placedTriangleCount() const;
  /// What makes this scene unfit to render (an index past a part's vertices, a part or material
  /// that doesn't exist, ...), or empty when it is fine
  [[nodiscard]] std::string firstProblem() const;
  /// firstProblem() but for the vertex sets `checked` says were checked before (as drawn before: the
  /// same objects), whose vertices and the triangles that index them aren't gone over again
  [[nodiscard]] std::string firstProblem(const std::function<bool(size_t set)>& checked) const;
};

}  // namespace fv::scene
