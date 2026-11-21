// What the passes' shaders and the C++ that feeds them share: one definition, read by both, so their
// layouts can't drift. Every field is 4 or 8 bytes wide or a float4, laid out so the C++ and the
// shader's buffer layouts agree; the passes' .cpp files check the C++ sizes.
#ifndef FV_SHADER_IO_H
#define FV_SHADER_IO_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float4 = glm::vec4;
using uint2  = glm::uvec2;
#define FV_ADDRESS(T) uint64_t
#else
#define FV_ADDRESS(T) T*
#endif

/// One entry of the part table: where a part's vertices and triangles are, and its material.
/// Positions and normals are packed xyz floats (12 bytes a vertex), texture coordinates xy floats,
/// tangents xyzw floats (scene::Vertices::tangents), indices 32-bit. Parts that share a vertex set
/// point at the same vertices. No normals (0): its faces are shaded flat; no texture coordinates (0):
/// its textures are read at their corner; no tangents (0): a normal map bends about a tangent of its own.
struct GpuPart {
  FV_ADDRESS(float) positions;
  FV_ADDRESS(float) normals;
  FV_ADDRESS(float) texCoords;
  FV_ADDRESS(float4) tangents;
  FV_ADDRESS(uint32_t) indices;
  uint32_t material;
  uint32_t pad;
};

/// GpuTexture::image's value for a material without that texture
static const int32_t kNoTexture = -1;

/// A material's texture (scene::TextureRef): which of the scene's textures (set 1), or kNoTexture, and
/// how its coordinates move first (KHR_texture_transform)
struct GpuTexture {
  float2   offset;
  float2   scale;
  float    rotation;  ///< radians, counter-clockwise
  int32_t  image;
  uint32_t decodeSrgb;  ///< 1: its colour is sRGB-encoded in a format that doesn't decode it (scene::Image::decodeSrgb)
  uint32_t twoChannels;  ///< 1: its image has two channels (BC5, R8G8): a normal map's z is made from x and y
};

/// GpuMaterial::alpha's values, scene::Material::Alpha's: what the base colour's alpha means
static const uint32_t kAlphaOpaque = 0;
static const uint32_t kAlphaMask   = 1;  ///< a cut-off at alphaCutoff
static const uint32_t kAlphaBlend  = 2;  ///< how much of the light the surface stops

/// A material (scene::Material): its factors, each times its texture where it has one
struct GpuMaterial {
  float4     baseColor;  ///< alpha: how opaque, unless `alpha` is kAlphaOpaque
  float      metallic;
  float      roughness;
  float      normalScale;  ///< the normal map's x and y's
  float      alphaCutoff;  ///< kAlphaMask's
  GpuTexture baseColorTexture;
  GpuTexture metallicRoughnessTexture;  ///< roughness in green, metallic in blue
  GpuTexture normalTexture;             ///< tangent space (GpuPart::tangents)
  uint32_t   alpha;
  uint32_t   film;                  ///< 1: a sheet seen through (scene::Material::film)
  uint32_t   woven;                 ///< 1: a weave, more opaque at a slant (scene::Material::woven, woven_opacity.h)
  float      ior;                   ///< the dielectric's index of refraction (KHR_materials_ior)
  float4     specularColor;         ///< rgb: KHR_materials_specular's colour; w: its factor
  GpuTexture specularTexture;       ///< alpha: times specularColor.w
  GpuTexture specularColorTexture;  ///< rgb: times specularColor.rgb
  float      specular2;             ///< the second specular lobe's weight (scene::Material::specular2)
  float      specular2Roughness;    ///< and its roughness, perceptual
  /// The normal map's slopes' variance times its scale squared: its relief's own shadow (nvshaders'
  /// bumpShadowing); -1 not known
  float      normalSlopeVariance;
  float      pad1;
  GpuTexture specular2Texture;           ///< red: times specular2
  GpuTexture specular2RoughnessTexture;  ///< green: times specular2Roughness
};

/// What the path tracer (path_trace.slang) reads each frame, from a buffer the renderer updates
/// before it (PathTracePush::frame). The ray of the pixel at x, y (-1 to 1, y down the image) leaves
/// `eye` along forward + x * right + y * up (scene::RayFrame).
struct PathFrame {
  float4 eye;
  float4 forward;
  float4 right;
  float4 up;
  float4 envRotation;      ///< the quaternion (x, y, z, w) the environment is turned by about +Y
  float4 envColor;         ///< rgb: the environment's colour all round when it has no image; w: 1 when it has
  float4 backgroundColor;  ///< rgb: what the camera sees where nothing is hit, when that is a colour; w: 1 then
  float4 ground;       ///< x: the plane's height; y, z: its fade disk's centre (x, z); w: the disk's radius, 0: no fade
  float4 groundColor;  ///< rgb: its base colour; w: 1 when there is a ground
  float4 toSun;  ///< xyz: unit, toward the sun's centre; w: 1 - the cosine of its disk's half angle, 0 for a point
  float4 sunIrradiance;  ///< rgb: what it gives a surface facing it; w: 1 when the sun is on
  float4 prevEye;        ///< the camera of the last DLSS frame, unjittered, as eye to up: what motion is from
  float4 prevForward;
  float4 prevRight;
  float4 prevUp;
  FV_ADDRESS(GpuPart) parts;
  FV_ADDRESS(GpuMaterial) materials;
  uint2    size;          ///< the light image's
  float    envIntensity;  ///< the environment's light's multiplier
  float    envBlur;  ///< the background's blur, 0 to 1 of the image's mip levels (environmentBlur, studio.hpp); 0 sharp
  float    groundRoughness;  ///< the ground's, perceptual
  uint32_t maxBounces;       ///< the surface hits a path may have, the camera's the first
  float    fireflyClamp;     ///< the brightest channel indirect light may add to a sample, in scene light
  float shadowShare;  ///< a light sample adding less than this share of the pixel's light is rouletted (contribution_roulette.h); 0: never
  float2 jitter;     ///< a DLSS frame's ray's place in its pixel, from its centre
  float  depthNear;  ///< the depth guide's planes, in scene units along forward
  float  depthFar;
  float  pixelAngle;  ///< the angle a pixel spans, radians: how fast a ray's cone widens (textures' level of detail)
  /// A far cut-out's cells, in ray cones across where a ray meets it (cutout_cell.h): a DLSS frame's,
  /// a pixel of its input; 0 on the still's samples, which read the texel they hit
  float cutoutCells;
  /// Depth of field's thin lens: the aperture's radius in scene units (0: a pinhole, all in focus), the
  /// focus plane's distance along forward, the aperture's blades (aperture.h: under 3 round) and the
  /// angle of a corner, radians
  float    aperture;
  float    focusDistance;
  uint32_t blades;
  float    bladeRotation;
  float    pad1;
  float    pad2;
};

/// The path tracer's push constants: where this frame's PathFrame is, and which sample of the
/// pixel this is (0 starts the light over; in a DLSS frame, which frame, for its random numbers)
struct PathTracePush {
  FV_ADDRESS(PathFrame) frame;
  uint32_t sample;
  uint32_t guideSample;  ///< the still denoiser's guides' own (0 starts them over): they may begin after the light
};

/// DevelopPush::toneMap's values (scene::Look::ToneMap's)
static const uint32_t kToneMapNeutral = 0;
static const uint32_t kToneMapAces    = 1;

/// The develop pass's push constants (develop.slang): how the light becomes the picture
struct DevelopPush {
  float4   frameRect;     ///< the frame guide's x, y, width, height as fractions of the image; (0, 0, 1, 1) for none
  float4   inputRows[3];  ///< the light's matrix before the tone map, a row each (xyz): its exposure and white balance
  uint2    size;          ///< the picture's
  uint32_t toneMap;       ///< the curve after the exposure: kToneMapNeutral or kToneMapAces
  float    lightShare;    ///< how much of the light is the accumulation's, the rest Ray Reconstruction's
  float    contrast;      ///< the grade after the curve (scene::Look's): about mid grey, 1 as it is
  float    saturation;    ///< 1 as it is
  float    vibrance;      ///< 0 as it is
  float    vignette;      ///< 0 none
};

/// The still's Keep detail pass's push constants (still_keep.slang)
struct StillKeepPush {
  uint2    size;       ///< the images'
  float    threshold;  ///< the noise a pixel keeps its own light below, in the scene's light (stillKeepThreshold)
  uint32_t samples;    ///< in the still's light
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
