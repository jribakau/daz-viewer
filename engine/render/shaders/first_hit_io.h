// What the first-hit pass (first_hit.slang) and the C++ that feeds it share: one definition, read by
// both, so their layouts can't drift. Every field is 4 or 8 bytes wide or a float4, laid out so the
// C++ and the shader's buffer layouts agree; renderer.cpp checks the C++ sizes.
#ifndef FV_FIRST_HIT_IO_H
#define FV_FIRST_HIT_IO_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float4 = glm::vec4;
using uint2  = glm::uvec2;
#define FV_ADDRESS(T) uint64_t
#else
#define FV_ADDRESS(T) T*
#endif

/// One entry of the part table: where a part's vertices and triangles are, and its material.
/// Positions and normals are packed xyz floats (12 bytes a vertex), indices 32-bit. Parts that share
/// a vertex set point at the same vertices. No normals (0): its faces are shaded flat.
struct GpuPart {
  FV_ADDRESS(float) positions;
  FV_ADDRESS(float) normals;
  FV_ADDRESS(uint32_t) indices;
  uint32_t material;
  uint32_t pad;
};

struct GpuMaterial {
  float4 baseColor;
  float  metallic;
  float  roughness;
  float  pad0;
  float  pad1;
};

/// What the pass reads each frame, from a buffer the renderer updates before it (FirstHitPush::frame).
/// The ray of the pixel at x, y (-1 to 1, y down the image) leaves `eye` along forward + x * right +
/// y * up (scene::RayFrame).
struct FirstHitFrame {
  float4 eye;
  float4 forward;
  float4 right;
  float4 up;
  float4 frameRect;        ///< the frame guide's x, y, width, height as fractions of the image; (0, 0, 1, 1) for none
  float4 toSun;            ///< xyz: unit, toward the sun (the fixed test light while the sun is off)
  float4 envRotation;      ///< the quaternion (x, y, z, w) the environment is turned by about +Y
  float4 envColor;         ///< rgb: the environment's colour all round when it has no image; w: 1 when it has
  float4 backgroundColor;  ///< rgb: what is seen where nothing is hit, when that is a colour; w: 1 then
  float4 ground;       ///< x: the plane's height; y, z: its fade disk's centre (x, z); w: the disk's radius, 0: no fade
  float4 groundColor;  ///< rgb: its base colour; w: 1 when there is a ground
  FV_ADDRESS(GpuPart) parts;
  FV_ADDRESS(GpuMaterial) materials;
  uint2    size;          ///< the output image's
  float    exposure;      ///< the light's multiplier before the tone map
  float    envIntensity;  ///< the environment's light's multiplier
  float    envBlur;  ///< the background's blur, 0 to 1 of the image's mip levels (environmentBlur, studio.hpp); 0 sharp
  uint32_t toneMap;  ///< the curve after the exposure: kToneMapNeutral or kToneMapAces
  float    pad0;
  float    pad1;
};

/// FirstHitFrame::toneMap's values (scene::Look::ToneMap's)
static const uint32_t kToneMapNeutral = 0;
static const uint32_t kToneMapAces    = 1;

/// The pass's push constants: where this frame's FirstHitFrame is
struct FirstHitPush {
  FV_ADDRESS(FirstHitFrame) frame;
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
