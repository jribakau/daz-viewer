// The path tracer: one sample of each pixel's light a dispatch, added to the light image's running
// mean, as the old renderer's still accumulates (gltf_pathtrace.slang). A path leaves the camera with
// a Gaussian jitter in its pixel and goes on until it escapes, runs out of bounces, or Russian
// roulette ends it. At each surface it hit, it takes a light sample of the environment and one of the
// sun, each weighed against the BSDF's own sample by the power heuristic, its shadow ray traced only as
// often as it can matter once the pixel has a few samples (contribution_roulette.h); the BSDF is nvshaders',
// the old renderer's (metal-roughness, its diffuse, dielectric and metal lobes). The ground is a
// surface too, met with the probability its fade leaves. The camera sees the background where nothing
// is hit (the environment blurred, or a colour); every other ray sees the environment's sharp image.

#include "contribution_roulette.h"
#include "shader_io.h"
#include "nvshaders/bsdf_functions.h.slang"     // bsdfEvaluateAll, bsdfSampleMixture
#include "nvshaders/constants.h.slang"          // DIRAC, M_PI, M_TWO_PI
#include "nvshaders/functions.h.slang"          // getSphericalUv, quatRotate, orthonormalBasis, powerHeuristic
#include "nvshaders/hdr_env_sampling.h.slang"   // environmentSampleCoords
#include "nvshaders/pbr_material_types.h.slang" // defaultPbrMaterial
#include "nvshaders/random.h.slang"             // xxhash32, rand
#include "nvshaders/sample_blur.h.slang"        // smoothHDRBlur

[[vk::binding(0, 0)]] RaytracingAccelerationStructure         g_tlas;
[[vk::binding(1, 0)]] [format("rgba32f")] RWTexture2D<float4> g_light;  // scene light, the samples' mean
[[vk::binding(2, 0)]] Sampler2D                               g_environment;  // alpha: a light sample's pdf
[[vk::binding(3, 0)]] StructuredBuffer<EnvAccel>              g_envTable;
[[vk::push_constant]] ConstantBuffer<PathTracePush>           g_push;

// The camera's jitter: a Gaussian about the pixel's centre, a pixel wide at half its height
// (the old renderer's ANTIALIASING_STANDARD_DEVIATION), every sample weighed the same
static const float kPixelSigma = 0.4246609;
// The smallest uniform the jitter's Box-Muller takes the log of (2^-32), so it stays finite
static const float kMinGaussianUniform = 2.3283064e-10;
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
// A ray leaves a surface this share of its distance from the origin along its normal (nvshaders'
// offsetRay), and never less than this many scene units' share
static const float kOffsetScale = 1.0 / 65536.0;
static const float kOffsetFloor = 1.0;
// The ground's fade (ground.h.slang's groundFadeWeight): whole over this share of the disk's radius,
// then falling linearly to nothing at its edge
static const float kGroundFadeWhole = 0.55;
// A ray this close to level never meets the ground
static const float kGroundGrazing = 1e-6;
// The ground is met before the scene's own hit only when nearer by this share of the distance: a
// scene's floor at its lowest point, where the ground lies too, wins the tie rounding would decide
static const float kGroundMargin = 1e-4;
// Past anything in a scene, in scene units: how far a ray toward the sky goes
static const float kRayFar = 1e30;
// Every instance's mask bit: the rays here see the whole scene
static const uint kAllInstances = 0xFF;
// The pdf a light sample of the environment has toward any direction when it has no image
static const float kUniformSpherePdf = 1.0 / (4.0 * M_PI);

// What a ray hit: where, the surface's normals facing the ray, and its material
struct Hit
{
  float3 pos;
  float3 N;   // shading
  float3 Ng;  // geometric
  float3 baseColor;
  float  metallic;
  float  roughness;  // perceptual
};

float3 vertex3(float* base, uint index)
{
  return float3(base[index * 3], base[index * 3 + 1], base[index * 3 + 2]);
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
  if(frame.ground.w <= 0.0)
    return 1.0;
  const float d = length(p.xz - frame.ground.yz) / frame.ground.w;
  return saturate((1.0 - d) / (1.0 - kGroundFadeWhole));
}

// Where a ray from above the ground meets it before `tMax`, or -1; from below it is never met
float groundCrossing(PathFrame frame, RayDesc ray, float tMax)
{
  const float height = frame.ground.x;
  if(frame.groundColor.w == 0.0 || ray.Origin.y <= height || abs(ray.Direction.y) <= kGroundGrazing)
    return -1.0;
  const float t = (height - ray.Origin.y) / ray.Direction.y;
  return t > 0.0 && t < tMax ? t : -1.0;
}

// The nearest surface along `ray`: the scene's, or the ground's when it comes first and its fade keeps
// it (a random draw where the fade is partial). False when the ray escapes.
bool traceNearest(PathFrame frame, RayDesc ray, inout uint seed, out Hit hit)
{
  hit = {};
  RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kAllInstances, ray);
  while(query.Proceed())
  {
  }
  const bool  sceneHit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
  const float tScene   = sceneHit ? query.CommittedRayT() : ray.TMax;

  const float tGround = groundCrossing(frame, ray, sceneHit ? tScene * (1.0 - kGroundMargin) : tScene);
  if(tGround >= 0.0)
  {
    float3      at    = ray.Origin + ray.Direction * tGround;
    const float share = groundShare(frame, at);
    if(share >= 1.0 || rand(seed) < share)
    {
      at.y          = frame.ground.x;
      hit.pos       = at;
      hit.N         = float3(0.0, 1.0, 0.0);
      hit.Ng        = hit.N;
      hit.baseColor = frame.groundColor.rgb;
      hit.metallic  = 0.0;
      hit.roughness = frame.groundRoughness;
      return true;
    }
  }
  if(!sceneHit)
    return false;

  // the part table is laid out BLAS by BLAS: the instance's custom index is its BLAS's first entry
  const GpuPart  part     = frame.parts[query.CommittedInstanceID() + query.CommittedGeometryIndex()];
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
  if(part.normals != nullptr)
  {
    const float3 normal = vertex3(part.normals, triangle.x) * bary.x + vertex3(part.normals, triangle.y) * bary.y
                          + vertex3(part.normals, triangle.z) * bary.z;
    // a normal goes to the world by the inverse transpose: row vector times world-to-object's 3x3
    const float3x4 toObject      = query.CommittedWorldToObject3x4();
    const float3x3 inverseLinear = float3x3(toObject[0].xyz, toObject[1].xyz, toObject[2].xyz);
    hit.N                        = normalize(mul(normal, inverseLinear));
  }
  // the side facing the ray is the one lit: the face's normal turned toward it, and the shading normal
  // to the face's side (each by its own facing: a mirrored part's winding disagrees with its normals)
  if(dot(hit.Ng, ray.Direction) > 0.0)
    hit.Ng = -hit.Ng;
  if(dot(hit.N, hit.Ng) < 0.0)
    hit.N = -hit.N;

  const GpuMaterial material = frame.materials[part.material];
  hit.baseColor              = material.baseColor.rgb;
  hit.metallic               = material.metallic;
  hit.roughness              = material.roughness;
  return true;
}

// Whether a shadow ray from `origin` toward `direction` reaches the sky: how much of the light comes
// through, the ground letting through what its fade leaves of it where it is crossed
float visibility(PathFrame frame, float3 origin, float3 direction)
{
  RayDesc ray   = {};
  ray.Origin    = origin;
  ray.Direction = direction;
  ray.TMin      = 0.0;
  ray.TMax      = kRayFar;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kAllInstances, ray);
  while(query.Proceed())
  {
  }
  if(query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    return 0.0;
  const float tGround = groundCrossing(frame, ray, ray.TMax);
  return tGround >= 0.0 ? 1.0 - groundShare(frame, origin + direction * tGround) : 1.0;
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
  return g_environment.SampleLevel(uv, 0.0).rgb * frame.envIntensity;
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
  const float2 uv = environmentSampleCoords(g_envTable, xi, size.x, size.y, local);
  toLight         = quatRotate(frame.envRotation, local);
  pdf             = g_environment.Load(int3(environmentTexel(uv), 0)).a;
  return g_environment.SampleLevel(uv, 0.0).rgb * frame.envIntensity;
}

// What the camera sees where nothing is hit
float3 background(PathFrame frame, float3 direction)
{
  if(frame.backgroundColor.w != 0.0)
    return frame.backgroundColor.rgb;
  if(!environmentHasImage(frame) || frame.envBlur <= 0.0)
    return environmentLight(frame, direction);
  const float2 uv = getSphericalUv(quatRotateInverse(frame.envRotation, direction));
  return smoothHDRBlur(g_environment, uv, frame.envBlur).rgb * frame.envIntensity;
}

// --- the sun: a disk of radiance E / (2 pi (1 - cos h)) for an irradiance E facing it and a half
// angle h, sampled uniformly over its cone (nvshaders' light_contrib.h.slang); a point without softness

bool sunOn(PathFrame frame)
{
  return frame.sunIrradiance.w != 0.0 && maxChannel(frame.sunIrradiance.rgb) > 0.0;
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
    return frame.sunIrradiance.rgb;
  }
  const float u        = xi.x * oneMinusCos;  // 1 - cos of the sample's angle from the centre
  const float cosTheta = 1.0 - u;
  const float sinTheta = sqrt(max(0.0, u * (2.0 - u)));
  const float phi      = M_TWO_PI * xi.y;
  float3      tangent, bitangent;
  orthonormalBasis(centre, tangent, bitangent);
  toLight = normalize((tangent * cos(phi) + bitangent * sin(phi)) * sinTheta + centre * cosTheta);
  pdf     = 1.0 / (M_TWO_PI * oneMinusCos);
  return frame.sunIrradiance.rgb * pdf;
}

// Whether `direction` lies in the sun's disk: 1 - cos of its angle from the centre, as half the
// squared distance between them (exact for a small disk), within the disk's
bool inSun(PathFrame frame, float3 direction)
{
  const float3 apart = direction - frame.toSun.xyz;
  return frame.toSun.w > 0.0 && 0.5 * dot(apart, apart) <= frame.toSun.w;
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

// The light a light sample adds to the pixel through the BSDF at `hit`, along a path of `throughput`
// toward the eye along `toEye`: a direction toward the light and its radiance, `pdf` its light-sample
// pdf (DIRAC for a point), weighed against the BSDF's sample unless no BSDF sample follows (`last`).
// Its shadow ray is traced only as often as it can matter to a pixel holding `rest` of light
// (contribution_roulette.h; 0: always).
float3 lightThrough(PathFrame frame, Hit hit, PbrMaterial mat, float3 toEye, float3 throughput, float3 toLight,
                    float3 radiance, float pdf, bool last, float rest, inout uint seed)
{
  if(pdf == 0.0 || maxChannel(radiance) <= 0.0)
    return float3(0.0);
  BsdfEvaluateData eval = {};
  eval.k1               = toEye;
  eval.k2               = toLight;
  eval.xi               = rand3(seed);
  bsdfEvaluateAll(eval, mat);
  const float3 bsdf = eval.bsdf_diffuse + eval.bsdf_glossy;  // with the cosine
  if(maxChannel(bsdf) <= 0.0)
    return float3(0.0);
  const float weight = pdf == DIRAC ? 1.0 : (last ? 1.0 : powerHeuristic(pdf, eval.pdf)) / pdf;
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

  const float3 origin  = leaveSurface(hit.pos, dot(toLight, hit.Ng) >= 0.0 ? hit.Ng : -hit.Ng);
  const float  through = visibility(frame, origin, toLight);
  return through > 0.0 ? light * through : float3(0.0);
}

// One sample of the light reaching the eye through the pixel at `pixel`, jittered by `seed`; `rest` is
// the light the pixel holds, which the shadow rays' roulette goes by (0: none)
float3 tracePath(PathFrame frame, uint2 pixel, float rest, inout uint seed)
{
  // a Gaussian jitter about the pixel's centre (Box-Muller)
  const float2 u      = float2(rand(seed), rand(seed));
  const float  r      = sqrt(-2.0 * log(max(u.x, kMinGaussianUniform)));
  const float2 offset = 0.5 + kPixelSigma * r * float2(cos(M_TWO_PI * u.y), sin(M_TWO_PI * u.y));
  const float2 ndc    = (float2(pixel) + offset) / float2(frame.size) * 2.0 - 1.0;

  RayDesc ray   = {};
  ray.Origin    = frame.eye.xyz;
  ray.Direction = normalize(frame.forward.xyz + ndc.x * frame.right.xyz - ndc.y * frame.up.xyz);
  ray.TMin      = 0.0;
  ray.TMax      = kRayFar;

  float3 sample        = float3(0.0);
  float3 throughput    = float3(1.0);
  float  pathRoughness = 0.0;    // the roughest bounce so far (DIRECT_PATH_ROUGHNESS)
  float  lastPdf       = DIRAC;  // the BSDF sample's pdf the ray left its last surface with
  bool   indirect      = false;  // whether that surface's light is indirect, by the path before it
  for(uint depth = 0; depth < frame.maxBounces; depth++)
  {
    Hit hit = {};
    if(!traceNearest(frame, ray, seed, hit))
    {
      if(depth == 0)
        return background(frame, ray.Direction);  // the camera's backplate
      // what the BSDF's sample saw, weighed against the light samples that could have found it
      float3 light = environmentLight(frame, ray.Direction);
      if(lastPdf != DIRAC && environmentLights(frame))
        light *= powerHeuristic(lastPdf, environmentPdf(frame, ray.Direction));
      if(sunOn(frame) && inSun(frame, ray.Direction))
      {
        const float sunPdf = 1.0 / (M_TWO_PI * frame.toSun.w);
        light += frame.sunIrradiance.rgb * sunPdf * (lastPdf == DIRAC ? 1.0 : powerHeuristic(lastPdf, sunPdf));
      }
      addLight(frame, sample, throughput * light, indirect);
      break;
    }

    const PbrMaterial mat   = defaultPbrMaterial(hit.baseColor, hit.metallic, max(hit.roughness, kMinRoughness), hit.N, hit.Ng);
    const float3      toEye = -ray.Direction;
    const bool        last  = depth + 1 == frame.maxBounces;
    indirect                = pathRoughness > kDirectPathRoughness;

    // light samples: the environment's and the sun's
    if(environmentLights(frame))
    {
      float3       toLight;
      float        pdf;
      const float3 radiance = sampleEnvironment(frame, rand3(seed), toLight, pdf);
      addLight(frame, sample, lightThrough(frame, hit, mat, toEye, throughput, toLight, radiance, pdf, last, rest, seed), indirect);
    }
    if(sunOn(frame))
    {
      float3       toLight;
      float        pdf;
      const float3 radiance = sampleSun(frame, float2(rand(seed), rand(seed)), toLight, pdf);
      addLight(frame, sample, lightThrough(frame, hit, mat, toEye, throughput, toLight, radiance, pdf, last, rest, seed), indirect);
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
    bsdfSampleMixture(bsdf, mat);
    if(bsdf.event_type == BSDF_EVENT_ABSORB)
      break;
    throughput *= bsdf.bsdf_over_pdf;
    lastPdf = bsdf.pdf;

    float eventRoughness = 1.0;  // diffuse
    if((bsdf.event_type & BSDF_EVENT_IMPULSE) != 0)
      eventRoughness = 0.0;
    else if((bsdf.event_type & BSDF_EVENT_GLOSSY) != 0)
      eventRoughness = sqrt(max(mat.roughness.x, mat.roughness.y));
    pathRoughness = max(pathRoughness, eventRoughness);

    ray.Origin    = leaveSurface(hit.pos, dot(bsdf.k2, hit.Ng) >= 0.0 ? hit.Ng : -hit.Ng);
    ray.Direction = bsdf.k2;
  }
  return sample;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  const PathFrame frame = g_push.frame[0];
  if(id.x >= frame.size.x || id.y >= frame.size.y)
    return;

  // the pixel's mean so far: what this sample adds to, and what its shadow rays' roulette goes by once
  // there are a few samples in it (the earlier samples', which this one has no part in: unbiased)
  const uint   n    = g_push.sample;
  const float3 mean = n == 0 ? float3(0.0) : g_light[id.xy].rgb;
  const float  rest = n >= kShadowRouletteFrom && frame.shadowShare > 0.0 ? luminance(mean) : 0.0;

  uint   seed   = xxhash32(uint3(id.xy, n));
  float3 sample = tracePath(frame, id.xy, rest, seed);
  if(any(isnan(sample)) || any(isinf(sample)))
    sample = float3(0.0);  // it still counts in the mean, as the old renderer counts it
  const float brightest = maxChannel(sample);
  if(brightest > kMaxSampleLight)
    sample *= kMaxSampleLight / brightest;

  g_light[id.xy]     = float4((mean * float(n) + sample) / float(n + 1), 1.0);
}
