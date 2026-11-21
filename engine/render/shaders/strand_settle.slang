// A frame's steps of strand hair settling (strand_settle.h): one thread a settling strand, stepped
// root to tip, its points kept off the scene's surfaces by rays from each point's parent to it, then
// written into the cage its ribbons are drawn over (strand_ribbons.slang), as far toward where it
// settles as its dynamics' strength.

#define FV_SETTLE_STEP 1  // strand_settle.h's settleChain, with settleCollide below
#include "shader_io.h"
#include "strand_settle.h"

[[vk::binding(0, 0)]] RaytracingAccelerationStructure g_tlas;
[[vk::push_constant]] ConstantBuffer<SettlePush>      g_push;

float3 corner(float* base, uint index)
{
  return float3(base[index * 3], base[index * 3 + 1], base[index * 3 + 2]);
}

// The first surface a point meets on its way from its parent (`from`) to `to`, from its front: an
// opaque one, of anything placed but what settles. `to` is kept `offset` off its plane. A surface met
// from behind is one the parent is inside of, which the strand is let out of.
SettleHit settleCollide(float3 from, float3 to, float offset)
{
  SettleHit out = {};
  out.position  = to;
  out.normal    = float3(0.0);
  out.hit       = 0;
  const float3 d = to - from;
  const float  l = length(d);
  if(!(l > 0.0))
    return out;
  RayDesc ray = {};
  ray.Origin    = from;
  ray.Direction = d / l;
  ray.TMin      = 0.0;
  ray.TMax      = l + offset;
  RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kSettleCollisionMask, ray);
  while(query.Proceed())
  {
  }
  if(query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    return out;

  // the triangle's face in the world, turned over by a mirroring placement (its winding turns with it)
  const GpuPart  part     = g_push.parts[query.CommittedInstanceID() + query.CommittedGeometryIndex()];
  const uint     first    = query.CommittedPrimitiveIndex() * 3;
  const float3x4 toWorld  = query.CommittedObjectToWorld3x4();
  const float3   p0       = mul(toWorld, float4(corner(part.positions, part.indices[first]), 1.0));
  const float3   p1       = mul(toWorld, float4(corner(part.positions, part.indices[first + 1]), 1.0));
  const float3   p2       = mul(toWorld, float4(corner(part.positions, part.indices[first + 2]), 1.0));
  const float    mirrored = dot(toWorld[0].xyz, cross(toWorld[1].xyz, toWorld[2].xyz)) < 0.0 ? -1.0 : 1.0;
  const float3   face     = cross(p1 - p0, p2 - p0);
  if(!(length(face) > 0.0))
    return out;
  const float3 normal = normalize(face) * mirrored;
  if(dot(normal, ray.Direction) >= 0.0)
    return out;
  const float3 hit   = from + ray.Direction * query.CommittedRayT();
  const float  depth = dot(to - hit, normal) - offset;
  if(depth >= 0.0)
    return out;
  out.position = to - normal * depth;
  out.normal   = normal;
  out.hit      = 1;
  return out;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  if(id.x >= g_push.chainCount)
    return;
  const GpuSettleChain    chain = g_push.chains[id.x];
  const GpuSettleDynamics dyn   = g_push.dynamics[chain.dynamics];
  for(uint s = 0; s < g_push.steps; s++)
    settleChain(chain, dyn, g_push.position, g_push.previous, g_push.rest, g_push.step, g_push.ground);
  for(uint j = 0; j < chain.count; j++)
  {
    const uint   i    = chain.first + j;
    const float3 rest = g_push.rest[i].xyz;
    const float3 at   = g_push.position[i].xyz;
    g_push.cage[g_push.cageOf[i]] = float4(rest + (at - rest) * dyn.strength, 0.0);
  }
}
