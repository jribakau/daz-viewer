#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fv::render {

/// A surface at a point, its material as the path tracer reads it there (path_trace.slang's surface
/// hit: each factor times its texture, the textures read at their finest level, colour in linear
/// light): what the pixel readout shows of the pixel clicked
struct SurfaceSample {
  uint32_t  material = 0;                            ///< of the scene's
  glm::vec3 position = glm::vec3(0.0f);              ///< in the world
  glm::vec3 normal   = glm::vec3(0.0f, 1.0f, 0.0f);  ///< the smooth normal, in the world, turned to the eye's side
  glm::vec2 uv       = glm::vec2(0.0f);
  /// Seen from the side its triangle winds counter-clockwise toward: an emitter's front, a single
  /// sheet's outside
  bool      front              = true;
  glm::vec3 baseColor          = glm::vec3(1.0f);
  float     opacity            = 1.0f;  ///< its base colour's alpha, a mask's cut off at its cutoff; 1 when opaque
  float     metallic           = 0.0f;
  float     roughness          = 0.0f;
  float     specular           = 1.0f;
  glm::vec3 specularColor      = glm::vec3(1.0f);
  float     ior                = 1.5f;
  float     specular2          = 0.0f;
  float     specular2Roughness = 0.0f;
  glm::vec3 emission           = glm::vec3(0.0f);  ///< what it gives off toward the eye, in the scene's light
  /// The textures it couldn't read here (a block-compressed image's): their factors alone are in it
  std::vector<std::string> unread;
};

/// The texel of `image` at `uv` (wrapping, as the scene's samplers do), filtered between the four about
/// it, at its finest level: rgb in linear light when `colour`, alpha as it is; through its swizzle.
/// None for a format of other than 8-bit channels.
std::optional<glm::vec4> readTexel(const scene::Image& image, glm::vec2 uv, bool colour);

/// The surface `scene`'s placement `placement` draws at its part's triangle `primitive`, at
/// `barycentrics` (its second and third corners' shares), seen from `eye`. None past the scene's.
std::optional<SurfaceSample> sampleSurface(const scene::RenderScene& scene,
                                           uint32_t                  placement,
                                           uint32_t                  primitive,
                                           glm::vec2                 barycentrics,
                                           glm::vec3                 eye);

}  // namespace fv::render
