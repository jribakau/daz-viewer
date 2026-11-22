// Strand hair settling under gravity (DAZ's dForce settle, live): each strand that settles is a chain
// of points, one thread a strand, stepped in small steps, Verlet and strongly damped, root to tip
// (TressFX's local shape constraints, then Mueller et al. 2012's dynamic follow-the-leader): its
// weight; its shape as it was drawn, each segment drawn back toward its parent's turn of it by a share
// from its surface's shape stiffness; its length, exactly; and what it falls onto, each point kept its
// collision offset off the first surface between it and its parent (the path tracer's TLAS,
// strand_settle.slang). A point carries its own weight, not what hangs below it, so a strand held out
// bends down while one that hangs keeps its waves. Then each strand's ribbon is drawn again over the
// points as they stand (scene::expandStrands' ribbons, the same numbers). Read by the shaders and by
// C++ (render/strand_settle.*, render/tests).
#ifndef FV_STRAND_SETTLE_H
#define FV_STRAND_SETTLE_H

#include "shader_io.h"  // GpuPart

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using float4 = glm::vec4;
using glm::cross;
using glm::dot;
using glm::length;
using glm::normalize;
using std::abs;
using std::atan2;
using std::max;
using std::min;
using std::pow;
using std::sqrt;
#define FV_SETTLE_ADDRESS(T) uint64_t
#define FV_SETTLE_READ const  // a pointer read from, not written: const in C++, which Slang's pointers aren't
#else
#define FV_SETTLE_ADDRESS(T) T*
#define FV_SETTLE_READ
#endif

/// Gravity, m/s^2, down the world's -Y
static const float kSettleGravity = 9.81f;
/// How far a strand's own weight curves it, at a Local Shape Constraint Stiffness of 0.9 and a Bend
/// Stiffness of 0.5 (dForce's defaults), radians a metre where it lies level: each segment's shape is
/// drawn back by the share that leaves it turned by that much under its weight (follow-the-leader: a
/// point carries its own weight, not what hangs below it, so a strand that hangs keeps its waves).
/// Tuned so a hair of 30 cm held out level bends down over most of its length and one that hangs keeps
/// its waves (strand_settle_test). Lower, hair holds out from the head; higher, it loses its style.
static const float kShapeCurvature = 4.0f;
/// The stiffness whose curvature kShapeCurvature is, and the Bend Stiffness (DAZ's defaults)
static const float kNeutralShape = 0.9f;
/// The stiffness range a strand's shape and bend are read in: 1 would hold it rigid
static const float kLeastStiffness = 0.001f;
static const float kMostStiffness  = 0.999f;
static const float kNeutralBend    = 0.5f;
/// A small step's length, seconds: a 60 Hz frame takes four
static const float kSettleStep = 1.0f / 240.0f;
/// How much of a point's move to its length (follow-the-leader) its parent's speed gives back
/// (Mueller et al. 2012's dynamic follow-the-leader damping): 1 cancels the pull the move adds, less
/// leaves some, which swings it
static const float kLeaderDamping = 0.9f;
/// The least damping a strand settles with, its share of speed lost a 1 / kDampingRate s: a settle
/// looks for where hair comes to rest, and follow-the-leader's shape keeping, which moves a segment's
/// far point alone, adds a swing of its own each step that DAZ's own damping (0.08) leaves going; at
/// this a 60 cm strand held out level comes to rest within 4 s (strand_settle_test). Lower, it swings
/// on; higher, it sinks into place more slowly.
static const float kLeastSettleDamping = 0.6f;
/// Damping is the share of a strand's speed lost in this many steps a second (DAZ's, a 60 Hz frame's)
static const float kDampingRate = 60.0f;
/// No ground: lower than anything a scene holds
static const float kNoGround = -3.0e38f;
/// The instance mask of what settles: the path tracer sees it (its rays see every bit), a strand's
/// collisions (kSettleCollisionMask) don't
static const uint32_t kSettlingMask = 0x02u;
/// What a strand's collision rays see: everything placed but what settles
static const uint32_t kSettleCollisionMask = 0x01u;
/// Two directions whose cosine is below this are opposite, near enough: the turn between them is half
/// a turn about any axis across them, as their cross product is too short to give one (settleTurn)
static const float kOppositeTurn = -0.9999f;
/// A direction is across from +X, so an axis across it is taken from +X, while its x is below this
/// (cos 25 degrees); nearer +X, from +Y
static const float kNotAlongX = 0.9f;
/// A ribbon's across (ribbonAcross): scene::kRibbonLeastAcross and scene::kRibbonNotUpright, the same,
/// so a ribbon drawn again is the one expandStrands drew (strand_settle_test)
static const float kRibbonLeastAcross = 1e-6f;
static const float kRibbonNotUpright  = 0.9f;

/// A strand that settles: its points among the settle's (SettlePush::position, previous, rest), root
/// first, and how it moves
struct GpuSettleChain {
  uint32_t first;     ///< its root among the points
  uint32_t count;     ///< its points, two or more
  uint32_t dynamics;  ///< its GpuSettleDynamics
  uint32_t pad;
};

/// How a strand settles (scene::Strands::Dynamics, as the shader steps it)
struct GpuSettleDynamics {
  float    damping;   ///< the share of its speed lost a 1 / kDampingRate s
  float    friction;  ///< the share of its speed along a surface lost on touching it
  float    offset;    ///< how far off a surface it rests, metres
  float    strength;  ///< how far it is drawn toward where it settles, 0 to 1
  uint32_t collides;  ///< 1: it rests on what it falls onto
  float    pad0;
  float    pad1;
  float    pad2;
};

/// What the settle's step reads (strand_settle.slang): its tables, and the step
struct SettlePush {
  FV_SETTLE_ADDRESS(GpuSettleChain) chains;
  FV_SETTLE_ADDRESS(GpuSettleDynamics) dynamics;
  /// each point where it stands: xyz; w 1, 0 at a root, which stays
  FV_SETTLE_ADDRESS(float4) position;
  /// each point where it stood a step ago (xyz)
  FV_SETTLE_ADDRESS(float4) previous;
  /// each point as drawn, where it settles from (xyz); w the share of its segment's turn from its shape a small step takes back (settleShapeShare)
  FV_SETTLE_ADDRESS(float4) rest;
  /// each point's place in the cage the ribbons are drawn over (SettlePush::cage)
  FV_SETTLE_ADDRESS(uint32_t) cageOf;
  /// every settling strand set's points as they stand, which the ribbons are drawn over (xyz)
  FV_SETTLE_ADDRESS(float4) cage;
  /// the scene's part table, for the triangles a strand falls onto
  FV_ADDRESS(GpuPart) parts;
  uint32_t chainCount;
  uint32_t steps;   ///< small steps this dispatch
  float    step;    ///< each one's length, seconds
  float    ground;  ///< the ground's height, kNoGround for none
};

/// A ribbon to draw over the settle's cage: one strand of a settling set (a guide, or a hair grown
/// about one)
struct GpuRibbonStrand {
  uint32_t first;   ///< its first point among the ribbons' points (RibbonPush::pointCage, halfWidth, shift)
  uint32_t count;   ///< its points, two or more
  uint32_t set;     ///< its GpuRibbonSet
  uint32_t middle;  ///< its first segment's middle's drawn vertex pair, in its set (points + its segments before it)
};

/// A settling strand set as its ribbons are drawn (scene::Strands)
struct GpuRibbonSet {
  float4   centre;     ///< xyz: its roots' middle, which its ribbons face away from
  uint32_t positions;  ///< its first drawn vertex in RibbonPush::positions, in vertices
  uint32_t normals;    ///< and in its normals
  uint32_t pieces;     ///< each segment drawn in this many, 1 or 2
  uint32_t first;      ///< its first point among the ribbons' points: its point c is drawn as pair c - first
};

/// What the ribbons' pass reads (strand_ribbons.slang)
struct RibbonPush {
  FV_SETTLE_ADDRESS(GpuRibbonStrand) strands;
  FV_SETTLE_ADDRESS(GpuRibbonSet) sets;
  FV_SETTLE_ADDRESS(float4) cage;         ///< SettlePush::cage
  FV_SETTLE_ADDRESS(uint32_t) pointCage;  ///< each ribbon point's place in the cage
  FV_SETTLE_ADDRESS(float) halfWidth;     ///< each ribbon point's half width
  FV_SETTLE_ADDRESS(float2) shift;        ///< each ribbon point's shift across and out (scene::Strands::shift)
  FV_SETTLE_ADDRESS(float)
  positions;                         ///< the set's vertex set's, three floats a vertex (GpuRibbonSet::positions in it)
  FV_SETTLE_ADDRESS(float) normals;  ///< and its normals, three floats a vertex
  /// the strands drawn while the hair moves (a share of each set's, its live hair): each its place in
  /// `strands`, one set's after another's; read where `byLive` is set
  FV_SETTLE_ADDRESS(uint32_t) live;
  uint32_t strandCount;  ///< the strands this dispatch draws: one set's, or its live share
  uint32_t firstStrand;  ///< the first of them, of `strands`; of `live` where byLive is set
  float    widen;        ///< their widths' scale: 1 for the hair whole, more for a share drawn for it all
  uint32_t byLive;       ///< 1: it draws `live`'s strands (from firstStrand of them on), not `strands`' own
};

/// What a strand point met on its way from its parent: where it is kept (its collision offset off the
/// surface), and the surface's normal; `hit` 0 where it met nothing
struct SettleHit {
  float3   position;
  float3   normal;
  uint32_t hit;
};

/// The share of a segment's turn away from its shape as drawn that a small step takes back, so a
/// segment `segmentLength` long, its strand's shape stiffness there `stiffness` and its bend stiffness
/// `bend` (0 to 1 each), lies turned by its share of kShapeCurvature under its weight: a step's fall,
/// g h^2, kept down to the curvature times its length squared
inline float settleShapeShare(float stiffness, float bend, float segmentLength) {
  const float k         = min(max(stiffness, kLeastStiffness), kMostStiffness);
  const float b         = min(max(bend, kLeastStiffness), kMostStiffness);
  const float curvature = kShapeCurvature * ((1.0f - k) / k) / ((1.0f - kNeutralShape) / kNeutralShape)
                          * ((1.0f - b) / b) / ((1.0f - kNeutralBend) / kNeutralBend);
  const float bent      = curvature * segmentLength * segmentLength / (kSettleGravity * kSettleStep * kSettleStep);
  return 1.0f / (1.0f + bent);
}

/// The rotation by the quaternion `q` (xyz its vector part, w its scalar) of `v`
inline float3 settleRotate(float4 q, float3 v) {
  const float3 u = float3(q.x, q.y, q.z);
  const float3 t = cross(u, v) * 2.0f;
  return v + t * q.w + cross(u, t);
}

/// `a` after `b`: the quaternion that turns by `b`, then by `a`
inline float4 settleAfter(float4 a, float4 b) {
  const float3 av = float3(a.x, a.y, a.z);
  const float3 bv = float3(b.x, b.y, b.z);
  const float3 v  = av * b.w + bv * a.w + cross(av, bv);
  return float4(v.x, v.y, v.z, a.w * b.w - dot(av, bv));
}

/// The shortest turn from the unit vector `from` to the unit vector `to`
inline float4 settleTurn(float3 from, float3 to) {
  const float c = dot(from, to);
  if(c < kOppositeTurn) {
    // half a turn, about any direction across `from`
    const float3 axis =
        normalize(abs(from.x) < kNotAlongX ? cross(from, float3(1.0f, 0.0f, 0.0f)) : cross(from, float3(0.0f, 1.0f, 0.0f)));
    return float4(axis.x, axis.y, axis.z, 0.0f);
  }
  const float3 v = cross(from, to);
  const float4 q = float4(v.x, v.y, v.z, 1.0f + c);
  return q / length(q);
}

#if defined(__cplusplus) || defined(FV_SETTLE_STEP)  // in Slang, beside its settleCollide (strand_settle.slang)
#ifdef __cplusplus
/// One small step of a strand settling, `h` seconds (TressFX's local shape constraints, then Mueller et
/// al.'s dynamic follow-the-leader), damped at least by kLeastSettleDamping: its points pulled down;
/// then, root to tip, each segment's far point drawn toward where its parent's turn would have it (its
/// shape as drawn) by its shape's share; then, root to tip, each segment brought to its length by its
/// far point, kept off what lies between it and its near one (settleCollide: a SettleHit for a point on
/// its way from its parent, and its offset; the shader's own, a function in C++) and above the ground,
/// its parent's speed given back the move. Its root stays.
template <class Collide>
inline void settleChain(GpuSettleChain chain, GpuSettleDynamics dyn, float4* position, float4* previous, const float4* rest, float h, float ground, Collide settleCollide) {
#else
void settleChain(GpuSettleChain chain, GpuSettleDynamics dyn, float4* position, float4* previous, float4* rest, float h, float ground) {
#endif
  const float  keep = pow(1.0f - min(max(dyn.damping, kLeastSettleDamping), 1.0f), h * kDampingRate);
  const float3 fall = float3(0.0f, -kSettleGravity * h * h, 0.0f);
  // where each point goes on as it was going, less its damping, and down
  for(uint32_t j = 1; j < chain.count; ++j) {
    const uint32_t i  = chain.first + j;
    const float4   x  = position[i];
    const float3   p  = float3(previous[i].x, previous[i].y, previous[i].z);
    const float3   at = float3(x.x, x.y, x.z);
    const float3   to = at + (at - p) * keep + fall;
    previous[i]       = float4(at.x, at.y, at.z, 0.0f);
    position[i]       = float4(to.x, to.y, to.z, x.w);
  }

  // root to tip: each segment's far point toward its shape as drawn, as its parent has turned, alone:
  // its near one doesn't carry it, so what hangs below a joint doesn't bend it
  float4 turned = float4(0.0f, 0.0f, 0.0f, 1.0f);  // how the segment before it has turned from as drawn
  for(uint32_t j = 0; j + 1 < chain.count; ++j) {
    const uint32_t i     = chain.first + j;
    const float4   pa    = position[i];
    const float4   pb    = position[i + 1];
    const float4   ra    = rest[i];
    const float4   rb    = rest[i + 1];
    const float3   a     = float3(pa.x, pa.y, pa.z);
    const float3   drawn = float3(rb.x, rb.y, rb.z) - float3(ra.x, ra.y, ra.z);
    float3         b     = float3(pb.x, pb.y, pb.z);
    b                    = b + (a + settleRotate(turned, drawn) - b) * ra.w;
    position[i + 1]      = float4(b.x, b.y, b.z, pb.w);
    const float3 now     = b - a;
    if(length(drawn) > 0.0f && length(now) > 0.0f)
      turned = settleAfter(settleTurn(normalize(settleRotate(turned, drawn)), normalize(now)), turned);
  }

  // root to tip: each segment its length, its far point off what it meets, its parent's speed given
  // back the move, its speed along a surface cut by friction
  for(uint32_t j = 0; j + 1 < chain.count; ++j) {
    const uint32_t i   = chain.first + j;
    const float4   pa  = position[i];
    const float4   pb  = position[i + 1];
    const float3   a   = float3(pa.x, pa.y, pa.z);
    const float3   was = float3(pb.x, pb.y, pb.z);
    const float    restLength =
        length(float3(rest[i + 1].x, rest[i + 1].y, rest[i + 1].z) - float3(rest[i].x, rest[i].y, rest[i].z));
    const float l      = length(was - a);
    float3      b      = l > 0.0f ? a + (was - a) * (restLength / l) : was;
    float3      normal = float3(0.0f);
    bool        met    = false;
    if(dyn.collides != 0u) {
      const SettleHit hit = settleCollide(a, b, dyn.offset);
      if(hit.hit != 0u) {
        b      = hit.position;
        normal = hit.normal;
        met    = true;
      }
      if(b.y < ground + dyn.offset) {
        b.y    = ground + dyn.offset;
        normal = float3(0.0f, 1.0f, 0.0f);
        met    = true;
      }
    }
    if(j > 0) {
      const float3 back = float3(previous[i].x, previous[i].y, previous[i].z) + (b - was) * kLeaderDamping;
      previous[i]       = float4(back.x, back.y, back.z, 0.0f);
    }
    if(met) {
      const float3 p     = float3(previous[i + 1].x, previous[i + 1].y, previous[i + 1].z);
      const float3 v     = b - p;
      const float3 along = v - normal * dot(v, normal);
      const float3 from  = b - along * (1.0f - min(max(dyn.friction, 0.0f), 1.0f));
      previous[i + 1]    = float4(from.x, from.y, from.z, 0.0f);
    }
    position[i + 1] = float4(b.x, b.y, b.z, pb.w);
  }
}

#endif

/// A strand point's ribbon across (scene::expandStrands): across its direction `t` and the way out
/// from the roots' middle `r`, or, straight out from there, the last point's (`kept`, where `have`),
/// or any across it
inline float3 ribbonAcross(float3 t, float3 r, float3 kept, bool have) {
  float3      s  = cross(t, r);
  const float tl = length(t);
  if(!(length(s) > kRibbonLeastAcross * tl * length(r))) {
    if(have)
      s = kept;
    else if(tl > 0.0f && abs(t.y) < kRibbonNotUpright * tl)
      s = float3(t.z, 0.0f, -t.x);
    else
      s = float3(0.0f, -t.z, t.y);
  }
  return length(s) > 0.0f ? normalize(s) : float3(1.0f, 0.0f, 0.0f);
}

/// A ribbon's normal: across its `side` and `along` it, facing `outward`
inline float3 ribbonNormal(float3 side, float3 along, float3 outward) {
  float3 n = cross(side, along);
  n        = length(n) > 0.0f ? normalize(n) : outward;
  return dot(n, outward) < 0.0f ? -n : n;
}

/// Writes a drawn vertex pair: `at`'s two edges, `side` times `half` off it, and their normal
inline void ribbonPlace(float* positions, float* normals, uint32_t position, uint32_t normal, float3 at, float3 side, float3 n, float half) {
  const float3 e0             = at - side * half;
  const float3 e1             = at + side * half;
  positions[position * 3 + 0] = e0.x;
  positions[position * 3 + 1] = e0.y;
  positions[position * 3 + 2] = e0.z;
  positions[position * 3 + 3] = e1.x;
  positions[position * 3 + 4] = e1.y;
  positions[position * 3 + 5] = e1.z;
  for(uint32_t k = 0; k < 2; ++k) {
    normals[(normal + k) * 3 + 0] = n.x;
    normals[(normal + k) * 3 + 1] = n.y;
    normals[(normal + k) * 3 + 2] = n.z;
  }
}

/// Draws a strand's ribbon over the cage as it stands, as scene::expandStrands draws it: each point's
/// edges and normal, then each segment's middle where its set draws segments in two pieces; its widths
/// times `widen` (1: as expandStrands draws it)
inline void expandRibbon(GpuRibbonStrand          strand,
                         GpuRibbonSet             set,
                         FV_SETTLE_READ float4*   cage,
                         FV_SETTLE_READ uint32_t* pointCage,
                         FV_SETTLE_READ float*    halfWidth,
                         FV_SETTLE_READ float2*   shift,
                         float*                   positions,
                         float*                   normals,
                         float                    widen) {
  const float3 centre = float3(set.centre.x, set.centre.y, set.centre.z);
  float3       kept   = float3(0.0f);
  bool         have   = false;
  float3       lastAt = float3(0.0f);  // the last point's centre and across, for its segment's middle
  float3       lastS  = float3(0.0f);
  for(uint32_t j = 0; j < strand.count; ++j) {
    const uint32_t c    = strand.first + j;
    const float4   here = cage[pointCage[c]];
    const float4   next = cage[pointCage[j + 1 < strand.count ? c + 1 : c]];
    const float4   back = cage[pointCage[j > 0 ? c - 1 : c]];
    float3         at   = float3(here.x, here.y, here.z);
    const float3   t    = float3(next.x, next.y, next.z) - float3(back.x, back.y, back.z);
    const float3   r    = at - centre;
    const float3   s    = ribbonAcross(t, r, kept, have);
    kept                = s;
    have                = true;
    const float3 n      = ribbonNormal(s, t, r);
    at                  = at + s * shift[c].x + n * shift[c].y;
    // its points' pairs come first in its set, in their order; its segments' middles after them all
    const uint32_t drawn = 2 * (c - set.first);
    ribbonPlace(positions, normals, set.positions + drawn, set.normals + drawn, at, s, n, halfWidth[c] * widen);
    if(set.pieces > 1 && j > 0) {
      const float3 mid      = (lastAt + at) * 0.5f;
      float3       ms       = lastS + s;
      ms                    = length(ms) > 0.0f ? normalize(ms) : lastS;
      const uint32_t middle = 2 * (strand.middle + j - 1);
      ribbonPlace(positions, normals, set.positions + middle, set.normals + middle, mid, ms,
                  ribbonNormal(ms, at - lastAt, mid - centre), (halfWidth[c - 1] + halfWidth[c]) * 0.5f * widen);
    }
    lastAt = at;
    lastS  = s;
  }
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
