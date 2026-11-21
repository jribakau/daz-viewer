// The camera's ray through a point of the picture, as the path tracer makes it (path_trace.slang's
// tracePath, before its jitter and its lens move it) and as a pick and the selection's outline take it
// (selection.slang): from the eye along forward + x right - y up, x and y running -1 to 1 across the
// image, y down it (scene::RayFrame). Read by the shaders and by C++ (render/tests).
#ifndef FV_CAMERA_RAY_H
#define FV_CAMERA_RAY_H

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
#endif

/// The direction of the camera's ray through `at`, in pixels from the image's top left corner (a
/// pixel's centre at its index + 0.5), in an image `size` pixels across, through the eye's frame
/// (`forward`, and `right` and `up` scaled by the field: scene::RayFrame's). Unit length.
inline float3 cameraRayDirection(float3 forward, float3 right, float3 up, float2 at, float2 size) {
  const float2 ndc = at / size * 2.0F - 1.0F;
  return normalize(forward + ndc.x * right - ndc.y * up);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
