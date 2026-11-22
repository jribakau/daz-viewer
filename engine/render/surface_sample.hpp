#pragma once

#include <glm/glm.hpp>

namespace fv::render {

/// A surface at a point, its material as the path tracer reads it there (path_trace.slang's surface
/// hit: each factor times its texture, the textures read at their finest level, colour in linear light;
/// shaders/surface_read.h, read on the GPU by a pick): what the pixel readout shows of the pixel clicked
struct SurfaceSample {
  glm::vec3 normal = glm::vec3(0.0f, 1.0f, 0.0f);  ///< the smooth normal, in the world, turned to the eye's side
  glm::vec2 uv     = glm::vec2(0.0f);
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
};

}  // namespace fv::render
