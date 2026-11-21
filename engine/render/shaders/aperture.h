// The camera's aperture, for depth of field: a point on it, uniform over its area (the old renderer's
// aperture.h.slang). Read by the path tracer and by C++ (render/tests).
#ifndef FV_APERTURE_H
#define FV_APERTURE_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using std::cos;
using std::floor;
using std::min;
using std::sin;
using std::sqrt;
#endif

/// A whole turn, radians
static const float kApertureTurn = 6.28318530717958647692f;
/// The fewest blades that make a polygon: fewer is a round aperture
static const int kFewestBlades = 3;

/// A point on an aperture of radius 1 from two uniform numbers in [0, 1), uniform over its area. Under
/// kFewestBlades `blades`, a disc; otherwise a polygon of `blades` straight blades with its corners on
/// the unit circle, one of them at `rotation` (radians, from the camera's right toward its up). `u1`
/// picks the wedge between two corners and, stretched back over [0, 1), where along its outer edge the
/// point lies; `u2` its distance out, as its square root so the wedge is covered evenly.
inline float2 sampleAperture(float u1, float u2, int blades, float rotation) {
  const float r = sqrt(u2);
  if(blades < kFewestBlades) {
    const float phi = u1 * kApertureTurn;
    return float2(cos(phi), sin(phi)) * r;
  }
  const float  wedge  = u1 * float(blades);
  const float  k      = min(floor(wedge), float(blades - 1));
  const float  t      = wedge - k;
  const float  a0     = rotation + k * kApertureTurn / float(blades);
  const float  a1     = a0 + kApertureTurn / float(blades);
  const float2 corner = float2(cos(a0), sin(a0));
  const float2 next   = float2(cos(a1), sin(a1));
  return (corner + (next - corner) * t) * r;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
