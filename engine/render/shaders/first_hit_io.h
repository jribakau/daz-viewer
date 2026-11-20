// What the first-hit pass (first_hit.slang) and the C++ that feeds it share: one definition, read by
// both, so their layouts can't drift. Every field is 4 or 8 bytes wide or a float4, laid out so the
// C++ and the shader's buffer layouts agree; first_hit.cpp checks the C++ sizes.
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

/// The pass's push constants. The ray of the pixel at x, y (-1 to 1, y down the image) leaves `eye`
/// along forward + x * right + y * up (scene::RayFrame).
struct FirstHitPush {
  float4 eye;
  float4 forward;
  float4 right;
  float4 up;
  float4 toLight;    ///< unit vector toward the fixed light
  float4 frameRect;  ///< the frame guide's x, y, width, height as fractions of the image; (0, 0, 1, 1) for none
  FV_ADDRESS(GpuPart) parts;
  FV_ADDRESS(GpuMaterial) materials;
  uint2 size;      ///< the output image's
  float exposure;  ///< the light's multiplier before the tone map
  float pad;
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
