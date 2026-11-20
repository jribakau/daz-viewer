// The first image's first step: each pixel's camera ray, its first hit shaded flat. The hit's normal
// and base colour under one fixed light and a little ambient, the sky's gradient where nothing is
// hit. No noise and no denoiser: it proves the camera, the acceleration structures and the part table.

#include "first_hit_io.h"

[[vk::binding(0, 0)]] RaytracingAccelerationStructure g_tlas;
[[vk::binding(1, 0)]] RWTexture2D<float4>             g_output;
[[vk::push_constant]] ConstantBuffer<FirstHitPush>    g_push;

static const float kAmbient = 0.25;  // the share of the base colour seen where the light doesn't reach

float3 sky(float3 direction)
{
  const float up = saturate(direction.y * 0.5 + 0.5);
  return lerp(float3(0.30, 0.31, 0.33), float3(0.55, 0.65, 0.80), up);
}

float3 vertex3(float* base, uint index)
{
  return float3(base[index * 3], base[index * 3 + 1], base[index * 3 + 2]);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  if(id.x >= g_push.size.x || id.y >= g_push.size.y)
    return;

  const float2 ndc = (float2(id.xy) + 0.5) / float2(g_push.size) * 2.0 - 1.0;
  RayDesc      ray;
  ray.Origin    = g_push.eye.xyz;
  ray.TMin      = 0.0;
  ray.Direction = normalize(g_push.forward.xyz + ndc.x * g_push.right.xyz - ndc.y * g_push.up.xyz);
  ray.TMax      = 1e30;

  RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFF, ray);
  while(query.Proceed())
  {
  }

  float3 color = sky(ray.Direction);
  if(query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
  {
    // the part table is laid out BLAS by BLAS: the instance's custom index is its BLAS's first entry
    const GpuPart part     = g_push.parts[query.CommittedInstanceID() + query.CommittedGeometryIndex()];
    const uint    first    = query.CommittedPrimitiveIndex() * 3;
    const uint3   triangle = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
    const float2  b        = query.CommittedTriangleBarycentrics();
    float3        normal;
    if(part.normals != nullptr)
      normal = vertex3(part.normals, triangle.x) * (1.0 - b.x - b.y) + vertex3(part.normals, triangle.y) * b.x
               + vertex3(part.normals, triangle.z) * b.y;
    else  // the file gave none: the face's own, as glTF has it
    {
      const float3 p0 = vertex3(part.positions, triangle.x);
      normal          = cross(vertex3(part.positions, triangle.y) - p0, vertex3(part.positions, triangle.z) - p0);
    }

    // a normal goes to the world by the inverse transpose: row vector times world-to-object's 3x3
    const float3x4 worldToObject = query.CommittedWorldToObject3x4();
    const float3x3 inverseLinear = float3x3(worldToObject[0].xyz, worldToObject[1].xyz, worldToObject[2].xyz);
    float3         n             = normalize(mul(normal, inverseLinear));
    if(dot(n, ray.Direction) > 0.0)
      n = -n;  // seen from behind: light the side facing the eye

    const GpuMaterial material = g_push.materials[part.material];
    const float       diffuse  = max(dot(n, g_push.toLight.xyz), 0.0);
    color                      = material.baseColor.rgb * (kAmbient + (1.0 - kAmbient) * diffuse);
  }
  g_output[id.xy] = float4(color, 1.0);
}
