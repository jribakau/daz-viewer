// The selection's pass (SelectionPass): what the camera sees at a pixel, by a ray through its centre
// as the path tracer makes it (camera_ray.h; no jitter, and a pinhole for a lens), against the scene's
// TLAS, where a surface stops it that is opaque enough there (selection.h's selectionStops; its
// opacity as the path tracer's still reads it, path_trace.slang's opacityAt). Five entry points:
// pick, one ray for the CPU to read back what it met and its material there (surface_read.h); ids, each
// pixel's prop; outline, the selected prop's outline drawn over the picture from the ids (selection.h's
// outlineCover); grid, the ground grid drawn over the picture where nothing stands in front of it
// (grid.h); and gridOpen, the grid over the empty stage, with no scene to stand in front of it.

#include "camera_ray.h"
#include "grid.h"
#include "selection.h"
#include "shader_io.h"
#include "surface_read.h"
#include "woven_opacity.h"
#include "nvshaders/tonemap_functions.h.slang"  // toLinear

[[vk::binding(0, 0)]] RaytracingAccelerationStructure    g_tlas;
[[vk::binding(1, 0)]] [format("r32ui")] RWTexture2D<uint> g_ids;  // each pixel's prop, 0 for none
[[vk::binding(2, 0)]] [format("rgba16f")] RWTexture2D<float4> g_picture;  // sRGB-encoded (develop.slang)
[[vk::binding(0, 1)]] Sampler2D                              g_textures[];  // the scene's (scene_textures.hpp)
[[vk::push_constant]] ConstantBuffer<SelectionPush>          g_push;

// Every instance's mask bit: the ray sees the whole scene, as the path tracer's do
static const uint kAllInstances = 0xFF;
// Past anything in a scene, in scene units: the path tracer's kRayFar
static const float kRayFar = 1e30;
// ids' and outline's numthreads, in x and y
static const int kGroupSide = 16;
// outline's tile of the ids: its group's pixels and the window's reach about them
static const int kTileSide = kGroupSide + 2 * kOutlineReach;
// grid: a ray running more nearly along the floor than this (its direction's y) never meets it on screen
static const float kGridGrazing = 1e-5;
// grid: a pixel whose neighbour's ray misses the floor is taken as this many metres across: none of
// the grid's lines but the axes show there
static const float kGridFarFootprint = 1e3;

// The pixels of outline's tile that show the selected prop, 1 each
groupshared uint s_selected[kTileSide * kTileSide];

// What a ray met: the nearest surface that stops it
struct Seen
{
  bool     hit;
  uint     instance;
  uint     geometry;
  uint     primitive;
  float    t;
  uint     prop;          // its part's GpuPart::prop
  float2   barycentrics;  // its second and third corners' shares of the point met
  uint     part;          // its part's place in the part table
  float3x4 toObject;      // the world into its part's own space
};

float2 texCoordOf(GpuPart part, uint index)
{
  return float2(part.texCoords[index * 2], part.texCoords[index * 2 + 1]);
}

float3 vertex3(float* base, uint index)
{
  return float3(base[index * 3], base[index * 3 + 1], base[index * 3 + 2]);
}

// A texture read at `uv`, moved as KHR_texture_transform moves it (path_trace.slang's uvMove: scaled,
// rotated, then offset), at its finest level, its colour in linear light (path_trace.slang's
// readTexture); white where the material has none
float4 readFinest(GpuTexture texture, float2 uv)
{
  if(texture.image == kNoTexture)
    return float4(1.0);
  const float    c     = cos(texture.rotation), s = sin(texture.rotation);
  const float2x2 move  = float2x2(c * texture.scale.x, s * texture.scale.y, -s * texture.scale.x, c * texture.scale.y);
  float4         value = g_textures[NonUniformResourceIndex(texture.image)].SampleLevel(mul(move, uv) + texture.offset, 0.0);
  if(texture.decodeSrgb != 0)
    value.rgb = toLinear(value.rgb);
  return value;
}

// A texture's alpha at `uv`, at its finest level; 1 where the material has none
float textureAlpha(GpuTexture texture, float2 uv)
{
  return readFinest(texture, uv).a;
}

// How opaque part `partIndex`'s triangle `primitive` is at barycentrics `b` (its second and third
// corners'), seen along `objectDirection` in the part's own space: as a still's camera ray finds it
// (path_trace.slang's opacityAt): its base colour's alpha, the texture's at its finest level, against
// its cut-off for a mask; a weave's along the ray (wovenOpacity)
float opacityAt(SelectionPush push, uint partIndex, uint primitive, float2 b, float3 objectDirection)
{
  const GpuPart     part     = push.parts[partIndex];
  const GpuMaterial material = push.materials[part.material];
  if(material.alpha == kAlphaOpaque)
    return 1.0;
  const uint   first    = primitive * 3;
  const uint3  triangle = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
  const float3 bary     = float3(1.0 - b.x - b.y, b.x, b.y);
  float2       uv       = float2(0.0);
  if(part.texCoords != nullptr)
    uv = texCoordOf(part, triangle.x) * bary.x + texCoordOf(part, triangle.y) * bary.y + texCoordOf(part, triangle.z) * bary.z;
  float alpha = saturate(material.baseColor.a * textureAlpha(material.baseColorTexture, uv));
  if(material.alpha == kAlphaMask)
    return alpha >= material.alphaCutoff ? 1.0 : 0.0;
  if(material.woven != 0 && alpha > 0.0 && alpha < 1.0)
  {
    const float3 p0     = vertex3(part.positions, triangle.x);
    const float3 normal = cross(vertex3(part.positions, triangle.y) - p0, vertex3(part.positions, triangle.z) - p0);
    float3       warp   = float3(0.0);  // none: any axis in the triangle's plane
    if(part.tangents != nullptr)
      warp = (part.tangents[triangle.x] * bary.x + part.tangents[triangle.y] * bary.y + part.tangents[triangle.z] * bary.z).xyz;
    if(dot(normal, normal) > 0.0)
      alpha = wovenOpacity(alpha, objectDirection, normal, warp);
  }
  return alpha;
}

// The camera's ray through `at` (pixels from the view's top left corner)
RayDesc cameraRay(SelectionPush push, float2 at)
{
  RayDesc ray   = {};
  ray.Origin    = push.eye.xyz;
  ray.Direction = cameraRayDirection(push.forward.xyz, push.right.xyz, push.up.xyz, at, float2(push.size));
  ray.TMin      = 0.0;
  ray.TMax      = kRayFar;
  return ray;
}

// The nearest surface along `ray` that stops it (selectionStops); the ray goes on through the rest
Seen nearestSeen(SelectionPush push, RayDesc ray)
{
  RayQuery<RAY_FLAG_NONE> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kAllInstances, ray);
  while(query.Proceed())
  {
    const uint  partIndex = query.CandidateInstanceID() + query.CandidateGeometryIndex();
    const float opacity   = opacityAt(push, partIndex, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                                      query.CandidateObjectRayDirection());
    if(selectionStops(opacity))
      query.CommitNonOpaqueTriangleHit();
  }
  Seen seen = {};
  if(query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    return seen;
  seen.hit       = true;
  seen.instance  = query.CommittedInstanceIndex();
  seen.geometry  = query.CommittedGeometryIndex();
  seen.primitive = query.CommittedPrimitiveIndex();
  seen.t            = query.CommittedRayT();
  seen.part         = query.CommittedInstanceID() + query.CommittedGeometryIndex();
  seen.prop         = push.parts[seen.part].prop;
  seen.barycentrics = query.CommittedTriangleBarycentrics();
  seen.toObject     = query.CommittedWorldToObject3x4();
  return seen;
}

// What the ray through the centre of pixel `push.pixel` meets, for the CPU (GpuPick): where, and its
// surface there as the path tracer reads it, for the pixel readout
[shader("compute")]
[numthreads(1, 1, 1)]
void pick(uint3 id: SV_DispatchThreadID)
{
  const SelectionPush push  = g_push;
  const RayDesc       ray   = cameraRay(push, float2(push.pixel) + 0.5);
  const Seen          seen  = nearestSeen(push, ray);
  GpuPick             found = {};
  found.position            = float4(0.0, 0.0, 0.0, -1.0);
  if(seen.hit)
  {
    found.position     = float4(ray.Origin + ray.Direction * seen.t, seen.t);
    found.instance     = seen.instance;
    found.geometry     = seen.geometry;
    found.primitive    = seen.primitive;
    found.prop         = seen.prop;
    found.barycentrics = seen.barycentrics;

    const GpuPart     part     = push.parts[seen.part];
    const GpuMaterial material = push.materials[part.material];
    const uint        first    = seen.primitive * 3;
    const uint3       triangle = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
    const float3      bary     = float3(1.0 - seen.barycentrics.x - seen.barycentrics.y, seen.barycentrics);
    if(part.texCoords != nullptr)
      found.uv = texCoordOf(part, triangle.x) * bary.x + texCoordOf(part, triangle.y) * bary.y + texCoordOf(part, triangle.z) * bary.z;
    // its normals into the world by the inverse transpose of its placement: the world to it, transposed
    const float3   p0     = vertex3(part.positions, triangle.x);
    const float3   wound  = cross(vertex3(part.positions, triangle.y) - p0, vertex3(part.positions, triangle.z) - p0);
    const float3x3 normal = float3x3(seen.toObject[0].xyz, seen.toObject[1].xyz, seen.toObject[2].xyz);
    const float3   facing = mul(wound, normal);
    float3         smooth = facing;
    if(part.normals != nullptr)
      smooth = mul(vertex3(part.normals, triangle.x) * bary.x + vertex3(part.normals, triangle.y) * bary.y
                       + vertex3(part.normals, triangle.z) * bary.z,
                   normal);
    smooth                = dot(smooth, smooth) > 0.0 ? normalize(smooth) : float3(0.0, 1.0, 0.0);
    const bool front      = dot(facing, ray.Direction) <= 0.0;
    found.normal          = float4(dot(smooth, ray.Direction) > 0.0 ? -smooth : smooth, front ? 1.0 : 0.0);
    SurfaceTexels texels  = {};
    texels.baseColor          = readFinest(material.baseColorTexture, found.uv);
    texels.metallicRoughness  = readFinest(material.metallicRoughnessTexture, found.uv);
    texels.specular           = readFinest(material.specularTexture, found.uv);
    texels.specularColor      = readFinest(material.specularColorTexture, found.uv);
    texels.specular2          = readFinest(material.specular2Texture, found.uv);
    texels.specular2Roughness = readFinest(material.specular2RoughnessTexture, found.uv);
    texels.emissive           = readFinest(material.emissiveTexture, found.uv);
    found.surface             = readSurface(material, texels, front);
  }
  push.pick[0] = found;
}

// Each pixel's prop: what the ray through its centre meets (0 for nothing, or a part of no prop)
[shader("compute")]
[numthreads(16, 16, 1)]
void ids(uint3 id: SV_DispatchThreadID)
{
  const SelectionPush push = g_push;
  if(any(id.xy >= push.size))
    return;
  const Seen seen = nearestSeen(push, cameraRay(push, float2(id.xy) + 0.5));
  g_ids[id.xy]    = seen.hit ? seen.prop : 0;
}

// What the ground grid lays over a pixel (grid.h), and where along its camera ray, for a surface in front
// of it to hide it: the floor's lines where the ray meets the floor ahead of the eye, a pixel's footprint
// there how far apart its neighbours' rays meet it; and the Y axis where the ray passes it, on the eye's
// side of the floor, a pixel's footprint there how far apart its neighbours' rays are that far along
struct GridSeen
{
  float4 floor;  // rgb its colour, a how much of the pixel it covers: 0 none
  float  floorT;
  float4 axis;
  float  axisT;
};

GridSeen gridSeen(SelectionPush push, float2 pixel)
{
  GridSeen     seen = {};
  const RayDesc ray = cameraRay(push, pixel);
  const float3 across = cameraRay(push, pixel + float2(1.0, 0.0)).Direction;
  const float3 down   = cameraRay(push, pixel + float2(0.0, 1.0)).Direction;
  const float  rise   = kGridFloor - ray.Origin.y;
  if(abs(ray.Direction.y) >= kGridGrazing && rise / ray.Direction.y > 0.0)
  {
    seen.floorT      = rise / ray.Direction.y;
    const float3 met = ray.Origin + ray.Direction * seen.floorT;
    float footprint  = 0.0;
    for(int n = 0; n < 2; ++n)
    {
      const float3 d = n == 0 ? across : down;
      const float  s = abs(d.y) < kGridGrazing ? -1.0 : rise / d.y;
      footprint      = max(footprint, s > 0.0 ? length(ray.Origin + d * s - met) : kGridFarFootprint);
    }
    seen.floor = gridColor(met.xz, footprint);
  }
  const float3 nearest = gridYAxisNearest(ray.Origin, ray.Direction);
  const bool   eyeSide = ray.Origin.y >= kGridFloor ? nearest.z >= kGridFloor : nearest.z <= kGridFloor;
  if(nearest.y > 0.0 && eyeSide)
  {
    const float footprint = nearest.y * max(length(across - ray.Direction), length(down - ray.Direction));
    seen.axis             = float4(kGridYColor, gridAxisCover(nearest.x, footprint) * kGridAxisAlpha);
    seen.axisT            = nearest.y;
  }
  return seen;
}

// `line` laid over the picture's pixel `at`
void layOver(uint2 at, float4 line)
{
  const float4 shown = g_picture[at];
  g_picture[at]      = float4(lerp(shown.rgb, line.rgb, line.w), shown.a);
}

// The ground grid over the picture, where no surface that stops a ray stands in front of it
[shader("compute")]
[numthreads(16, 16, 1)]
void grid(uint3 id: SV_DispatchThreadID)
{
  const SelectionPush push = g_push;
  if(any(id.xy >= push.size))
    return;
  const float2   pixel = float2(id.xy) + 0.5;
  const GridSeen seen  = gridSeen(push, pixel);
  RayDesc        ray   = cameraRay(push, pixel);
  if(seen.floor.w > 0.0)
  {
    ray.TMax = seen.floorT;
    if(!nearestSeen(push, ray).hit)
      layOver(id.xy, seen.floor);
  }
  if(seen.axis.w > 0.0)
  {
    ray.TMax = seen.axisT;
    if(!nearestSeen(push, ray).hit)
      layOver(id.xy, seen.axis);
  }
}

// The ground grid over the empty stage: nothing to stand in front of it
[shader("compute")]
[numthreads(16, 16, 1)]
void gridOpen(uint3 id: SV_DispatchThreadID)
{
  const SelectionPush push = g_push;
  if(any(id.xy >= push.size))
    return;
  const GridSeen seen = gridSeen(push, float2(id.xy) + 0.5);
  if(seen.floor.w > 0.0)
    layOver(id.xy, seen.floor);
  if(seen.axis.w > 0.0)
    layOver(id.xy, seen.axis);
}

// The outline of `push.selected` over the picture: each group reads its tile of the ids once, then
// each pixel the window about it (outlineCover)
[shader("compute")]
[numthreads(16, 16, 1)]
void outline(uint3 id: SV_DispatchThreadID, uint3 group: SV_GroupID, uint3 local: SV_GroupThreadID, uint index: SV_GroupIndex)
{
  const SelectionPush push   = g_push;
  const int2          origin = int2(group.xy) * kGroupSide - kOutlineReach;  // the tile's top left pixel
  for(uint i = index; i < uint(kTileSide * kTileSide); i += uint(kGroupSide * kGroupSide))
  {
    const int2 p        = origin + int2(int(i) % kTileSide, int(i) / kTileSide);
    uint       selected = 0;
    if(all(p >= 0) && all(p < int2(push.size)))
      selected = g_ids[uint2(p)] == push.selected ? 1 : 0;
    s_selected[i] = selected;
  }
  GroupMemoryBarrierWithGroupSync();
  if(any(id.xy >= push.size))
    return;

  const int2 at     = int2(local.xy) + kOutlineReach;  // the pixel's place in the tile
  uint       window = 0;
  for(int dy = -kOutlineReach; dy <= kOutlineReach; ++dy)
    for(int dx = -kOutlineReach; dx <= kOutlineReach; ++dx)
      if(s_selected[(at.y + dy) * kTileSide + at.x + dx] != 0)
        window |= outlineBit(dx, dy);
  const float cover = outlineCover(window);
  if(cover > 0.0)
  {
    const float4 shown = g_picture[id.xy];
    g_picture[id.xy]   = float4(lerp(shown.rgb, kOutlineColor, cover), shown.a);
  }
}
