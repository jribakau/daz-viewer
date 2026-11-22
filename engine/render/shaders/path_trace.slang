// The path tracer: one sample of each pixel's light a dispatch, added to the light image's running
// mean, as the old renderer's still accumulates (gltf_pathtrace.slang). A path leaves the camera with
// a Gaussian jitter in its pixel and goes on until it escapes, runs out of bounces, or Russian
// roulette ends it. At each surface it hit, it takes a light sample of the environment, one of the
// sun, one of the scene's lights (picked by what each could give there) and one of its emitting
// triangles (drawn by their power), each weighed against the BSDF's own sample by the power heuristic
// where that could find it too, its shadow ray traced only as often as it can matter once the pixel
// has a few samples (contribution_roulette.h); a surface that gives off light adds it where a ray
// meets it. The BSDF is nvshaders',
// the old renderer's (metal-roughness, its diffuse, dielectric and metal lobes). The ground is a
// surface too, met with the probability its fade leaves. The camera sees the background where nothing
// is hit (the environment blurred, or a colour); every other ray sees the environment's sharp image.
//
// Compiled a second time as a frame for DLSS Ray Reconstruction (path_trace_dlss.slang): one sample
// at the network's input size through the frame's jitter, written as it is, with the guides the
// network denoises it by, found where the camera's ray met the scene (the old renderer's). And a third
// time for the still's denoiser (path_trace_still.slang): the still's sample, with the same guides
// averaged over its samples as its light is, so their edges are anti-aliased as its are, and the mean
// of its light's luminance squared, which Keep detail measures a pixel's noise by (still_keep.h). And a
// fourth for Display › Time (path_trace_time.slang): the still's sample timed by the GPU's clock.
//
// View › Display's modes (PathFrame::display, display_modes.h): Clay puts one material on every surface
// a ray meets; Wire mixes the edges of the triangle the camera's ray met into the sample; the views that
// check the scene give the camera's hit a colour (a display value) and trace no further.

#ifndef FV_DLSS_FRAME
#define FV_DLSS_FRAME 0
#endif
#ifndef FV_STILL_GUIDES
#define FV_STILL_GUIDES 0
#endif
#ifndef FV_PIXEL_TIME
#define FV_PIXEL_TIME 0
#endif

#include "alpha_draw.h"
#include "aperture.h"
#include "camera_ray.h"
#include "display_modes.h"
#include "cutout_cell.h"
#include "contribution_roulette.h"
#include "ground.h"
#include "hdr_output.h"  // hdrNeutral: a check's background
#include "shader_io.h"
#include "shadow_ray.h"
#include "sky/sky_trace.h.slang"  // the physical sky: set 2, PathFrame::sky
#include "weather_trace.h.slang"    // the haze, the ground's water, the rain: PathFrame::weather
#include "woven_opacity.h"
#include "world_sea.h"  // a planet's sea and its lakes: what a ray meets of them
#include "nvshaders/bsdf_functions.h.slang"     // bsdfEvaluateAll, bsdfSampleMixture
#include "nvshaders/constants.h.slang"          // DIRAC, M_PI, M_TWO_PI
#include "nvshaders/functions.h.slang"          // getSphericalUv, quatRotate, orthonormalBasis, powerHeuristic
#include "nvshaders/hdr_env_sampling.h.slang"   // environmentSampleCoords
#include "nvshaders/pbr_material_types.h.slang" // defaultPbrMaterial
#include "nvshaders/random.h.slang"             // xxhash32, rand
#include "nvshaders/ray_utils.h.slang"          // pointOffset
#include "nvshaders/sample_blur.h.slang"        // smoothHDRBlur
#include "nvshaders/tonemap_functions.h.slang"  // toLinear

[[vk::binding(0, 0)]] RaytracingAccelerationStructure g_tlas;
[[vk::binding(2, 0)]] Sampler2D                       g_environment;  // alpha: a light sample's pdf
[[vk::binding(3, 0)]] StructuredBuffer<EnvAccel>      g_envTable;
[[vk::binding(0, 1)]] Sampler2D                       g_textures[];  // the scene's (scene_textures.hpp)
[[vk::push_constant]] ConstantBuffer<PathTracePush>   g_push;
#if FV_DLSS_FRAME
[[vk::binding(1, 0)]] [format("rgba16f")] RWTexture2D<float4> g_color;  // the frame's sample
[[vk::binding(4, 0)]] [format("rgba8")] RWTexture2D<float4>   g_diffuseAlbedo;
[[vk::binding(5, 0)]] [format("rgba16f")] RWTexture2D<float4> g_specularAlbedo;
[[vk::binding(6, 0)]] [format("rgba16f")] RWTexture2D<float4> g_normalRoughness;
[[vk::binding(7, 0)]] [format("rg16f")] RWTexture2D<float2>   g_motion;
[[vk::binding(8, 0)]] [format("r32f")] RWTexture2D<float>     g_depth;
#else
[[vk::binding(1, 0)]] [format("rgba32f")] RWTexture2D<float4> g_light;  // scene light, the samples' mean
#endif
#if FV_STILL_GUIDES
// the guides' means over the still's samples, and its light's moments
[[vk::binding(4, 0)]] [format("rgba32f")] RWTexture2D<float4> g_stillDiffuseAlbedo;
[[vk::binding(5, 0)]] [format("rgba32f")] RWTexture2D<float4> g_stillSpecularAlbedo;
[[vk::binding(6, 0)]] [format("rgba32f")] RWTexture2D<float4> g_stillNormalRoughness;
[[vk::binding(7, 0)]] [format("r32f")] RWTexture2D<float>     g_stillMoments;  // the mean of the luminance squared
[[vk::binding(8, 0)]] [format("r32f")] RWTexture2D<float>     g_stillDepth;    // the nearest
#endif

// The camera's jitter: a Gaussian about the pixel's centre, a pixel wide at half its height
// (the old renderer's ANTIALIASING_STANDARD_DEVIATION), every sample weighed the same
static const float kPixelSigma = 0.4246609;
// The smallest uniform the jitter's Box-Muller takes the log of (2^-32), so it stays finite
static const float kMinGaussianUniform = 2.3283064e-10;
// The least cosine to the view's axis a camera ray meets the focus plane at (the old renderer's): one
// running along the plane meets it far out, not at infinity; any ray in the picture is well above it
static const float kLeastFocusCosine = 1e-4;
// Russian roulette (path_roulette.h.slang): from the camera's hit's third bounce on, a path goes on
// with its throughput's brightest channel as its chance, never less than this
static const uint  kRouletteFrom  = 3;
static const float kRouletteFloor = 0.001;
// A path rougher than this before a surface brings that surface indirect light, which the firefly
// clamp limits (DIRECT_PATH_ROUGHNESS)
static const float kDirectPathRoughness = 0.1;
// The sample from which a light sample's shadow ray is rouletted: the pixel's mean so far is then
// what it is small against (the old renderer's SHADOW_ROULETTE_FROM)
static const uint kShadowRouletteFrom = 8;
// A whole sample's brightest channel is brought down to this (gltf_pathtrace.slang's sample cap)
static const float kMaxSampleLight = 60000.0;
// The lowest roughness a microfacet lobe is given, perceptual (nvshaders' MICROFACET_MIN_ROUGHNESS)
static const float kMinRoughness = 0.0014142;
// glTF's index of refraction where a material gives none (KHR_materials_ior's default): 0.04 head-on
static const float kGltfIor = 1.5;
// The second specular lobe's least roughness, perceptual (the old renderer's): a mirror's highlight of
// the sun would be a point no sample finds
static const float kMinSpecular2Roughness = 0.001;
// What the second specular lobe reflects head-on: nvshaders' lobe is glTF's index of 1.5 from air
static const float kSpecular2F0 = 0.04;
// A ray leaves a surface this share of its distance from the origin along its normal (nvshaders'
// offsetRay), and never less than this many scene units' share
static const float kOffsetScale = 1.0 / 65536.0;
static const float kOffsetFloor = 1.0;
// Past anything in a scene, in scene units: how far a ray toward the sky goes
static const float kRayFar = 1e30;
// Every instance's mask bit: the rays here see the whole scene
static const uint kAllInstances = 0xFF;
// The least a ray's slant to a surface counts for in its cone's footprint there (|cos| of its angle to
// the normal): a grazing ray's footprint would be endless, and its texture blurred to one texel
static const float kMinFootprintCos = 1e-3;
// How much of its ray's cone a still's camera hit reads its textures over. The still's samples
// already average the pixel, through their jitter, so a pixel-wide prefilter blurred it twice, and
// the coarser mips' normal maps had lost their relief; the old renderer read every texture at its
// finest level. A quarter keeps that look wherever a texel covers a quarter of a pixel or more, and
// spares the texture cache a far 4K map's every texel. Bounces, which nobody sees sharp, and DLSS
// frames, whose one sample a frame would shimmer, read over the whole cone.
static const float kStillCameraTextureCone = 0.25;
// The least share of a tangent's squared length that must stand across the normal for it to be one
// (the old renderer's): a tangent along the normal, as exporters write for a triangle of one texel,
// leaves nothing to normalize, and the normal map bends about a tangent of the shader's own instead
static const float kMinTangentAcross = 1e-6;
// The largest float below 1: an alpha test's draw stays under it, so a surface of opacity 1 is
// always kept (rand can round up to 1)
static const float kBelowOne = 0.99999994;
// Films a DLSS frame's path crosses (tracePath) before each further one counts as a bounce: the old
// renderer's glass budget, which its films spent. A path through a sheet of glass and back crosses 2.
static const uint kMaxFilmCrossings = 8;
// A DLSS frame's film less opaque than this gives Ray Reconstruction the guides of what is behind it,
// which makes most of the pixel's light, so the network keeps the detail seen through it and moves it
// as that moves (the old renderer's clear glass gets those; its films never did). From this on the
// film's own: the old renderer's guides count an alpha-blend texel as a surface from half opacity.
static const float kGuideBehindBelow = 0.5;
// The least area a triangle's corners span, in world and in texture space: a degenerate triangle
// would divide by zero
static const float kMinTriangleArea = 1e-20;
// The least cosine of a ray's slant to a far cut-out that stretches its footprint there (cutoutAlpha):
// a grazing ray's would be endless, its cells the card's every texel; the old renderer's
static const float kMinCutoutSlantCos = 0.05;
// The least depth in front of a camera a point is projected from, in scene units: a point on the
// camera's plane would divide by zero
static const float kMinViewDepth = 1e-30;
// The pdf a light sample of the environment has toward any direction when it has no image
static const float kUniformSpherePdf = 1.0 / (4.0 * M_PI);
// The most lights a light sample weighs against each other by what they could give the point
// (pickLight), each scored for every sample; past it, one is picked evenly (the old renderer's
// LIGHT_PICK_MAX_LIGHTS)
static const uint kMostLightsWeighed = 64;
// The least squared distance a light's strength is divided by, scene units: a point light at the
// shading point would give it endless light
static const float kMinLightDistance2 = 1e-8;
// The least cosine an emitting triangle is seen at by a light sample, or met at by a ray for its pdf:
// one seen edge-on gives nothing, and would divide by nothing
static const float kMinEmitterCos = 1e-6;
// The share of its distance a shadow ray toward an emitting triangle stops short of it, so it doesn't
// meet the triangle itself (a millimetre at 10 m)
static const float kEmitterShortfall = 1e-4;
// Ray Reconstruction's guides (the old renderer's, after NVIDIA's RR guide): the sky's diffuse albedo
// (0 makes it boil at a silhouette); and a surface whose albedos add up to less than this all but
// black, which the network is then given at least this grey for (dlssEnforceMinAlbedo)
static const float kSkyGuideAlbedo   = 0.5;
static const float kDarkGuideAlbedos = 0.05;
static const float kDarkGuideFloor   = 0.2;
// The share of a pixel's light the air's sun may add at most, unseen, before its shadow ray is traced every
// time (throughAir; the old renderer's ptAerialSunShare)
static const float kAirSunShare = 0.05;
// Where no first hit is, in each coordinate: a point past it is none (the old renderer's)
static const float kNoFirstHit = 1e33;

// What the camera's ray met first, as Ray Reconstruction's guides describe it
struct Guide
{
  float3 diffuseAlbedo;
  float3 specularAlbedo;
  float3 normal;     // world space, facing the eye
  float  roughness;  // perceptual
  float3 point;      // where it was met; or the ray's direction, where nothing was
  bool   hit;
};

// What a ray hit: where, the surface's normals facing the ray, and its material
struct Hit
{
  float3 pos;
  float3 N;   // shading
  float3 Ng;  // geometric
  float3 Ns;  // smooth: the vertices' normal before a map bends it, on Ng's side
  float3 shadowPos;          // where a shadow ray leaves from: the terminator's lifted point (traceNearest)
  float  bumpSlopeVariance;  // the normal map's slopes' variance (bumpShadowing); 0 without one
  float3 baseColor;
  float  metallic;
  float  roughness;  // perceptual
  float  coneWidth;  // the ray's cone's width there, across the ray, scene units: where the next ray's starts
  float  cover;      // a DLSS frame's film (traceNearest): how opaque it is there; 1 on any other surface
  float  specular;       // the dielectric's reflection's weight (KHR_materials_specular's)
  float3 specularColor;  // and colour
  float  ior;            // the dielectric's index of refraction (KHR_materials_ior's)
  float  specular2;           // the second specular lobe's weight (FV_materials_specular2's)
  float  specular2Roughness;  // and its roughness, perceptual
  float3 emission;    // the radiance it gives off toward the ray's origin
  float  emitterPdf;  // the pdf over solid angle a light sample from the ray's origin had of it; 0: none could
  uint   part;          // the part table's entry it met; kNoPart for the ground and a planet's sea, kWaterPart for the ground's water's surface
  uint   water;         // the planet's water's surface it met (world_sea.h's kHitSea, kHitInland); kHitNoWater
  float  waterLevel;    // and that water's level over the sea, metres
  float  triangleSize;  // its triangle's: the side of the square of twice its area, scene units (Display › Density)
  float  wire;          // how much of the pixel its triangle's edges cover (Display › Wire's, else 0)
  float2 uv;            // its texture coordinates there; and the frame the skin's water lies in (waterFrame)
  float3 waterT;
  float3 waterB;
};

// Hit::part's for the ground, which is no part
static const uint kNoPart = 0xFFFFFFFFu;

// The BSDF's material at a hit: nvshaders' metal-roughness, its dielectric weighed and tinted by
// KHR_materials_specular and reflecting by KHR_materials_ior's index from air (the old renderer's
// gltf_material_eval; with no volume yet, every surface is thin: its index is never swapped)
PbrMaterial materialOf(Hit hit)
{
  PbrMaterial mat   = defaultPbrMaterial(hit.baseColor, hit.metallic, max(hit.roughness, kMinRoughness), hit.N, hit.Ng);
  mat.specular      = hit.specular;
  mat.specularColor = hit.specularColor;
  mat.ior1               = 1.0;
  mat.ior2               = hit.ior;
  mat.specular2          = hit.specular2;
  mat.specular2Roughness = hit.specular2Roughness;
  // the relief's own shadow, against the smooth surface's normal (Ns): its measured slopes where known,
  // the shadow-terminator term from the tilt where not
  mat.Ns                = hit.Ns;
  mat.bumpSlopeVariance = hit.bumpSlopeVariance;
  return mat;
}

// How much a dielectric between indices `ior1` and `ior2` reflects head-on (Fresnel's, the old
// renderer's dlssDielectricF0)
float dielectricF0(float ior1, float ior2)
{
  const float r = (ior2 - ior1) / (ior2 + ior1);
  return r * r;
}

// How KHR_texture_transform moves a texture's coordinates before its offset: scaled, then rotated, as
// the old renderer's uvTransform turns them. Its rows are u' and v' by u and v.
float2x2 uvMove(GpuTexture texture)
{
  const float c = cos(texture.rotation), s = sin(texture.rotation);
  return float2x2(c * texture.scale.x, s * texture.scale.y, -s * texture.scale.x, c * texture.scale.y);
}

// A material's texture read at `uv` (moved first, uvMove, then offset), over a footprint `width`
// texture units across (a ray cone's, Akenine-Möller et al. 2019); white where the material has none
float4 readTexture(GpuTexture texture, float2 uv, float width)
{
  if(texture.image == kNoTexture)
    return float4(1.0);
  const float2x2 move  = uvMove(texture);
  const float2   moved = mul(move, uv) + texture.offset;
  // the footprint's two axes, u's and v's, carried through the same move
  const float2 du = float2(move[0].x, move[1].x) * width, dv = float2(move[0].y, move[1].y) * width;
  float4       value = g_textures[NonUniformResourceIndex(texture.image)].SampleGrad(moved, du, dv);
  if(texture.decodeSrgb != 0)
    value.rgb = toLinear(value.rgb);  // after filtering, not before: the best a format without sRGB allows
  return value;
}

float3 vertex3(float* base, uint index)
{
  return float3(base[index * 3], base[index * 3 + 1], base[index * 3 + 2]);
}

// A vertex's colour (GpuPart::colors: 8 bits a channel, red lowest, linear), its rgb
float3 vertexColor(uint* colors, uint index)
{
  const uint c = colors[index];
  return float3(float(c & 0xFFu), float((c >> 8u) & 0xFFu), float((c >> 16u) & 0xFFu)) * (1.0 / 255.0);
}

// Whether part `partIndex` is of a planet's lakes and rivers (GpuWorld::waterMaterial)
bool worldWaterPart(PathFrame frame, uint partIndex)
{
  return frame.world.waterMaterial != kNoWorldMaterial && frame.parts[partIndex].material == frame.world.waterMaterial;
}

// Whether a ray along `direction` meets the water's surface where it meets a lake's or a river's mesh, part
// `partIndex`'s triangle `primitive` placed by `toWorld`, at `at`: no surface where the path is on the side
// it meets already, nor at a wall of the mesh's skirt to a path in the water, nor under the sea
// (worldInlandHit)
InlandHit worldInlandAt(PathFrame frame, uint partIndex, uint primitive, float3x4 toWorld, float3 at, float3 direction)
{
  const GpuPart part = frame.parts[partIndex];
  const uint    first = primitive * 3;
  const float3  p0 = mul(toWorld, float4(vertex3(part.positions, part.indices[first]), 1.0));
  const float3  p1 = mul(toWorld, float4(vertex3(part.positions, part.indices[first + 1]), 1.0));
  const float3  p2 = mul(toWorld, float4(vertex3(part.positions, part.indices[first + 2]), 1.0));
  return worldInlandHit(worldSeaAt(frame.world, 0.0), at, direction, normalize(cross(p1 - p0, p2 - p0)), g_pathWater > 0.0);
}

float maxChannel(float3 c)
{
  return max(c.r, max(c.g, c.b));
}

float3 rand3(inout uint seed)
{
  return float3(rand(seed), rand(seed), rand(seed));
}

// Where a ray leaves a surface at `p` toward the side `n` faces
float3 leaveSurface(float3 p, float3 n)
{
  return p + n * kOffsetScale * max(length(p), kOffsetFloor);
}

// How much of the ground there is at `p`: its share of the fade disk (1 everywhere without one)
float groundShare(PathFrame frame, float3 p)
{
  return groundShare(frame.ground, p.xz);
}

// Where a ray from above the ground meets it before `tMax`, or -1; from below it is never met
float groundCrossing(PathFrame frame, RayDesc ray, float tMax)
{
  return frame.groundColor.w == 0.0 ? -1.0 : groundAlong(frame.ground.x, ray.Origin, ray.Direction, tMax);
}

// --- alpha: the ray queries meet the triangles of a material that isn't opaque as candidates
// (gpu_scene.cpp's geometry flags), which they test here

float2 texCoordOf(GpuPart part, uint index)
{
  return float2(part.texCoords[index * 2], part.texCoords[index * 2 + 1]);
}

#if FV_DLSS_FRAME
// The alpha a far cut-out's map gives a ray whose footprint is `width` scene units across where it
// meets `part`'s `triangle` at `uv` (the old renderer's cutoutCellUv): the texel cutoutCellTexel
// picks for the cell of texels about that wide. The footprint is as the triangle has it: a slanting
// ray's is as wide across and 1 / cos as long, the side of a square of its area; and in texels by the
// map's size and the triangle's texture area over its world area, `toWorld` placing it.
float cutoutAlpha(GpuPart part, GpuTexture texture, uint3 triangle, float2 uv, float3 objectDirection, float3x4 toWorld, float width)
{
  const float2x2 move  = uvMove(texture);
  const float2   t0    = mul(move, texCoordOf(part, triangle.x));
  const float2   d1    = mul(move, texCoordOf(part, triangle.y)) - t0;
  const float2   d2    = mul(move, texCoordOf(part, triangle.z)) - t0;
  const float3   p0    = vertex3(part.positions, triangle.x);
  const float3   e1    = vertex3(part.positions, triangle.y) - p0;
  const float3   e2    = vertex3(part.positions, triangle.z) - p0;
  const float3   n     = cross(e1, e2);
  const float    slant = dot(n, n) > 0.0 ? rsqrt(max(abs(dot(normalize(objectDirection), normalize(n))), kMinCutoutSlantCos)) : 1.0;
  const float3x3 linear    = float3x3(toWorld[0].xyz, toWorld[1].xyz, toWorld[2].xyz);
  const float    worldArea = length(cross(mul(linear, e1), mul(linear, e2)));
  const float    uvArea    = abs(d1.x * d2.y - d1.y * d2.x);
  const float    perUnit   = sqrt(max(uvArea, kMinTriangleArea) / max(worldArea, kMinTriangleArea));  // texture units a scene unit
  uint2          size;
  g_textures[NonUniformResourceIndex(texture.image)].GetDimensions(size.x, size.y);
  const float  texels = width * slant * perUnit * sqrt(float(size.x) * float(size.y));
  const float2 texel  = cutoutCellTexel((mul(move, uv) + texture.offset) * float2(size), texels);
  return g_textures[NonUniformResourceIndex(texture.image)].SampleLevel(texel / float2(size), 0.0).a;
}
#endif

// How opaque part `partIndex`'s triangle `primitive` is at barycentrics `b` (its second and third
// corners'): its base colour's alpha, the texture's at its finest level (a hair card's strands are 0
// or 1 there, where a coarser level blurs them to a haze; the old renderer's getOpacity), against
// its cut-off for a mask, a far one's on a DLSS frame a cell at a time (cutoutAlpha), for a ray whose
// footprint there is `cutoutWidth` across (PathFrame::cutoutCells' ray cones; 0: the texel it hits).
// A weave's is seen along the ray, `objectDirection` in the part's own space (wovenOpacity): about
// the triangle's own normal, as its threads lie in it, its warp along the vertices' tangent.
// `toWorld` places the part.
float opacityAt(PathFrame frame, uint partIndex, uint primitive, float2 b, float3 objectDirection, float3x4 toWorld, float cutoutWidth)
{
  const GpuPart     part     = frame.parts[partIndex];
  const GpuMaterial material = frame.materials[part.material];
  const uint        first    = primitive * 3;
  const uint3       triangle = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
  const float3      bary     = float3(1.0 - b.x - b.y, b.x, b.y);
  float2            uv       = float2(0.0);
  if(part.texCoords != nullptr)
    uv = texCoordOf(part, triangle.x) * bary.x + texCoordOf(part, triangle.y) * bary.y + texCoordOf(part, triangle.z) * bary.z;
  float alpha;
#if FV_DLSS_FRAME
  if(material.alpha == kAlphaMask && cutoutWidth > 0.0 && part.texCoords != nullptr && material.baseColorTexture.image != kNoTexture)
    alpha = cutoutAlpha(part, material.baseColorTexture, triangle, uv, objectDirection, toWorld, cutoutWidth);
  else
#endif
    alpha = readTexture(material.baseColorTexture, uv, 0.0).a;
  alpha = saturate(material.baseColor.a * alpha);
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

// What a DLSS frame's cell hashes are salted by: the draw a cell is kept below (alphaDraw), and the
// one it is a film's below (keptAsFilm). Apart, so the two don't go together: with one draw, the
// cells left to the hash would be those of its higher draws, kept less often than their opacity.
static const uint kKeepSalt = 0;
static const uint kFilmSalt = 1;

// A draw in [0, 1) that cell `b` of a triangle (alphaCell) keeps on every DLSS frame: a hash of the
// instance, so each placement of a mesh cuts its own, the triangle, the cell and `salt`
float cellDraw(uint instance, uint partIndex, uint primitive, float2 b, uint salt)
{
  return alphaDrawOf(xxhash32(uint3(xxhash32(uint3(instance, partIndex, primitive)), alphaCell(b.x, b.y), salt)));
}

// What a path's alpha test keeps a hit below, in [0, 1). A still's samples draw it at random, and
// average to the opacity. A DLSS frame hashes the place on the triangle instead (the old renderer's
// alphaHashU: the instance, so each placement of a mesh cuts its own, the triangle, and the cell the
// hit is in, alpha_draw.h), so the network sees the same layer from one frame to the next rather than
// one it can't settle.
float alphaDraw(uint instance, uint partIndex, uint primitive, float2 b, inout uint seed)
{
#if FV_DLSS_FRAME
  return cellDraw(instance, partIndex, primitive, b, kKeepSalt);
#else
  return min(rand(seed), kBelowOne);
#endif
}

#if FV_DLSS_FRAME
// The longer side of a cell of triangle `primitive`'s (alphaCell), in scene units: its two edges from
// its first corner, as `toWorld` places them, cut into kAlphaHashCells each
float alphaCellWidth(PathFrame frame, uint partIndex, uint primitive, float3x4 toWorld)
{
  const GpuPart  part   = frame.parts[partIndex];
  const uint     first  = primitive * 3;
  const float3   p0     = vertex3(part.positions, part.indices[first]);
  const float3x3 linear = float3x3(toWorld[0].xyz, toWorld[1].xyz, toWorld[2].xyz);
  const float3   e1     = mul(linear, vertex3(part.positions, part.indices[first + 1]) - p0);
  const float3   e2     = mul(linear, vertex3(part.positions, part.indices[first + 2]) - p0);
  return sqrt(max(dot(e1, e1), dot(e2, e2))) / float(kAlphaHashCells);
}

// Whether a DLSS frame keeps a partly open texel whatever its cell's hash, for the path to cross by
// its open share (tracePath): its material's a film (fvFilm), or its triangle's cells are wide
// enough to show where the ray's cone is `coneWidth` across (filmChance; a cell drawn between). The
// old renderer's opacityFilmKept took only the tagged films, and a sheet nobody tagged showed its
// cells as blocks of it beside blocks of what's behind. Same inputs, same answer: traceNearest asks
// again of the hit it committed.
bool keptAsFilm(PathFrame frame, uint instance, uint partIndex, uint primitive, float2 b, float3x4 toWorld, float coneWidth)
{
  if(frame.materials[frame.parts[partIndex].material].film != 0)
    return true;
  const float chance = filmChance(alphaCellWidth(frame, partIndex, primitive, toWorld), coneWidth);
  return chance >= 1.0 || (chance > 0.0 && cellDraw(instance, partIndex, primitive, b, kFilmSalt) < chance);
}
#endif

// The nearest surface along `ray`: the scene's, or the ground's when it comes first and its fade keeps
// it (a random draw where the fade is partial). The ray's cone is `coneWidth` across where it starts,
// and widens by the frame's pixel angle: its textures are read over `textureCone` of it (a share; a
// still's camera hit, kStillCameraTextureCone). A surface that isn't
// opaque is kept by its opacity there (alphaDraw), and the ray goes on through it otherwise; on a
// DLSS frame a film's partly open texel is kept whatever the draw, for the path to cross by its open
// share (keptAsFilm, tracePath: the network then sees the film every frame, not the hash's cells
// where they would show). A still's samples draw a film's texels as any other's. False when the ray
// escapes.
bool traceNearest(PathFrame frame, RayDesc ray, float coneWidth, float textureCone, inout uint seed, out Hit hit)
{
  hit               = {};
  hit.cover         = 1.0;
  hit.specular      = 1.0;  // glTF's own reflection, as the ground has it
  hit.specularColor = float3(1.0);
  hit.ior           = kGltfIor;
  RayQuery<RAY_FLAG_NONE> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kAllInstances, ray);
  while(query.Proceed())
  {
    const uint   instance  = query.CandidateInstanceIndex();
    const uint   partIndex = query.CandidateInstanceID() + query.CandidateGeometryIndex();
    const uint   primitive = query.CandidatePrimitiveIndex();
    const float2   b         = query.CandidateTriangleBarycentrics();
    const float3x4 toWorld   = query.CandidateObjectToWorld3x4();
    const float    cone      = coneWidth + frame.pixelAngle * query.CandidateTriangleRayT();
    const float    opacity   = opacityAt(frame, partIndex, primitive, b, query.CandidateObjectRayDirection(), toWorld, cone * frame.cutoutCells);
    bool           keep      = opacity >= 1.0;
    if(!keep && opacity > 0.0)
    {
#if FV_DLSS_FRAME
      keep = keptAsFilm(frame, instance, partIndex, primitive, b, toWorld, cone);
#endif
      keep = keep || alphaDraw(instance, partIndex, primitive, b, seed) < opacity;
    }
    // a planet's lake or river: no opacity of its own (a shadow ray passes it), but its surface where it is one
    if(!keep && worldWaterPart(frame, partIndex))
      keep = !worldInlandAt(frame, partIndex, primitive, toWorld, ray.Origin + ray.Direction * query.CandidateTriangleRayT(), ray.Direction).passed;
    if(keep)
      query.CommitNonOpaqueTriangleHit();
  }
  const bool  sceneHit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  const float tScene   = sceneHit ? query.CommittedRayT() : ray.TMax;

  const float tGround = groundCrossing(frame, ray, sceneHit ? tScene * (1.0 - kGroundMargin) : tScene);
  // the body of water's surface over the floor: met before the floor and the scene, it is the hit
  if(waterHit(frame, ray, tGround >= 0.0 ? tGround : tScene, coneWidth, hit))
    return true;
  if(tGround >= 0.0)
  {
    float3      at    = ray.Origin + ray.Direction * tGround;
    const float share = groundShare(frame, at);
#if FV_DLSS_FRAME
    // kept as a film is (hit.cover), for the path to cross by its open share: the network sees the same
    // layer every frame, where a draw made the fade's edge boil (old and new alike, until now)
    const bool kept = share > 0.0;
#else
    const bool kept = share >= 1.0 || rand(seed) < share;
#endif
    if(kept)
    {
      at.y          = frame.ground.x;
      hit.part      = kNoPart;
      hit.pos       = at;
      hit.N         = float3(0.0, 1.0, 0.0);
      hit.Ng        = hit.N;
      hit.Ns        = hit.N;
      hit.shadowPos = at;
#if FV_DLSS_FRAME
      hit.cover = share;
#endif
      hit.baseColor = frame.groundColor.rgb;
      hit.metallic  = 0.0;
      hit.roughness = frame.groundRoughness;
      hit.coneWidth = coneWidth + frame.pixelAngle * tGround;
      return true;
    }
  }
  // a planet's sea: where the ray crosses its sphere first, its surface (not in a lake, where the sphere runs
  // on under the lake's bed and is no surface)
  if(worldHasSea(frame.world) && g_pathWater <= 0.0)
  {
    const Sea         sea      = worldSeaAt(frame.world, 0.0);
    const SeaCrossing crossing = seaCrossing(sea, ray.Origin, ray.Direction, tScene);
    if(crossing.t >= 0.0)
    {
      const float3 at = ray.Origin + ray.Direction * crossing.t;
      float3       up = seaUp(sea, at);
      if(dot(up, ray.Direction) > 0.0)
        up = -up;
      hit.part       = kNoPart;
      hit.water      = kHitSea;
      hit.waterLevel = 0.0;
      hit.pos        = at;
      hit.N          = up;
      hit.Ng         = up;
      hit.Ns         = up;
      hit.shadowPos  = at;
      hit.baseColor  = float3(0.0);  // clear: all it reflects is its surface's
      hit.metallic   = 0.0;
      hit.roughness  = kMinRoughness;
      hit.ior        = kWaterIor;
      hit.coneWidth  = coneWidth + frame.pixelAngle * crossing.t;
      return true;
    }
  }
  if(!sceneHit)
    return false;

  // the part table is laid out BLAS by BLAS: the instance's custom index is its BLAS's first entry
  const uint     partIndex = query.CommittedInstanceID() + query.CommittedGeometryIndex();
  const GpuPart  part      = frame.parts[partIndex];
  const uint     first    = query.CommittedPrimitiveIndex() * 3;
  const uint3    triangle = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
  const float2   b        = query.CommittedTriangleBarycentrics();
  const float3   bary     = float3(1.0 - b.x - b.y, b.x, b.y);
  const float3x4 toWorld  = query.CommittedObjectToWorld3x4();
  const float3   p0       = mul(toWorld, float4(vertex3(part.positions, triangle.x), 1.0));
  const float3   p1       = mul(toWorld, float4(vertex3(part.positions, triangle.y), 1.0));
  const float3   p2       = mul(toWorld, float4(vertex3(part.positions, triangle.z), 1.0));
  hit.pos                 = p0 * bary.x + p1 * bary.y + p2 * bary.z;
  hit.Ng                  = normalize(cross(p1 - p0, p2 - p0));
  hit.N                   = hit.Ng;
  hit.part                = partIndex;
  const float twiceArea   = length(cross(p1 - p0, p2 - p0));
  hit.triangleSize        = sqrt(twiceArea);
  if(part.normals != nullptr)
  {
    const float3 normal = vertex3(part.normals, triangle.x) * bary.x + vertex3(part.normals, triangle.y) * bary.y
                          + vertex3(part.normals, triangle.z) * bary.z;
    // a normal goes to the world by the inverse transpose: row vector times world-to-object's 3x3
    const float3x4 toObject      = query.CommittedWorldToObject3x4();
    const float3x3 inverseLinear = float3x3(toObject[0].xyz, toObject[1].xyz, toObject[2].xyz);
    hit.N                        = normalize(mul(normal, inverseLinear));
  }
  // the frame a normal map bends the normal in, as the old renderer's getHitState makes it: the
  // vertices' tangent turned as the surface is and made perpendicular to the normal, the bitangent
  // the cross product on its handedness's side (a mirroring placement turns that product over, which
  // its determinant's sign undoes); a tangent of its own where there is none
  const GpuMaterial material = frame.materials[part.material];
  const bool        mapped   = material.normalTexture.image != kNoTexture;
  float3            T = float3(0.0), B = float3(0.0);
  if(mapped)
  {
    float3 tangent = makeFastTangent(hit.N).xyz;
    float  hand    = 1.0;
    if(part.tangents != nullptr)
    {
      const float3x3 linear = float3x3(toWorld[0].xyz, toWorld[1].xyz, toWorld[2].xyz);
      const float4   t0     = part.tangents[triangle.x];
      tangent = mul(linear, (t0 * bary.x + part.tangents[triangle.y] * bary.y + part.tangents[triangle.z] * bary.z).xyz);
      hand    = (t0.w < 0.0 ? -1.0 : 1.0) * (determinant(linear) < 0.0 ? -1.0 : 1.0);
    }
    else if(part.texCoords != nullptr)
    {
      // a part without tangents (a DAZ mesh's, subdivided and posed as it is drawn): its triangle's
      // own along u, as scene::tangentsOf adds a vertex's up from the triangles round it, here in the
      // world, so a mirroring placement's turn is in its corners already
      const float2 uv0 = texCoordOf(part, triangle.x), duv1 = texCoordOf(part, triangle.y) - uv0;
      const float2 duv2 = texCoordOf(part, triangle.z) - uv0;
      const float  area = duv1.x * duv2.y - duv2.x * duv1.y;
      const float  f    = area != 0.0 ? 1.0 / area : 1.0;  // tangentsOf's, for a triangle of no texture area
      tangent           = f * (duv2.y * (p1 - p0) - duv1.y * (p2 - p0));
      const float3 bitangent = f * (duv2.x * (p1 - p0) - duv1.x * (p2 - p0));
      hand                   = dot(cross(tangent, bitangent), hit.N) > 0.0 ? 1.0 : -1.0;
    }
    const float3 across  = tangent - hit.N * dot(hit.N, tangent);
    const float  across2 = dot(across, across);
    T = across2 > kMinTangentAcross * dot(tangent, tangent) ? across * rsqrt(across2) : makeFastTangent(hit.N).xyz;
    B = cross(hit.N, T) * hand;
  }
  // the side facing the ray is the one lit: the face's normal turned toward it, and the shading normal
  // to the face's side (each by its own facing: a mirrored part's winding disagrees with its normals),
  // its frame with it
  const float3 wound = hit.Ng;  // the side its winding faces: an emitter's front
  if(dot(hit.Ng, ray.Direction) > 0.0)
    hit.Ng = -hit.Ng;
  const float side = dot(hit.N, hit.Ng) < 0.0 ? -1.0 : 1.0;
  hit.N *= side;
  T *= side;
  B *= side;
  // the smooth normal, before a map bends it; and where a shadow ray leaves from (Hanika 2021,
  // "Hacking the Shadow Terminator"; the old renderer's shadowPos): the point lifted to where the
  // vertices' normals, turned to the side the ray came from, would have the surface, so a coarse mesh
  // shaded smooth isn't lit in hard steps along its terminator
  hit.Ns        = hit.N;
  hit.shadowPos = hit.pos;
  if(part.normals != nullptr)
  {
    const float3 o0 = vertex3(part.positions, triangle.x), o1 = vertex3(part.positions, triangle.y);
    const float3 o2     = vertex3(part.positions, triangle.z);
    const float3 lifted = pointOffset(o0 * bary.x + o1 * bary.y + o2 * bary.z, o0, o1, o2, vertex3(part.normals, triangle.x) * side,
                                      vertex3(part.normals, triangle.y) * side, vertex3(part.normals, triangle.z) * side, bary);
    hit.shadowPos       = mul(toWorld, float4(lifted, 1.0));
  }

  // the cone's footprint here: its width, stretched along the surface by the ray's slant, in scene
  // units; and in texture units by the triangle's texture area over its world area. Only the width
  // goes on to the next ray (the paper's; the old renderer carried the stretched footprint, which
  // blurred what a grazing bounce sees up to 1 / kMinFootprintCos times)
  hit.coneWidth         = coneWidth + frame.pixelAngle * tScene;
  const float footprint = hit.coneWidth / max(abs(dot(hit.Ng, ray.Direction)), kMinFootprintCos);
  // Display › Wire: the triangle's edges where they are within a few of the cone's widths, as the old
  // renderer drew them (computeMeshWireframe)
  if(frame.display == kDisplayWire)
  {
    const float3 sides = float3(length(p2 - p1), length(p0 - p2), length(p1 - p0));
    hit.wire           = wireCover(bary, wireDeltas(sides, twiceArea, footprint));
  }
  float2 uv = float2(0.0);
  float  texelsPerUnit = 0.0;  // texture units a scene unit: 0 without texture coordinates, read at their corner
  if(part.texCoords != nullptr)
  {
    const float2 t0 = float2(part.texCoords[triangle.x * 2], part.texCoords[triangle.x * 2 + 1]);
    const float2 t1 = float2(part.texCoords[triangle.y * 2], part.texCoords[triangle.y * 2 + 1]);
    const float2 t2 = float2(part.texCoords[triangle.z * 2], part.texCoords[triangle.z * 2 + 1]);
    uv                    = t0 * bary.x + t1 * bary.y + t2 * bary.z;
    if((waterGridOf(frame, part.material).flags & kWaterTakes) != 0)
      waterFrame(p0, p1, p2, t0, t1, t2, hit.waterT, hit.waterB);  // the skin's water lies in it
    const float2 e1 = t1 - t0, e2 = t2 - t0;
    const float  uvArea   = abs(e1.x * e2.y - e1.y * e2.x);
    const float  posArea  = length(cross(p1 - p0, p2 - p0));
    texelsPerUnit         = sqrt(max(uvArea, kMinTriangleArea) / max(posArea, kMinTriangleArea));
  }
  const float width = footprint * texelsPerUnit * textureCone;
  hit.uv            = uv;

#if FV_DLSS_FRAME
  // a partly open texel the candidate loop kept as a film's (opaque geometry is committed without
  // passing through it, so it is asked again here; a mask's kept texel is whole)
  if(material.alpha == kAlphaBlend)
  {
    const uint  primitive = query.CommittedPrimitiveIndex();
    const float opacity   = opacityAt(frame, partIndex, primitive, b, query.CommittedObjectRayDirection(), toWorld,
                                      hit.coneWidth * frame.cutoutCells);
    if(opacity < 1.0 && keptAsFilm(frame, query.CommittedInstanceIndex(), partIndex, primitive, b, toWorld, hit.coneWidth))
      hit.cover = opacity;
  }
#endif
  const float4 base = readTexture(material.baseColorTexture, uv, width);
  const float4 mr   = readTexture(material.metallicRoughnessTexture, uv, width);
  hit.baseColor     = material.baseColor.rgb * base.rgb;
  if(part.colors != nullptr)
    hit.baseColor *= vertexColor(part.colors, triangle.x) * bary.x + vertexColor(part.colors, triangle.y) * bary.y
                     + vertexColor(part.colors, triangle.z) * bary.z;
  hit.metallic      = material.metallic * mr.b;
  hit.roughness     = material.roughness * mr.g;
  hit.specular      = material.specularColor.w * readTexture(material.specularTexture, uv, width).a;
  hit.specularColor = material.specularColor.rgb * readTexture(material.specularColorTexture, uv, width).rgb;
  hit.ior           = material.ior;
  hit.specular2     = material.specular2 * readTexture(material.specular2Texture, uv, width).r;
  hit.specular2Roughness =
      max(material.specular2Roughness * readTexture(material.specular2RoughnessTexture, uv, width).g, kMinSpecular2Roughness);
  if(mapped)
  {
    hit.bumpSlopeVariance = material.normalSlopeVariance;
    // x and y from -1 to 1, z made from them where the image has none; x and y scaled after
    float3 bend = readTexture(material.normalTexture, uv, width).xyz * 2.0 - 1.0;
    if(material.normalTexture.twoChannels != 0)
      bend.z = sqrt(saturate(1.0 - bend.x * bend.x - bend.y * bend.y));
    bend.xy *= material.normalScale;
    hit.N = normalize(T * bend.x + B * bend.y + hit.N * bend.z);
  }
  // a planet's lake or river (the candidate loop kept it as the water's surface): the water's surface there,
  // level, at its own level over the sea
  if(worldWaterPart(frame, partIndex))
  {
    const InlandHit inland = worldInlandAt(frame, partIndex, query.CommittedPrimitiveIndex(), toWorld, hit.pos, ray.Direction);
    hit.water              = kHitInland;
    hit.cover              = 1.0;  // a surface, not the film its opacity would make it
    hit.waterLevel         = max(seaHeight(worldSeaAt(frame.world, 0.0), hit.pos), 0.0);
    hit.N                  = inland.normal;
    hit.Ng                 = inland.normal;
    hit.Ns                 = inland.normal;
    hit.shadowPos          = hit.pos;
    hit.baseColor          = float3(0.0);
    hit.metallic           = 0.0;
    hit.roughness          = kMinRoughness;
    hit.ior                = kWaterIor;
    return true;
  }
  // what it gives off toward the ray: off its front alone for an emitter so made (the side its
  // winding faces, as the emitters' table has it); and the pdf a light sample from the ray's origin
  // had of the point, from its triangle's share of the table's power
  if(maxChannel(material.emissive.rgb) > 0.0 && (material.emissive.w == 0.0 || dot(wound, ray.Direction) < 0.0))
  {
    hit.emission         = material.emissive.rgb * readTexture(material.emissiveTexture, uv, width).rgb;
    const uint  base     = frame.emitterCount > 0 ? frame.instanceEmitters[query.CommittedInstanceIndex()] : kNoEmitter;
    const float cosLight = abs(dot(wound, ray.Direction));
    if(base != kNoEmitter && cosLight >= kMinEmitterCos)
    {
      const GpuEmitter emitter = frame.emitters[base + part.emitterOffset + query.CommittedPrimitiveIndex()];
      hit.emitterPdf           = emitter.p1.w * tScene * tScene / cosLight;
    }
  }
  return true;
}

// Whether a shadow ray from `origin` toward `direction` reaches the sky: how much of the light comes
// through, the ground letting through what its fade leaves of it where it is crossed. A surface that
// isn't opaque lets through what its opacity leaves, exactly (the old renderer's shadowCrossSurface:
// a draw made lash and hair-card shadows noisy), rouletted below kShadowRouletteBelow. The ray's cone
// is `coneWidth` across where it starts, the path's there: a far cut-out's cells (opacityAt). It goes
// `tMax` far: to the light, or kRayFar for the sky's.
float visibility(PathFrame frame, float3 origin, float3 direction, float tMax, float coneWidth, inout uint seed)
{
  RayDesc ray   = {};
  ray.Origin    = origin;
  ray.Direction = direction;
  ray.TMin      = 0.0;
  ray.TMax      = tMax;
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, frame.world.shadowMask, ray);  // (a planet's grass only when asked)
  float through = 1.0;
  while(query.Proceed())
  {
    const float cone = coneWidth + frame.pixelAngle * query.CandidateTriangleRayT();
    through *= 1.0 - opacityAt(frame, query.CandidateInstanceID() + query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
                               query.CandidateTriangleBarycentrics(), query.CandidateObjectRayDirection(),
                               query.CandidateObjectToWorld3x4(), cone * frame.cutoutCells);
    if(through < kShadowRouletteBelow)
    {
      through = shadowRoulette(through, rand(seed));
      if(through <= 0.0)
        return 0.0;
    }
  }
  if(query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    return 0.0;
  // (the shadow catcher is no surface: it shows the shadows of what stands over it)
  const float tGround = groundIsCatcher(frame) ? -1.0 : groundCrossing(frame, ray, ray.TMax);
  return through * (tGround >= 0.0 ? 1.0 - groundShare(frame, origin + direction * tGround) : 1.0);
}

// --- the environment

bool environmentHasImage(PathFrame frame)
{
  return frame.envColor.w != 0.0;
}

// Whether the environment gives any light to sample
bool environmentLights(PathFrame frame)
{
  return frame.envIntensity > 0.0 && (environmentHasImage(frame) || maxChannel(frame.envColor.rgb) > 0.0);
}

// The texel of the environment's image a direction in its own frame lies in
uint2 environmentTexel(float2 uv)
{
  uint2 size;
  g_environment.GetDimensions(size.x, size.y);
  return min(uint2(uv * float2(size)), size - 1);
}

// The environment's light from `direction`: its sharp image, what lights the scene and what
// reflections see
float3 environmentLight(PathFrame frame, float3 direction)
{
  if(!environmentHasImage(frame))
    return frame.envColor.rgb * frame.envIntensity;
  const float2 uv = getSphericalUv(quatRotateInverse(frame.envRotation, direction));
  return g_environment.SampleLevel(uv, 0.0).rgb * frame.envColor.rgb * frame.envIntensity;
}

// The pdf over solid angle a light sample of the environment has toward `direction`: the texel's
// own, as it is sampled (not filtered between texels)
float environmentPdf(PathFrame frame, float3 direction)
{
  if(!environmentHasImage(frame))
    return kUniformSpherePdf;
  const float2 uv = getSphericalUv(quatRotateInverse(frame.envRotation, direction));
  return g_environment.Load(int3(environmentTexel(uv), 0)).a;
}

// A light sample of the environment: a texel picked by the alias table, a direction in it
float3 sampleEnvironment(PathFrame frame, float3 xi, out float3 toLight, out float pdf)
{
  if(!environmentHasImage(frame))
  {
    const float y = 1.0 - 2.0 * xi.x, r = sqrt(max(0.0, 1.0 - y * y)), phi = M_TWO_PI * xi.y;
    toLight       = float3(r * cos(phi), y, r * sin(phi));
    pdf           = kUniformSpherePdf;
    return frame.envColor.rgb * frame.envIntensity;
  }
  uint2 size;
  g_environment.GetDimensions(size.x, size.y);
  float3       local;
  // the physical sky's field is drawn by its sums (sky_trace.h.slang), any other image by its alias table
  const float2 uv = frame.sky != nullptr ? sampleSkyField(frame.sky, xi, local) : environmentSampleCoords(g_envTable, xi, size.x, size.y, local);
  toLight         = quatRotate(frame.envRotation, local);
  pdf             = g_environment.Load(int3(environmentTexel(uv), 0)).a;
  return g_environment.SampleLevel(uv, 0.0).rgb * frame.envColor.rgb * frame.envIntensity;
}

// What the camera sees where nothing is hit
float3 background(PathFrame frame, float3 direction, out float starShare)
{
  starShare = 0.0;
  if(frame.backgroundColor.w != 0.0)
    return frame.backgroundColor.rgb;
  // the physical sky as the camera sees it, sharp: its clouds, the night, the moon and the sun's disk
  if(frame.sky != nullptr && frame.envBlur <= 0.0)
    return skySeen(frame.sky, direction, frame.pixelAngle, true, true, starShare) * frame.envColor.rgb * frame.envIntensity;
  if(!environmentHasImage(frame) || frame.envBlur <= 0.0)
    return environmentLight(frame, direction);
  const float2 uv = getSphericalUv(quatRotateInverse(frame.envRotation, direction));
  return smoothHDRBlur(g_environment, uv, frame.envBlur).rgb * frame.envColor.rgb * frame.envIntensity;
}
float3 background(PathFrame frame, float3 direction)
{
  float starShare;
  return background(frame, direction, starShare);
}

// --- the sun: a disk of radiance E / (2 pi (1 - cos h)) for an irradiance E facing it and a half
// angle h, sampled uniformly over its cone (nvshaders' light_contrib.h.slang); a point without softness

bool sunOn(PathFrame frame)
{
  return frame.sunIrradiance.w != 0.0 && maxChannel(frame.sunIrradiance.rgb) > 0.0;
}

// A direction drawn evenly over the cone about `centre` whose half angle has `oneMinusCos` (more
// than 0): its pdf is 1 / (2 pi oneMinusCos)
float3 coneDirection(float3 centre, float oneMinusCos, float2 xi)
{
  const float u        = xi.x * oneMinusCos;  // 1 - cos of the sample's angle from the centre
  const float cosTheta = 1.0 - u;
  const float sinTheta = sqrt(max(0.0, u * (2.0 - u)));
  const float phi      = M_TWO_PI * xi.y;
  float3      tangent, bitangent;
  orthonormalBasis(centre, tangent, bitangent);
  return normalize((tangent * cos(phi) + bitangent * sin(phi)) * sinTheta + centre * cosTheta);
}

// The sun's irradiance on a surface facing it: the frame's, times the physical sky's disk through the air
// under it (the frame's is then its strength, the environment's intensity and the mix)
float3 sunIrradiance(PathFrame frame)
{
  return frame.sky != nullptr ? frame.sunIrradiance.rgb * skyLightIrradiance(frame.sky) : frame.sunIrradiance.rgb;
}

// The share of the sun's light the physical sky's clouds let through to `p`; 1 under any other sky
float sunShareAt(PathFrame frame, float3 p)
{
  return frame.sky != nullptr ? cloudSunShare(frame.sky, p, frame.toSun.xyz) : 1.0;
}

// The sun's radiance (its irradiance for a point) and a direction in its disk, its pdf DIRAC for a point
float3 sampleSun(PathFrame frame, float2 xi, out float3 toLight, out float pdf)
{
  const float  oneMinusCos = frame.toSun.w;
  const float3 centre      = frame.toSun.xyz;
  if(oneMinusCos <= 0.0)
  {
    toLight = centre;
    pdf     = DIRAC;
    return sunIrradiance(frame);
  }
  toLight = coneDirection(centre, oneMinusCos, xi);
  pdf     = 1.0 / (M_TWO_PI * oneMinusCos);
  return sunIrradiance(frame) * pdf;
}

// Whether `direction` lies in the sun's disk: 1 - cos of its angle from the centre, as half the
// squared distance between them (exact for a small disk), within the disk's
bool inSun(PathFrame frame, float3 direction)
{
  const float3 apart = direction - frame.toSun.xyz;
  return frame.toSun.w > 0.0 && 0.5 * dot(apart, apart) <= frame.toSun.w;
}

// --- the scene's lights (scene::Light): a point or a spot, a sphere that lights as a point of its
// intensity would from afar, sampled evenly over the cone it fills from the shading point; a
// directional light, a disk sampled as the sun's (nvshaders' singleLightContribution, the old
// renderer's). No ray meets one, so a light sample alone finds it, weighed against nothing.

// glTF's spot falloff along `fromLight` (KHR_lights_punctual; nvshaders' getSpotAttenuation): whole
// within the inner cone, the square of its cosine's share between the cones after, nothing past the
// outer; 1 for a light that isn't a spot
float spotFalloff(GpuLight light, float3 fromLight)
{
  if(light.type != kLightSpot)
    return 1.0;
  const float c = dot(light.direction.xyz, fromLight);
  if(c <= light.cosOuter)
    return 0.0;
  if(c >= light.cosInner)
    return 1.0;
  const float share = (c - light.cosOuter) / (light.cosInner - light.cosOuter);
  return share * share;
}

// A light's photometric web along `fromLight` (scene::LightProfile, an IES file's: EXT_lights_ies, a DAZ
// light's Light Profile), the angle from its axis read between its samples linearly (the old renderer's
// sampleIesProfile); 1 for a light without one
float profileFalloff(float* profiles, GpuLight light, float3 fromLight)
{
  if(light.profile == kNoProfile || profiles == nullptr)
    return 1.0;
  const float degrees = acos(clamp(dot(light.direction.xyz, fromLight), -1.0, 1.0)) * (180.0 / M_PI);
  const float place   = degrees * float(kProfileSamples - 1) / 180.0;
  const uint  below   = min(uint(place), kProfileSamples - 1);
  const uint  above   = min(below + 1, kProfileSamples - 1);
  return lerp(profiles[light.profile + below], profiles[light.profile + above], place - float(below));
}

// How much of a point's or a spot's intensity goes along `fromLight`: its spot's falloff and its
// photometric web's
float lightShape(float* profiles, GpuLight light, float3 fromLight)
{
  return spotFalloff(light, fromLight) * profileFalloff(profiles, light, fromLight);
}

// What `light` could give a surface at `pos` whose smooth normal is `normal`: its strength there (no
// nearer than its sphere's radius), its spot's falloff, and its slant to the surface, nothing where it
// is wholly under the surface's horizon. What the pick between lights goes by (the old renderer's
// punctualLightPickEstimate, plainer): more than 0 wherever the light's sample could be.
float lightEstimate(float* profiles, GpuLight light, float3 pos, float3 normal)
{
  const float strength = maxChannel(light.intensity.rgb);
  if(light.type == kLightDirectional)
  {
    const float oneMinusCos = light.direction.w;
    const float sinRadius   = sqrt(max(0.0, oneMinusCos * (2.0 - oneMinusCos)));  // of the disk's angular radius
    return strength * saturate(dot(normal, -light.direction.xyz) + sinRadius);
  }
  const float3 offset = light.position.xyz - pos;
  const float  d2     = dot(offset, offset);
  const float  r      = light.position.w;
  if(d2 <= r * r)
    return strength / max(r * r, kMinLightDistance2);  // in its sphere: lit from every side
  const float  d   = sqrt(d2);
  const float3 dir = offset / d;
  return strength * lightShape(profiles, light, -dir) * saturate(dot(normal, dir) + r / d) / max(d2, kMinLightDistance2);
}

// One of the scene's lights for a light sample at `pos` (smooth normal `normal`), drawn by `u`: up to
// kMostLightsWeighed, each by its estimate's share; past that, evenly. -1 where none could light it;
// `chance` the one picked's.
int pickLight(PathFrame frame, float3 pos, float3 normal, float u, out float chance)
{
  chance       = 0.0;
  const uint n = frame.lightCount;
  if(n == 0)
    return -1;
  if(n > kMostLightsWeighed)
  {
    chance = 1.0 / float(n);
    return int(min(uint(u * float(n)), n - 1));
  }
  // one pass, each light scored once (weighted reservoir sampling): a light takes the pick by its share
  // of the estimates so far, the draw stretched over what is left of it, so the one draw serves them all
  u              = min(u, kBelowOne);
  float total    = 0.0;
  float estimate = 0.0;
  int   picked   = -1;
  for(uint i = 0; i < n; ++i)
  {
    const float e = lightEstimate(frame.lightProfiles, frame.lights[i], pos, normal);
    if(!(e > 0.0))
      continue;
    total += e;
    const float share = e / total;
    if(u < share)
    {
      picked   = int(i);
      estimate = e;
      u        = min(u / share, kBelowOne);
    }
    else
      u = min((u - share) / (1.0 - share), kBelowOne);
  }
  if(picked < 0)
    return -1;
  chance = estimate / total;
  return picked;
}

// A light sample of `light` from `pos`: its radiance (a point's or a sharp directional light's
// irradiance), a direction toward it, that direction's pdf (DIRAC for those two), and how far its
// shadow ray goes to reach it
float3 sampleLight(float* profiles, GpuLight light, float3 pos, float2 xi, out float3 toLight, out float pdf, out float tMax)
{
  toLight = float3(0.0, 1.0, 0.0);
  pdf     = 0.0;
  tMax    = kRayFar;
  if(light.type == kLightDirectional)
  {
    const float3 centre      = -light.direction.xyz;
    const float  oneMinusCos = light.direction.w;
    if(oneMinusCos <= 0.0)
    {
      toLight = centre;
      pdf     = DIRAC;
      return light.intensity.rgb;
    }
    toLight = coneDirection(centre, oneMinusCos, xi);
    pdf     = 1.0 / (M_TWO_PI * oneMinusCos);
    return light.intensity.rgb * pdf;  // a disk of that irradiance facing it
  }
  const float3 offset = light.position.xyz - pos;
  const float  d      = length(offset);
  if(!(d > 0.0))
    return float3(0.0);
  const float3 centre  = offset / d;
  const float  falloff = lightShape(profiles, light, -centre);
  if(falloff <= 0.0)
    return float3(0.0);
  const float r = light.position.w;
  if(r <= 0.0)
  {
    toLight = centre;
    pdf     = DIRAC;
    tMax    = d;
    return light.intensity.rgb * falloff / max(d * d, kMinLightDistance2);
  }
  // the cone the sphere fills, sin = r / d, its 1 - cos without the cancellation; from in it, the
  // hemisphere toward its centre
  const float sin2        = min(r * r / (d * d), 1.0);
  const float oneMinusCos = sin2 / (1.0 + sqrt(1.0 - sin2));
  toLight                 = coneDirection(centre, oneMinusCos, xi);
  pdf                     = 1.0 / (M_TWO_PI * oneMinusCos);
  // as far as the sphere, along the sample
  const float along = d * dot(toLight, centre);
  tMax              = max(along - sqrt(max(r * r - (d * d - along * along), 0.0)), 0.0);
  return light.intensity.rgb * falloff / (M_PI * r * r);  // the sphere's radiance: from afar, its intensity
}

// --- the emitting triangles (scene_lights.hpp): a light sample draws one by its power, then a point
// on it evenly; a ray that meets one sees what it gives off too (traceNearest), the two weighed
// against each other by the power heuristic

// An emitter drawn from the table by `u`, in one step (Vose's alias method): a bin, kept or its alias
uint drawEmitter(PathFrame frame, float u)
{
  const uint       n      = frame.emitterCount;
  const float      scaled = u * float(n);
  const uint       bin    = min(uint(scaled), n - 1);
  const GpuEmitter e      = frame.emitters[bin];
  return scaled - float(bin) < e.p0.w ? bin : e.alias;
}

// A light sample of the emitting triangles from `pos`: what the point drawn gives off toward `pos`, the
// direction toward it, its pdf over solid angle, and how far the shadow ray goes (short of it)
float3 sampleEmitter(PathFrame frame, float3 pos, float3 xi, out float3 toLight, out float pdf, out float tMax)
{
  toLight                 = float3(0.0, 1.0, 0.0);
  pdf                     = 0.0;
  tMax                    = 0.0;
  const GpuEmitter e      = frame.emitters[drawEmitter(frame, xi.x)];
  const float      s      = sqrt(xi.y);
  const float3     bary   = float3(s * (1.0 - xi.z), 1.0 - s, s * xi.z);  // even over the triangle
  const float3     p      = e.p0.xyz * bary.x + e.p1.xyz * bary.y + e.p2.xyz * bary.z;
  const float3     wound  = cross(e.p1.xyz - e.p0.xyz, e.p2.xyz - e.p0.xyz);
  const float3     offset = p - pos;
  const float      d2     = dot(offset, offset);
  const float      twice  = length(wound);  // twice its area
  if(!(d2 > 0.0) || !(twice > 0.0))
    return float3(0.0);
  const float d              = sqrt(d2);
  toLight                    = offset / d;
  const GpuMaterial material = frame.materials[e.material];
  const float       facing   = -dot(wound, toLight) / twice;  // the cosine at the emitter, its front toward pos
  if((material.emissive.w != 0.0 && facing <= 0.0) || abs(facing) < kMinEmitterCos)
    return float3(0.0);
  pdf             = e.p1.w * d2 / abs(facing);
  tMax            = d * (1.0 - kEmitterShortfall);
  const float2 uv = e.uv0 * bary.x + e.uv1 * bary.y + e.uv2 * bary.z;
  // as much as the point is there: a cut-out's open part gives off nothing, as a ray goes through it
  // (opacityAt, without a weave's turn with the view, which a light sample has no object frame for)
  float opacity = 1.0;
  if(material.alpha != kAlphaOpaque)
  {
    opacity = saturate(material.baseColor.a * readTexture(material.baseColorTexture, uv, 0.0).a);
    if(material.alpha == kAlphaMask)
      opacity = opacity >= material.alphaCutoff ? 1.0 : 0.0;
  }
  return material.emissive.rgb * readTexture(material.emissiveTexture, uv, 0.0).rgb * opacity;
}

// --- a path

// Light added to a sample: indirect light brought down to the firefly clamp
void addLight(PathFrame frame, inout float3 sample, float3 light, bool indirect)
{
  const float brightest = maxChannel(light);
  if(indirect && brightest > frame.fireflyClamp)
    light *= frame.fireflyClamp / brightest;
  sample += light;
}

#include "world_path.h"  // a path through a planet's water and under its sky

// The light a light sample adds to the pixel through the BSDF at `hit`, along a path of `throughput`
// toward the eye along `toEye`: a direction toward the light and its radiance, `pdf` its light-sample
// pdf (DIRAC for a point), weighed against the BSDF's sample unless that can't find it (`alone`: no
// BSDF sample follows, or no ray meets the light). Its shadow ray goes `tMax` far, and is traced only
// as often as it can matter to a pixel holding `rest` of light (contribution_roulette.h; 0: always).
float3 lightThrough(PathFrame frame, Hit hit, PbrMaterial mat, float3 toEye, float3 throughput, float3 toLight,
                    float3 radiance, float pdf, float tMax, bool alone, float rest, inout uint seed)
{
  // A surface that only reflects (every one, until transmission) takes no light from under its smooth
  // normal, which is the relief's own shadow (bumpShadowing), and its shadow ray leaves on the side the
  // ray came from, from the terminator's lifted point: a light past the face is the face's own shadow.
  // From behind it, a ray went on through a lone sheet (cloth, lashes) to the light. The old
  // renderer's.
  if(pdf == 0.0 || maxChannel(radiance) <= 0.0 || dot(toLight, hit.Ns) <= 0.0)
    return float3(0.0);
  BsdfEvaluateData eval = {};
  eval.k1               = toEye;
  eval.k2               = toLight;
  eval.xi               = rand3(seed);
  bsdfEvaluateAll(eval, mat);
  const float3 bsdf = eval.bsdf_diffuse + eval.bsdf_glossy;  // with the cosine
  if(maxChannel(bsdf) <= 0.0)
    return float3(0.0);
  const float weight = pdf == DIRAC ? 1.0 : (alone ? 1.0 : powerHeuristic(pdf, eval.pdf)) / pdf;
  float3      light  = throughput * bsdf * radiance * weight;

  // a light sample that would add little beside what the pixel holds is traced only that often, and
  // weighed up by as much (a term that isn't a number is traced, and dropped with the sample)
  const float term = luminance(light);
  if(term > 0.0 && term < frame.shadowShare * rest)
  {
    const float chance = contributionTraceChance(term, rest, frame.shadowShare);
    if(rand(seed) >= chance)
      return float3(0.0);
    light /= chance;
  }

  // the light sample's tMax is from hit.pos, the shadow ray's origin lifted off it (shadow_ray.h)
  const float3    origin  = leaveSurface(hit.shadowPos, hit.Ng);
  const ShadowRay shadow  = shadowRayFrom(origin, hit.pos, toLight, tMax, kRayFar);
  const float     through = visibility(frame, origin, shadow.direction, shadow.tMax, hit.coneWidth, seed);
  // through a body of water: what its surface and the water take, the ground's (weather_trace.h.slang) or a
  // planet's (world_path.h), one of them at most (land in the floor's place has no ground water)
  return through > 0.0 ? light * through * weatherShadow(frame, origin, shadow.direction, shadow.tMax)
                             * worldShadowWater(frame, origin, shadow.direction, shadow.tMax) :
                         float3(0.0);
}

// What a surface reflects seen along a view at `NoV` to its normal, as Ray Reconstruction's specular
// albedo takes it: Ray Tracing Gems' fit of the split sum (chapter 32; the old renderer's
// EnvBRDFApprox2), for a reflectance facing it of `f0` and a GGX `alpha`
float3 specularAlbedoOf(float3 f0, float alpha, float NoV)
{
  NoV                = abs(NoV);
  const float4   X   = float4(1.0, NoV, NoV * NoV, NoV * NoV * NoV);
  const float4   Y   = float4(1.0, alpha, alpha * alpha, alpha * alpha * alpha);
  const float2x2 M1  = float2x2(0.99044, -1.28514, 1.29678, -0.755907);
  const float3x3 M2  = float3x3(1.0, 2.92338, 59.4188, 20.3225, -27.0302, 222.592, 121.563, 626.13, 316.627);
  const float2x2 M3  = float2x2(0.0365463, 3.32707, 9.0632, -9.04756);
  const float3x3 M4  = float3x3(1.0, 3.59685, -1.36772, 9.04401, -16.3174, 9.22949, 5.56589, 19.7886, -20.2123);
  float bias         = dot(mul(M1, X.xy), Y.xy) * rcp(dot(mul(M2, X.xyw), Y.xyw));
  const float scale  = dot(mul(M3, X.xy), Y.xy) * rcp(dot(mul(M4, X.xzw), Y.xyw));
  bias *= saturate(f0.g * 50.0);  // the fit's own: a reflectance of 0 reflects nothing
  return f0 * max(0.0, scale) + max(0.0, bias);
}

// The guides of a surface the camera's ray met, seen along `toEye`
Guide guideOf(Hit hit, PbrMaterial mat, float3 toEye)
{
  Guide guide          = {};
  guide.hit            = true;
  guide.point          = hit.pos;
  guide.normal         = hit.N;
  guide.roughness      = max(hit.roughness, kMinRoughness);
  guide.diffuseAlbedo  = hit.baseColor * (1.0 - hit.metallic);  // the specular share goes to its own guide
  // the reflectance head-on: a dielectric's by its index, colour and weight (the old renderer's
  // dlssSpecularAlbedo), a metal's its colour
  const float3 dielectric = min(dielectricF0(mat.ior1, mat.ior2) * mat.specularColor, float3(1.0)) * mat.specular;
  const float3 f0         = lerp(dielectric, hit.baseColor, hit.metallic);
  const float  NoV     = dot(hit.N, toEye);
  guide.specularAlbedo = specularAlbedoOf(f0, mat.roughness.x, NoV);
  // a metal's lobe gives back what one scattering off its microfacets loses, as the BSDF's does
  // (ggxMultiScatterFactor; the old renderer's dlssSpecularAlbedo): up to twice as bright when rough
  guide.specularAlbedo *= lerp(float3(1.0), ggxMultiScatterFactor(hit.baseColor, mat.roughness.x, abs(NoV)), hit.metallic);
  // the second lobe's on top, as it adds to the first (the old renderer's dlssSpecularAlbedo)
  if(mat.specular2 > 0.0)
    guide.specularAlbedo = saturate(guide.specularAlbedo
                                    + mat.specular2 * specularAlbedoOf(float3(kSpecular2F0), mat.specular2Roughness * mat.specular2Roughness, NoV));
  const float3 both = guide.diffuseAlbedo + guide.specularAlbedo;
  if(both.r + both.g + both.b < kDarkGuideAlbedos)
    guide.diffuseAlbedo = max(guide.diffuseAlbedo, float3(kDarkGuideFloor));
  return guide;
}

// The guides where the camera's ray met nothing, along `direction`: the sky's albedo raised toward 1 by
// the stars' share of what it saw there (the old renderer's skyGuideAlbedo: on the flat albedo a denoiser
// takes a star for noise and smears a field of them into blobs; marked, it is detail it keeps)
Guide skyGuide(float3 direction, float starShare = 0.0)
{
  Guide guide         = {};
  guide.point         = direction;
  guide.normal        = -direction;
  guide.roughness     = 1.0;
  guide.diffuseAlbedo = float3(lerp(kSkyGuideAlbedo, 1.0, starShare));
  return guide;
}

#if FV_DLSS_FRAME
// The guides of what the camera sees through an open film (kGuideBehindBelow) where a path stayed on
// it: the first surface along `direction` past it that isn't one, or the sky; the film's own, `film`,
// past kMaxFilmCrossings more, where the path wouldn't have reached it either (the old renderer's
// rule for glass). A DLSS frame's alpha tests are fixed (traceNearest), so this finds what a path
// crossing the film would have.
Guide guideBehind(PathFrame frame, Hit open, float3 direction, Guide film, inout uint seed)
{
  RayDesc ray   = {};
  ray.Direction = direction;
  ray.TMin      = 0.0;
  ray.TMax      = kRayFar;
  Hit hit       = open;
  for(uint crossed = 0; crossed < kMaxFilmCrossings; ++crossed)
  {
    ray.Origin       = leaveSurface(hit.pos, -hit.Ng);
    const float cone = hit.coneWidth;
    if(!traceNearest(frame, ray, cone, 1.0, seed, hit))
      return skyGuide(direction);
    if(hit.cover >= kGuideBehindBelow)
      return guideOf(hit, materialOf(hit), -direction);
  }
  return film;
}
#endif

// --- View › Display's modes (display_modes.h)

// Display › Clay's material in place of the surface's own: a dielectric of glTF's reflection, half
// rough, its normal maps' relief kept. What it gives off is kept too, so an emitter lights the clay as it
// lights the picture; only the camera sees it as clay (tracePath), as the old renderer's eClay showed it,
// whose light samples still found the emitter it had taken the light off
void clayOver(inout Hit hit)
{
  hit.baseColor          = kClayBaseColor;
  hit.metallic           = 0.0;
  hit.roughness          = kClayRoughness;
  hit.specular           = 1.0;
  hit.specularColor      = float3(1.0);
  hit.ior                = kGltfIor;
  hit.specular2          = 0.0;
  hit.specular2Roughness = kMinSpecular2Roughness;
}

// Whether the frame's camera's rays give their hit a colour of a view that checks the scene, and trace
// no further
bool drawsFlat(PathFrame frame)
{
  return frame.display >= kDisplayNormals && frame.display != kDisplayTime;
}

// What a view that checks the scene shows where the camera's ray meets nothing: the background the picture
// shows there, developed at the look's exposure through Neutral's curve (its white balance and grade
// aside), so the view keeps its place in the scene (the old renderer showed the sky's own light, clipped)
float3 flatBackground(PathFrame frame, float3 direction)
{
  return toSrgb(saturate(hdrNeutral(background(frame, direction) * frame.flatExposure, 1.0)));
}

// The colour of a view that checks the scene where the camera's ray met `hit`, seen along `toEye`: a
// display value (the old renderer's applyVisualization)
float3 flatColor(PathFrame frame, Hit hit, float3 toEye)
{
  const bool ground = hit.part >= kWaterPart;  // the ground or the water's surface: no part
  GpuPart    part   = {};
  if(!ground)
    part = frame.parts[hit.part];
  switch(frame.display)
  {
    case kDisplayNormals:
      return toSrgb(hit.N * 0.5 + 0.5);  // as the old renderer's, encoded once more
    case kDisplayMaterial:
      return ground ? kNothingColor : idColor(part.material);
    case kDisplayObject:
      return ground ? kNothingColor : idColor(objectId(part.prop, part.node));
    case kDisplayDensity:
      return ground ? kNothingColor : viridis(triangleSizeRamp(hit.triangleSize));
    default:
      return facingColor(dot(hit.N, toEye), dot(hit.Ng, toEye));
  }
}

#if FV_PIXEL_TIME
// Display › Time's slot of the pixel being traced: what its camera ray met first (pixelTimeSlot)
static uint g_timeSlot = kPixelTimeSky;
#endif

// The air between the eye and the camera's first hit at `point`, under the physical sky (skyAirBefore, the
// backdrop's air over land counting its metres several times over: worldAirScale): the path's light `sample`
// behind it dimmed and the air's own added, the sun's share of that only where a
// shadow ray from a point picked along it reaches the sun, so shafts form through gaps and the air under a
// roof stays dark (only the sun's single scattering: the rest is the whole sky's, left unshadowed). The ray
// is traced only as often as it can matter, kAirSunShare of the pixel (contribution_roulette.h): over a
// scene's few metres the air's sun is a sliver of what the pixel holds.
float3 throughAir(PathFrame frame, float3 sample, float3 point, inout uint seed)
{
  const float2      u       = float2(rand(seed), rand(seed));
  const float3      eye     = frame.eye.xyz;
  const AerialMarch march   = skyAirBefore(frame.sky, eye, frame.ground.x, point, u, worldAirScale(frame));
  const float3      toScene = frame.envColor.rgb * frame.envIntensity;
  const float3      behind  = sample * march.transmittance;
  float3            air     = march.inScatter * toScene;
  if(any(march.sunEstimate > 0.0))
  {
    air -= march.sunInScatter * toScene;
    // the clouds' shadow where the picked point stands: the air under a gap lit, the rest not
    const float3 sunPoint    = lerp(eye, point, march.sunPoint);
    const float3 sunEstimate = march.sunEstimate * sunThroughAt(frame, sunPoint, frame.toSun.xyz) * toScene;
    const float  chance      = contributionTraceChance(luminance(sunEstimate), luminance(behind + air), kAirSunShare);
    if(chance >= 1.0 || rand(seed) < chance)
      air += weatherVisibility(frame, sunPoint, frame.toSun.xyz, kRayFar, seed) * sunEstimate / chance;
  }
  // the land's end (GpuWorld::land): toward it what was met gives way to what the sky draws that way, its
  // ground under the horizon with all its air in front, so the land has no rim (the old renderer's landFade)
  const float3 seen = behind + air;
  const float2 fade = frame.world.land.xy;
  if(fade.y > 0.0)
  {
    const float share = smoothstep(fade.x, fade.y, length(point.xz));
    if(share > 0.0)
    {
      float leave;
      return lerp(seen, skyAlong(frame.sky, normalize(point - eye), leave) * toScene, share);
    }
  }
  return seen;
}

// One sample of the light reaching the eye through the pixel at `pixel`, jittered by `seed` (in a DLSS
// frame, by the frame's jitter); `rest` is the light the pixel holds, which the shadow rays' roulette
// goes by (0: none). `guide` says what the camera's ray met.
float3 tracePath(PathFrame frame, uint2 pixel, float rest, inout uint seed, out Guide guide)
{
#if FV_DLSS_FRAME
  const float2 offset = 0.5 + frame.jitter;  // which Ray Reconstruction takes back out
#else
  // a Gaussian jitter about the pixel's centre (Box-Muller)
  const float2 u      = float2(rand(seed), rand(seed));
  const float  r      = sqrt(-2.0 * log(max(u.x, kMinGaussianUniform)));
  const float2 offset = 0.5 + kPixelSigma * r * float2(cos(M_TWO_PI * u.y), sin(M_TWO_PI * u.y));
#endif
  RayDesc ray   = {};
  ray.Origin    = frame.eye.xyz;
  ray.Direction = cameraRayDirection(frame.forward.xyz, frame.right.xyz, frame.up.xyz, float2(pixel) + offset, float2(frame.size));
  ray.TMin      = 0.0;
  ray.TMax      = kRayFar;
  if(frame.aperture > 0.0)
  {
    // a thin lens: the ray leaves a point of the aperture toward where the pinhole's meets the focus
    // plane, a plane across the view rather than a sphere about the eye, as autofocus measures it
    const float3 focused = ray.Direction * (frame.focusDistance / max(dot(ray.Direction, frame.forward.xyz), kLeastFocusCosine));
    const float2 lens    = sampleAperture(rand(seed), rand(seed), int(frame.blades), frame.bladeRotation) * frame.aperture;
    const float3 offset  = lens.x * normalize(frame.right.xyz) + lens.y * normalize(frame.up.xyz);
    ray.Origin += offset;
    ray.Direction = normalize(focused - offset);
  }

  // a planet's water: the waves' moment and way, and the water the eye is in
  seaWaterMotion(frame.world.sea.z, frame.world.waterWay.z);
  g_pathWater = worldEyeWater(frame, ray.Origin);

  guide                = {};
  float3 sample        = float3(0.0);
  float3 throughput    = float3(1.0);
  float  coneWidth     = 0.0;  // the camera's ray's cone starts at a point
  float  pathRoughness = 0.0;    // the roughest bounce so far (DIRECT_PATH_ROUGHNESS)
  float  lastPdf       = DIRAC;  // the BSDF sample's pdf the ray left its last surface with
  bool   indirect      = false;  // whether that surface's light is indirect, by the path before it
  bool   guided        = false;  // whether the guides are final: the first surface's that isn't an open film
  uint   crossings     = 0;      // films crossed (kMaxFilmCrossings)
  float  wire          = 0.0;    // Display › Wire: how much of the pixel the camera's triangle's edges cover
  float3 firstHit      = float3(kNoFirstHit);  // where the camera's ray met what it sees, else kNoFirstHit
  bool   inWater       = weatherInWater(frame, ray.Origin);  // the path is under the body of water's surface
  bool   hazed         = true;   // the haze lies in front of what the camera sees: not the shadow catcher's background
  bool   firstMissed   = false;  // the camera's ray met nothing: the haze to its edge along it
#if FV_DLSS_FRAME
  float2 maxRoughness = float2(0.0);  // the roughest base lobe scattered at so far, its GGX alpha
#endif
  for(uint depth = 0; depth < frame.maxBounces;)
  {
    Hit hit = {};
#if FV_DLSS_FRAME
    const float textureCone = 1.0;
#else
    const float textureCone = depth == 0 ? kStillCameraTextureCone : 1.0;  // the camera's hit, or a bounce's
#endif
    const bool met = traceNearest(frame, ray, coneWidth, textureCone, seed, hit);
    // the segment's point of the air lit by the lights (weather_trace.h.slang: its one call in the loop): under the
    // body of water, the light its water scatters toward the ray; met on the shadow catcher, its shadow there
    const float    along  = met ? length(hit.pos - ray.Origin) : kRayFar;
    const AirQuery air    = weatherAirQuery(frame, inWater, met, hit, ray, along, seed);
    const float3   airLit = air.mode != kAirNone ? airLightAt(frame, air, seed) : float3(0.0);
    // a segment under the body of water: that light, and its extinction; one that meets nothing (past the
    // floor's fade) ends in it, with that light
    if(inWater)
    {
      addLight(frame, sample, throughput * air.weight * airLit, indirect);
      if(!met)
        break;
      throughput *= waterExtinctionOver(along);
    }
    // a segment under a planet's water takes the light the water scatters toward it, and is charged its
    // extinction; one that meets nothing ends in it, with that light
    else if(pathInWater())
    {
      addLight(frame, sample, throughput * worldWaterInScatter(frame, ray.Origin, ray.Direction, along, coneWidth, seed), indirect);
      if(!met)
        break;
      throughput *= exp(-kSeaExtinction * along);
    }
    if(!met)
    {
      if(depth == 0)
      {
        if(drawsFlat(frame))
        {
          if(!guided)
            guide = skyGuide(ray.Direction);
          return flatBackground(frame, ray.Direction);
        }
        // the camera's backplate, through any film crossed; a planet's bodies before the stars, the moon and
        // the sun's disk, the air in front of them (worldSkyBehind)
        float        starShare;
        const float3 seen = worldSkyBehind(frame, ray.Origin, ray.Direction, background(frame, ray.Direction, starShare), starShare);
        if(!guided)
          guide = skyGuide(ray.Direction, starShare);
        // through the shadow catcher's darkening, if it crossed one; the haze before it after the loop
        sample += throughput * seen;
        firstMissed = true;
        firstHit    = ray.Direction;
        break;
      }
      // what the BSDF's sample saw, weighed against the light samples that could have found it; a mirror
      // and a narrow lobe see the physical sky per ray, as sharp as the camera does (the field agrees with
      // it but in sharpness, so it is weighed as the field is). While the moon is the light a mirror sees
      // its face, and its even disk isn't added; a narrow lobe its disk weighed against its light sample,
      // and not its face (the old renderer's evalSunDiskBackground): either sees it once. A planet's body
      // before it is seen in its place; and the sun's disk is what the clouds, the bodies and a planet's air
      // leave of it (sunThroughAt).
      const bool delta     = lastPdf == DIRAC;
      const bool moonLight = frame.sky != nullptr && skyLightIsMoon(frame.sky);
      float3     light     = frame.sky != nullptr && (delta || lastPdf > kSkyNarrowLobePdf) ?
                               skySeen(frame.sky, ray.Direction, frame.pixelAngle, false, delta || !moonLight) * frame.envColor.rgb
                                   * frame.envIntensity :
                               environmentLight(frame, ray.Direction);
      if(lastPdf != DIRAC && environmentLights(frame))
        light *= powerHeuristic(lastPdf, environmentPdf(frame, ray.Direction));
      light = worldSkyBehind(frame, ray.Origin, ray.Direction, light);
      if(sunOn(frame) && inSun(frame, ray.Direction) && !(delta && moonLight))
      {
        const float sunPdf = 1.0 / (M_TWO_PI * frame.toSun.w);
        light += sunIrradiance(frame) * sunThroughAt(frame, ray.Origin, frame.toSun.xyz) * sunPdf
                 * (lastPdf == DIRAC ? 1.0 : powerHeuristic(lastPdf, sunPdf));
      }
      addLight(frame, sample, throughput * light, indirect);
      break;
    }

    const float3 toEye = -ray.Direction;
    // the shadow catcher (weather_trace.h.slang): the ray goes on through it as if it weren't there, darkened by
    // the light the plane would catch that is blocked there; the camera then sees the environment behind it,
    // which carries its air already
    if(air.mode == kAirCatcher)
    {
      throughput *= 1.0 - frame.weather[0].catcherStrength * (1.0 - airLit.x);
      if(depth == 0)
        hazed = false;
      ray.Origin = leaveSurface(hit.pos, -hit.Ng);
      coneWidth  = hit.coneWidth;
      continue;
    }
    if(depth == 0)
    {
      if(drawsFlat(frame))
        return flatColor(frame, hit, toEye);
      firstHit = hit.pos;  // the air in front of it is the camera's (throughAir); a film crossed moves it on
      wire = hit.wire;
#if FV_PIXEL_TIME
      g_timeSlot = pixelTimeSlot(true, hit.part >= kWaterPart, hit.part >= kWaterPart ? 0u : frame.parts[hit.part].prop, frame.pixelTimeSlots);
#endif
    }
    if(frame.display == kDisplayClay)
      clayOver(hit);
    PbrMaterial mat  = materialOf(hit);
    weatherMaterial(frame, hit, mat, ray, inWater);  // the wet floor, the water's surface, the rain's and the skin's water
    const bool  last = depth + 1 == frame.maxBounces;
    indirect         = pathRoughness > kDirectPathRoughness;
    if(!guided)
    {
      // an open film's only until the surface behind it is found; Wire's lines in its albedo, so a
      // denoiser keeps them as it keeps a texture's
      guide               = guideOf(hit, mat, toEye);
      guide.diffuseAlbedo = lerp(guide.diffuseAlbedo, kWireColor, wire);
      guided              = hit.cover >= kGuideBehindBelow;
    }
#if FV_DLSS_FRAME
    // A film kept whatever its opacity (traceNearest): the path goes on through its open share,
    // drawn afresh each frame, as a still's samples draw it (the old renderer's filmPassed), and the
    // guides are the film's where it is mostly solid and what's behind it where it is mostly open.
    // The crossing is no event: nothing is lit or scattered at it, the light beyond is weighed
    // against the vertex before (whose shadow ray the film let through by the same share), and the
    // depth stays, up to kMaxFilmCrossings of them.
    if(hit.cover < 1.0 && rand(seed) >= hit.cover)
    {
      if(crossings < kMaxFilmCrossings)
        crossings++;
      else
        depth++;
      ray.Origin = leaveSurface(hit.pos, -hit.Ng);
      coneWidth  = hit.coneWidth;
      continue;
    }
    if(!guided)
    {
      // the path stays on an open film: the guides are still what's behind it
      guide  = guideBehind(frame, hit, ray.Direction, guide, seed);
      guided = true;
    }
    // Regularisation (the old renderer's, on its DLSS frames): every surface the path scatters at is
    // made as rough as the roughest before it, so a glossy bounce after a rough one finds the light a
    // light sample would, not a firefly one sample can't average away. After the guides, which are
    // the surface's own. (The old one spared a surface that refracts without scattering: transmission's.)
    maxRoughness  = max(mat.roughness, maxRoughness);
    mat.roughness = maxRoughness;
#endif

    // a planet's water's surface: lit off its reflection where the waves spread it (the sun's glitter), then
    // the path reflects off it or goes through. Through it is a clear crossing: the light beyond is what the
    // vertex before sampled too (its shadow rays cross the water), and is weighed against that vertex's samples
    if(hit.water != kHitNoWater)
    {
      const WaterFace face = worldWaterFace(frame, hit, ray.Direction);
      worldWaterLights(frame, hit, face, toEye, throughput, last, indirect, rest, seed, sample);
      float reflected;
      if(worldWaterCross(frame, hit, face, ray, seed, reflected))
        lastPdf = reflected;
      coneWidth = hit.coneWidth;
      depth++;
      continue;
    }

    // what the surface gives off toward the ray's origin: whole seen from the camera or past a
    // mirror's bounce, else weighed against the light sample that could have found it; Clay's camera
    // sees an emitter as clay, its light on the rest
    if(maxChannel(hit.emission) > 0.0 && !(depth == 0 && frame.display == kDisplayClay))
    {
      const float weight = depth == 0 || lastPdf == DIRAC || hit.emitterPdf <= 0.0 ? 1.0 : powerHeuristic(lastPdf, hit.emitterPdf);
      addLight(frame, sample, throughput * hit.emission * weight, indirect);
    }

    // light samples: the environment's, the sun's, one of the lights' and one of the emitters'
    if(environmentLights(frame))
    {
      float3       toLight;
      float        pdf;
      const float3 radiance = sampleEnvironment(frame, rand3(seed), toLight, pdf);
      addLight(frame, sample, lightThrough(frame, hit, mat, toEye, throughput, toLight, radiance, pdf, kRayFar, last, rest, seed), indirect);
    }
    if(sunOn(frame))
    {
      float3       toLight;
      float        pdf;
      const float3 radiance = sampleSun(frame, float2(rand(seed), rand(seed)), toLight, pdf) * sunThroughAt(frame, hit.pos, toLight);
      addLight(frame, sample, lightThrough(frame, hit, mat, toEye, throughput, toLight, radiance, pdf, kRayFar, last, rest, seed), indirect);
    }
    if(frame.lightCount > 0)
    {
      float     chance;
      const int picked = pickLight(frame, hit.pos, hit.Ns, rand(seed), chance);
      if(picked >= 0)
      {
        float3       toLight;
        float        pdf, tMax;
        const float3 radiance =
            sampleLight(frame.lightProfiles, frame.lights[picked], hit.pos, float2(rand(seed), rand(seed)), toLight, pdf, tMax);
        addLight(frame, sample,
                 lightThrough(frame, hit, mat, toEye, throughput / chance, toLight, radiance, pdf, tMax, true, rest, seed), indirect);
      }
    }
    if(frame.emitterCount > 0)
    {
      float3       toLight;
      float        pdf, tMax;
      const float3 radiance = sampleEmitter(frame, hit.pos, rand3(seed), toLight, pdf, tMax);
      addLight(frame, sample, lightThrough(frame, hit, mat, toEye, throughput, toLight, radiance, pdf, tMax, last, rest, seed), indirect);
    }
    if(last)
      break;

    if(depth >= kRouletteFrom)
    {
      const float chance = min(maxChannel(throughput) + kRouletteFloor, 1.0);
      if(rand(seed) >= chance)
        break;
      throughput /= chance;
    }

    // the BSDF's sample, with the pdf of every lobe the light samples were weighed by
    BsdfSampleData bsdf = {};
    bsdf.k1             = toEye;
    bsdf.xi             = rand3(seed);
    const int lobe = bsdfSampleCore(bsdf, mat, true);  // bsdfSampleMixture's, with the lobe it took
    if(bsdf.event_type == BSDF_EVENT_ABSORB)
      break;
    throughput *= bsdf.bsdf_over_pdf;
    const float pdfBefore = lastPdf;
    lastPdf               = bsdf.pdf;
    // through the water's surface the path goes into the water or out of it, the light past it weighed against
    // the vertex before (whose shadow ray crossed the surface straight: weatherShadow); reflected, it stays
    if(hit.part == kWaterPart && (bsdf.event_type & BSDF_EVENT_TRANSMISSION) != 0)
    {
      inWater = hit.Ng.y > 0.0;
      lastPdf = pdfBefore;
    }

    // how rough the bounce was: the taken lobe's own (the old renderer's), so a bounce off the tight
    // second lobe over a broad base isn't a rough one; none for an impulse
    const float eventRoughness = (bsdf.event_type & BSDF_EVENT_IMPULSE) != 0 ? 0.0 : bsdfLobeRoughness(mat, lobe);
    pathRoughness              = max(pathRoughness, eventRoughness);

    ray.Origin    = leaveSurface(hit.pos, dot(bsdf.k2, hit.Ng) >= 0.0 ? hit.Ng : -hit.Ng);
    coneWidth     = hit.coneWidth;  // the next ray's cone starts as wide as this one's ended
    ray.Direction = bsdf.k2;
    depth++;
  }
  // the air between the eye and what it met, under the physical sky (the old renderer's aerial perspective,
  // applied once to the finished path: every bounce reaches the eye through that same segment)
  if(frame.sky != nullptr && !firstMissed && all(abs(firstHit) < kNoFirstHit))
    sample = throughAir(frame, sample, firstHit, seed);
  // the haze in the air, on the same segment, in front of the atmosphere's (at a scene's size the order makes
  // no difference); unlike that air it hazes a miss too, to the edge of the sphere it fills, so a beam in front
  // of the sky shows; never over the shadow catcher, which shows the environment behind it
  if(hazed && (firstMissed || all(abs(firstHit) < kNoFirstHit)))
    sample = throughHaze(frame, sample, !firstMissed, firstHit, firstHit, seed);
  // Display › Wire's lines over the light, in its units: the develop pass's exposure gives back their colour
  return wire > 0.0 ? lerp(sample, kWireColor * frame.wireScale, wire) : sample;
}

// A guide's value with what isn't a number written as 0 (the old renderer's finiteGuide): a normal
// that isn't one would stay in the network's history until it starts over, and spoil a still's mean
float finiteGuide(float v)
{
  return isfinite(v) ? v : 0.0;
}
float2 finiteGuide(float2 v)
{
  return float2(finiteGuide(v.x), finiteGuide(v.y));
}
float3 finiteGuide(float3 v)
{
  return float3(finiteGuide(v.x), finiteGuide(v.y), finiteGuide(v.z));
}
float4 finiteGuide(float4 v)
{
  return float4(finiteGuide(v.xyz), finiteGuide(v.w));
}

// The depth guide of what the camera's ray met: the far plane's for the sky, and for a point that
// isn't one (the still keeps the nearest over its samples, which 0 would pin to the camera)
float guideDepth(PathFrame frame, Guide guide)
{
  const float depth = guide.hit ? depthOf(frame, guide.point) : 1.0;
  return isfinite(depth) ? depth : 1.0;
}

// A sample as it is kept: what isn't a number dropped (it still counts, as the old renderer counts
// it), its brightest channel brought under the cap
float3 keptSample(float3 sample)
{
  if(any(isnan(sample)) || any(isinf(sample)))
    return float3(0.0);
  const float brightest = maxChannel(sample);
  return brightest > kMaxSampleLight ? sample * (kMaxSampleLight / brightest) : sample;
}

// Where a point (w 1), or what lies at infinity along a direction (w 0), is seen in pixels of an image
// `size` through a camera; `seen` false when it is behind it
float2 pixelOf(float3 eye, float3 forward, float3 right, float3 up, float4 p, float2 size, out bool seen)
{
  const float3 d = p.w != 0.0 ? p.xyz - eye : p.xyz;
  const float  z = dot(d, forward);
  seen           = z > 0.0;
  const float2 ndc = float2(dot(d, right) / dot(right, right), -dot(d, up) / dot(up, up)) / max(z, kMinViewDepth);
  return (ndc * 0.5 + 0.5) * size;
}

// How far what the camera's ray met has moved on screen since the last frame, in pixels, toward where
// it was then (Ray Reconstruction's motion vectors): the sky only by the camera's turning
float2 motionOf(PathFrame frame, Guide guide)
{
  const float4 p = float4(guide.point, guide.hit ? 1.0 : 0.0);
  const float2 size = float2(frame.size);
  bool         seenNow, seenThen;
  const float2 now  = pixelOf(frame.eye.xyz, frame.forward.xyz, frame.right.xyz, frame.up.xyz, p, size, seenNow);
  const float2 then = pixelOf(frame.prevEye.xyz, frame.prevForward.xyz, frame.prevRight.xyz, frame.prevUp.xyz, p, size, seenThen);
  return seenNow && seenThen ? then - now : float2(0.0);
}

// A point's depth as the renderer's viewToClip puts it (z / w, 0 at the near plane, 1 at the far)
float depthOf(PathFrame frame, float3 p)
{
  const float t = dot(p - frame.eye.xyz, frame.forward.xyz), near = frame.depthNear, far = frame.depthFar;
  return saturate(far / (far - near) * (1.0 - near / max(t, near)));
}

#if FV_STILL_GUIDES
// Adds a sample's guides, and its light's luminance squared, to their means of `n` samples before it
// (which may be fewer than the light's: the guides start when the denoiser comes up)
void addStillGuides(PathFrame frame, uint2 pixel, uint n, Guide guide, float3 sample)
{
  const float4 diffuse   = finiteGuide(float4(guide.diffuseAlbedo, 1.0));
  const float4 specular  = finiteGuide(float4(guide.specularAlbedo, 1.0));
  const float4 normal    = finiteGuide(float4(guide.normal, guide.roughness));
  const float  depth     = guideDepth(frame, guide);
  const float  l         = luminance(sample);
  if(n == 0)
  {
    g_stillDiffuseAlbedo[pixel]   = diffuse;
    g_stillSpecularAlbedo[pixel]  = specular;
    g_stillNormalRoughness[pixel] = normal;
    g_stillMoments[pixel]         = l * l;
    g_stillDepth[pixel]           = depth;
    return;
  }
  const float weight            = 1.0 / float(n + 1);
  g_stillDiffuseAlbedo[pixel]   = lerp(g_stillDiffuseAlbedo[pixel], diffuse, weight);
  g_stillSpecularAlbedo[pixel]  = lerp(g_stillSpecularAlbedo[pixel], specular, weight);
  g_stillNormalRoughness[pixel] = lerp(g_stillNormalRoughness[pixel], normal, weight);
  g_stillMoments[pixel]         = lerp(g_stillMoments[pixel], l * l, weight);
  g_stillDepth[pixel]           = min(g_stillDepth[pixel], depth);
}
#endif

#if FV_PIXEL_TIME
// The GPU's clock at the device's scope (VK_KHR_shader_clock's shaderDeviceClock): nanoseconds on NVIDIA's
uint64_t pixelTimeClock()
{
  const uint2 c = getRealtimeClock();
  return (uint64_t(c.y) << 32) | uint64_t(c.x);
}

// Adds the pixels' time and samples to the sums of what each met (display_modes.h's slots), one set of
// atomics for each slot the warp's pixels hold, a 64-bit sum by the carry of its low half (the old
// renderer's addPixelTime)
void addPixelTime(uint* sums, uint slot, uint units)
{
  [loop]
  for(;;)
  {
    if(WaveReadLaneFirst(slot) == slot)
    {
      const uint warpUnits   = WaveActiveSum(units);
      const uint warpSamples = WaveActiveCountBits(true);
      if(WaveIsFirstLane())
      {
        uint before = 0u;
        InterlockedAdd(sums[slot * kPixelTimeWords], warpUnits, before);
        if(before + warpUnits < before)
          InterlockedAdd(sums[slot * kPixelTimeWords + 1u], 1u);
        InterlockedAdd(sums[slot * kPixelTimeWords + 2u], warpSamples);
      }
      break;
    }
  }
}

// Before the frame's first reading, a sample is taken against a tenth of a millisecond of NVIDIA's clock
static const float kPixelTimeFirstScale = 1e-5;
#endif

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  const PathFrame frame = g_push.frame[0];
  // the dispatch's band of the picture's rows (all of them, from row 0, but for a large picture)
  const uint2 pixel = uint2(id.x, id.y + g_push.firstRow);
  if(pixel.x >= frame.size.x || pixel.y >= frame.size.y)
    return;

#if FV_DLSS_FRAME
  // the frame's one sample, and what the network denoises it by; no shadow-ray roulette, as there is
  // no mean to go by
  uint         seed   = xxhash32(uint3(pixel, g_push.sample));
  Guide        guide  = {};
  const float3 sample = keptSample(tracePath(frame, pixel, 0.0, seed, guide)) * frame.lightScale;
  g_color[pixel]           = float4(sample, 1.0);
  g_diffuseAlbedo[pixel]   = float4(finiteGuide(guide.diffuseAlbedo), 1.0);
  g_specularAlbedo[pixel]  = float4(finiteGuide(guide.specularAlbedo), 1.0);
  g_normalRoughness[pixel] = float4(finiteGuide(guide.normal), finiteGuide(guide.roughness));
  g_motion[pixel]          = finiteGuide(motionOf(frame, guide));
  g_depth[pixel]           = guideDepth(frame, guide);
#else
  // the pixel's mean so far: what this sample adds to, and what its shadow rays' roulette goes by once
  // there are a few samples in it (the earlier samples', which this one has no part in: unbiased)
  const uint   n    = g_push.sample;
  const float3 mean = n == 0 ? float3(0.0) : g_light[pixel].rgb;
#if FV_PIXEL_TIME
  // Display › Time: the light holds colours, so no shadow ray is rouletted by it; the pixel's thread timed
  // from here to its sample
  const float    rest    = 0.0;
  const uint64_t started = pixelTimeClock();
#else
  // (the light is kept in the frame's scale; the path's terms aren't)
  const float rest = n >= kShadowRouletteFrom && frame.shadowShare > 0.0 ? luminance(mean) / frame.lightScale : 0.0;
#endif

  uint         seed   = xxhash32(uint3(pixel, n));
  Guide        guide  = {};
  const float3 sample = keptSample(tracePath(frame, pixel, rest, seed, guide)) * frame.lightScale;
#if FV_PIXEL_TIME
  // the mean of its samples' times in the light's alpha, the colour of that mean against the frame's
  // average in its colour (a display value), and the sample's time added to the sums of what it met
  const uint64_t ticks = pixelTimeClock() - started;
  // read, so the path it times isn't left out as unused
  const float taken    = luminance(sample) >= 0.0 ? float(ticks) : 0.0;
  const float meanTime = n == 0 ? taken : (g_light[pixel].a * float(n) + taken) / float(n + 1);
  const float    scale    = frame.pixelTimeScale > 0.0 ? frame.pixelTimeScale : kPixelTimeFirstScale;
  g_light[pixel]          = float4(pixelTimeColor(meanTime * scale), meanTime);
  if(frame.pixelTimes != nullptr)
    addPixelTime(frame.pixelTimes, g_timeSlot, uint(min(ticks >> kPixelTimeUnitShift, uint64_t(kPixelTimeMostUnits))));
#else
  g_light[pixel] = float4((mean * float(n) + sample) / float(n + 1), 1.0);
#endif
#if FV_STILL_GUIDES
  addStillGuides(frame, pixel, g_push.guideSample, guide, sample);
#endif
#endif
}
