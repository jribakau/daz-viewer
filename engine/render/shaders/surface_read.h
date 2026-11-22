// What the pixel readout reads of a material where a pick met it (selection.slang's pick): each factor
// times its texture's texel there, as the path tracer's surface hit combines them (path_trace.slang's
// traceHit), the texels read at their finest level, colour in linear light. Read by the shader and by
// C++ (render/tests).
#ifndef FV_SURFACE_READ_H
#define FV_SURFACE_READ_H

#include "shader_io.h"

#ifdef __cplusplus
namespace fv::render::shaderio {
using glm::clamp;
using glm::max;
#endif

/// The texels a material's textures give at a point, white (1) where it has none
struct SurfaceTexels {
  float4 baseColor;
  float4 metallicRoughness;   ///< roughness in green, metallic in blue
  float4 specular;            ///< alpha: KHR_materials_specular's factor
  float4 specularColor;       ///< rgb: its colour
  float4 specular2;           ///< red: the second specular lobe's weight
  float4 specular2Roughness;  ///< green: its roughness
  float4 emissive;            ///< rgb
};

/// `material` at a point its textures give `texels` at, seen from its front (`front`: its triangle
/// winding counter-clockwise toward the eye) or not
inline GpuSurface readSurface(GpuMaterial material, SurfaceTexels texels, bool front) {
  GpuSurface surface = {};
  float      opacity = 1.0F;
  if(material.alpha != kAlphaOpaque) {
    opacity = clamp(material.baseColor.w * texels.baseColor.w, 0.0F, 1.0F);
    if(material.alpha == kAlphaMask)
      opacity = opacity >= material.alphaCutoff ? 1.0F : 0.0F;
  }
  surface.baseColor = float4(material.baseColor.x * texels.baseColor.x, material.baseColor.y * texels.baseColor.y,
                             material.baseColor.z * texels.baseColor.z, opacity);
  surface.specularColor =
      float4(material.specularColor.x * texels.specularColor.x, material.specularColor.y * texels.specularColor.y,
             material.specularColor.z * texels.specularColor.z, material.specularColor.w * texels.specular.w);
  surface.factors =
      float4(material.metallic * texels.metallicRoughness.z, material.roughness * texels.metallicRoughness.y,
             material.specular2 * texels.specular2.x, material.specular2Roughness * texels.specular2Roughness.y);
  // what it gives off toward the eye: off its front alone, when it emits that way
  float4     emission = float4(0.0F, 0.0F, 0.0F, material.ior);
  const bool emits    = max(material.emissive.x, max(material.emissive.y, material.emissive.z)) > 0.0F;
  if(emits && (material.emissive.w == 0.0F || front))
    emission = float4(material.emissive.x * texels.emissive.x, material.emissive.y * texels.emissive.y,
                      material.emissive.z * texels.emissive.z, material.ior);
  surface.emission = emission;
  return surface;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
