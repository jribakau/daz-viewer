// The gizmo's pass (gizmo.slang, GizmoPass): a posed bone's rotate and move handles drawn over the
// picture as lines, after the selection's outline and after a capture has copied it, so a saved picture
// has none. The CPU lays them out across the picture each frame (scene::gizmoLines); the GPU draws them,
// smoothed, over the pixels they cross. Read by the shader and by C++ (render/tests).
#ifndef FV_GIZMO_H
#define FV_GIZMO_H

#ifdef __cplusplus
#include "engine/render/shaders/shader_io.h"

#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using glm::clamp;
using glm::dot;
using glm::length;
#else
#include "shader_io.h"
#endif

/// The most lines a gizmo is drawn as: three rings of 64 (scene::Gizmo::kRingSegments), three arrows of
/// three, three planes of four, a turn's arc and its spokes, and the dot at its centre, with room to
/// spare. Lines past it aren't drawn.
static const uint32_t kGizmoMostLines = 384;
/// gizmo.slang's numthreads in x and y: its group's tile of pixels
static const int kGizmoGroupSide = 16;

/// A line as the GPU draws it: in the picture's pixels from its top left corner
struct GizmoLineGpu {
  float2 from;
  float2 to;
  float4 color;      ///< rgb sRGB-encoded, as the picture; a: how opaque it is drawn
  float  halfWidth;  ///< pixels
  float  pad0;
  float  pad1;
  float  pad2;
};

/// The gizmo pass's push constants
struct GizmoPush {
  FV_ADDRESS(GizmoLineGpu) lines;
  uint2    origin;  ///< the dispatch's first pixel: the lines' bounds' corner
  uint2    size;    ///< the picture's, in pixels
  uint32_t count;   ///< its lines
  uint32_t pad;
};

/// How much of a line from `a` to `b`, `halfWidth` pixels either side of it, covers the pixel whose
/// centre is at `p`: all of it within the half width, none half a pixel past it, smoothly between
inline float gizmoCover(float2 p, float2 a, float2 b, float halfWidth) {
  const float2 ab      = b - a;
  const float  length2 = dot(ab, ab);
  const float  t       = length2 > 0.0F ? clamp(dot(p - a, ab) / length2, 0.0F, 1.0F) : 0.0F;
  const float  d       = length(p - (a + t * ab));
  return clamp(halfWidth + 0.5F - d, 0.0F, 1.0F);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
