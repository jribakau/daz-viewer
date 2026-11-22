// For C++ alone: what the shared shader headers (display_modes.h, hdr_output.h) take from Slang, as C++
// has it. The scalar functions are plain overloads, which a call takes before glm's templates (an app's
// headers can make those ambiguous); the vector ones are glm's.
#ifndef FV_CPP_HLSL_H
#define FV_CPP_HLSL_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>

namespace fv::render::shaderio {
using float3 = glm::vec3;
using uint   = uint32_t;
using std::floor;
using std::log2;
using std::pow;

inline float min(float a, float b) {
  return a < b ? a : b;
}
inline float max(float a, float b) {
  return a > b ? a : b;
}
inline float clamp(float x, float lo, float hi) {
  return min(max(x, lo), hi);
}
inline float3 max(float3 a, float3 b) {
  return glm::max(a, b);
}
inline float3 lerp(float3 a, float3 b, float t) {
  return glm::mix(a, b, t);
}
inline float3 smoothstep(float3 from, float3 to, float3 x) {
  return glm::smoothstep(from, to, x);
}
}  // namespace fv::render::shaderio
#endif
#endif
