// What the passes' shaders and the C++ that feeds them share: one definition, read by both, so their
// layouts can't drift. Every field is 4 or 8 bytes wide or a float4, laid out so the C++ and the
// shader's buffer layouts agree; the passes' .cpp files check the C++ sizes.
#ifndef FV_SHADER_IO_H
#define FV_SHADER_IO_H

#include "world_io.h"

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float4 = glm::vec4;
using uint2  = glm::uvec2;
#define FV_ADDRESS(T) uint64_t
#else
#define FV_ADDRESS(T) T*
#include "sky/sky_io.h.slang"  // SkyFrame, which PathFrame::sky points at
#include "weather_io.h"        // PathWeather, which PathFrame::weather points at
#endif

/// One entry of the part table: where a part's vertices and triangles are, and its material.
/// Positions and normals are packed xyz floats (12 bytes a vertex), texture coordinates xy floats,
/// tangents xyzw floats (scene::Vertices::tangents), colours 8 bits a channel in a word (scene::Vertices::
/// colors), indices 32-bit. Parts that share a vertex set point at the same vertices. No normals (0): its
/// faces are shaded flat; no texture coordinates (0): its textures are read at their corner; no tangents
/// (0): a normal map bends about a tangent of its own; no colours (0): white.
struct GpuPart {
  FV_ADDRESS(float) positions;
  FV_ADDRESS(float) normals;
  FV_ADDRESS(float) texCoords;
  FV_ADDRESS(float4) tangents;
  FV_ADDRESS(uint32_t) colors;
  FV_ADDRESS(uint32_t) indices;
  uint32_t material;
  /// An emitting part's first triangle among its instance's emitters (PathFrame::instanceEmitters): the
  /// emitting triangles of its BLAS's parts before it
  uint32_t emitterOffset;
  uint32_t prop;  ///< the document's prop it is of (scene::Placement::prop), 0 none: what the selection outlines
  uint32_t node;  ///< and the node of its model that placed it first (scene::Placement::node): Display › Object's
};

/// GpuTexture::image's value for a material without that texture
static const int32_t kNoTexture = -1;

/// A material's texture (scene::TextureRef): which of the scene's textures (set 1), or kNoTexture, and
/// how its coordinates move first (KHR_texture_transform)
struct GpuTexture {
  float2   offset;
  float2   scale;
  float    rotation;  ///< radians, counter-clockwise
  int32_t  image;
  uint32_t decodeSrgb;  ///< 1: its colour is sRGB-encoded in a format that doesn't decode it (scene::Image::decodeSrgb)
  uint32_t twoChannels;  ///< 1: its image has two channels (BC5, R8G8): a normal map's z is made from x and y
};

/// GpuMaterial::alpha's values, scene::Material::Alpha's: what the base colour's alpha means
static const uint32_t kAlphaOpaque = 0;
static const uint32_t kAlphaMask   = 1;  ///< a cut-off at alphaCutoff
static const uint32_t kAlphaBlend  = 2;  ///< how much of the light the surface stops

/// A material (scene::Material): its factors, each times its texture where it has one
struct GpuMaterial {
  float4     baseColor;  ///< alpha: how opaque, unless `alpha` is kAlphaOpaque
  float      metallic;
  float      roughness;
  float      normalScale;  ///< the normal map's x and y's
  float      alphaCutoff;  ///< kAlphaMask's
  GpuTexture baseColorTexture;
  GpuTexture metallicRoughnessTexture;  ///< roughness in green, metallic in blue
  GpuTexture normalTexture;             ///< tangent space (GpuPart::tangents)
  uint32_t   alpha;
  uint32_t   film;                  ///< 1: a sheet seen through (scene::Material::film)
  uint32_t   woven;                 ///< 1: a weave, more opaque at a slant (scene::Material::woven, woven_opacity.h)
  float      ior;                   ///< the dielectric's index of refraction (KHR_materials_ior)
  float4     specularColor;         ///< rgb: KHR_materials_specular's colour; w: its factor
  GpuTexture specularTexture;       ///< alpha: times specularColor.w
  GpuTexture specularColorTexture;  ///< rgb: times specularColor.rgb
  float      specular2;             ///< the second specular lobe's weight (scene::Material::specular2)
  float      specular2Roughness;    ///< and its roughness, perceptual
  /// The normal map's slopes' variance times its scale squared: its relief's own shadow (nvshaders'
  /// bumpShadowing); -1 not known
  float      normalSlopeVariance;
  float      pad1;
  GpuTexture specular2Texture;           ///< red: times specular2
  GpuTexture specular2RoughnessTexture;  ///< green: times specular2Roughness
  float4 emissive;  ///< rgb: the radiance it gives off; w: 1 when off its front alone (scene::Material::emitsFrontOnly)
  GpuTexture emissiveTexture;  ///< rgb: times emissive.rgb
};

/// GpuLight::type's values (scene::Light::Type's)
static const uint32_t kLightPoint       = 0;
static const uint32_t kLightSpot        = 1;
static const uint32_t kLightDirectional = 2;

/// GpuLight::profile's value for a light without a photometric web
static const uint32_t kNoProfile = 0xFFFFFFFFu;
/// A photometric web's samples (scene::LightProfile::kSamples): one a degree from the axis to straight back
static const uint32_t kProfileSamples = 181;

/// A light of the scene (scene::PlacedLight): a point or a spot, a sphere seen from afar as a point; or
/// a directional light, a disk in the sky
struct GpuLight {
  float4 position;   ///< xyz; w: a point's or a spot's sphere's radius, 0 for a point
  float4 direction;  ///< xyz: the way a spot or a directional light shines, unit length; w: a directional light's disk's 1 - cos of its angular radius, 0 for a point
  float4   intensity;  ///< rgb: its colour times its intensity (scene::Light::intensity); w unused
  float    cosOuter;   ///< a spot's cone's, where its light is gone
  float    cosInner;   ///< and where it starts to fall off
  uint32_t type;
  uint32_t profile;  ///< its photometric web's first sample in PathFrame::lightProfiles, about `direction`; kNoProfile for none
};

/// PathFrame::instanceEmitters' value for an instance that gives off no light
static const uint32_t kNoEmitter = 0xFFFFFFFFu;

/// An emitting triangle as the world has it (scene_lights.hpp): a light sample draws one by its power,
/// in one step by Vose's alias method, and a point on it
struct GpuEmitter {
  float4 p0;  ///< xyz: its first corner; w: the chance of keeping this entry once drawn, else its alias
  float4 p1;  ///< xyz: its second; w: its share of the table's power per unit of its area (a sample's pdf is this times d^2 / cos)
  float4   p2;   ///< xyz: its third
  float2   uv0;  ///< its corners' texture coordinates, for an emissive texture
  float2   uv1;
  float2   uv2;
  uint32_t alias;     ///< the entry taken in its place when it isn't kept
  uint32_t material;  ///< what it gives off (GpuMaterial::emissive, emissiveTexture)
};

/// What the path tracer (path_trace.slang) reads each frame, from a buffer the renderer updates
/// before it (PathTracePush::frame). The ray of the pixel at x, y (-1 to 1, y down the image) leaves
/// `eye` along forward + x * right + y * up (scene::RayFrame).
struct PathFrame {
  float4 eye;
  float4 forward;
  float4 right;
  float4 up;
  float4 envRotation;  ///< the quaternion (x, y, z, w) the environment is turned by about +Y
  float4 envColor;  ///< rgb: the environment's colour all round when it has no image, its image's tint when it has; w: 1 when it has
  float4 backgroundColor;  ///< rgb: what the camera sees where nothing is hit, when that is a colour; w: 1 then
  float4 ground;       ///< x: the plane's height; y, z: its fade disk's centre (x, z); w: the disk's radius, 0: no fade
  float4 groundColor;  ///< rgb: its base colour; w: 1 when there is a ground
  float4 toSun;  ///< xyz: unit, toward the sun's centre; w: 1 - the cosine of its disk's half angle, 0 for a point
  float4 sunIrradiance;  ///< rgb: what it gives a surface facing it; w: 1 when the sun is on
  float4 prevEye;        ///< the camera of the last DLSS frame, unjittered, as eye to up: what motion is from
  float4 prevForward;
  float4 prevRight;
  float4 prevUp;
  FV_ADDRESS(GpuPart) parts;
  FV_ADDRESS(GpuMaterial) materials;
  uint2    size;          ///< the light image's
  float    envIntensity;  ///< the environment's light's multiplier
  float    envBlur;  ///< the background's blur, 0 to 1 of the image's mip levels (environmentBlur, studio.hpp); 0 sharp
  float    groundRoughness;  ///< the ground's, perceptual
  uint32_t maxBounces;       ///< the surface hits a path may have, the camera's the first
  float    fireflyClamp;     ///< the brightest channel indirect light may add to a sample, in scene light
  float shadowShare;  ///< a light sample adding less than this share of the pixel's light is rouletted (contribution_roulette.h); 0: never
  float2 jitter;     ///< a DLSS frame's ray's place in its pixel, from its centre
  float  depthNear;  ///< the depth guide's planes, in scene units along forward
  float  depthFar;
  float  pixelAngle;  ///< the angle a pixel spans, radians: how fast a ray's cone widens (textures' level of detail)
  /// A far cut-out's cells, in ray cones across where a ray meets it (cutout_cell.h): a DLSS frame's,
  /// a pixel of its input; 0 on the still's samples, which read the texel they hit
  float cutoutCells;
  /// Depth of field's thin lens: the aperture's radius in scene units (0: a pinhole, all in focus), the
  /// focus plane's distance along forward, the aperture's blades (aperture.h: under 3 round) and the
  /// angle of a corner, radians
  float    aperture;
  float    focusDistance;
  uint32_t blades;
  float    bladeRotation;
  uint32_t lightCount;    ///< the scene's lights (`lights`)
  uint32_t emitterCount;  ///< its emitting triangles (`emitters`); 0: none
  FV_ADDRESS(GpuLight) lights;
  FV_ADDRESS(GpuEmitter) emitters;
  /// Each TLAS instance's first emitting triangle among `emitters` (kNoEmitter for none): a hit's is
  /// that plus its part's GpuPart::emitterOffset plus its triangle's index
  FV_ADDRESS(uint32_t) instanceEmitters;
  /// The lights' photometric webs (GpuLight::profile), kProfileSamples each, peak 1
  FV_ADDRESS(float) lightProfiles;
  uint32_t display;      ///< what the camera's rays draw (View › Display): a kDisplay value
  float pixelTimeScale;  ///< kDisplayTime: one over the clock's ticks the frame's average sample took; 0 not known yet
  /// kDisplayTime: the frame's time summed by what each pixel met first, kPixelTimeWords a slot (display_modes.h);
  /// none: not summed
  FV_ADDRESS(uint32_t) pixelTimes;
  uint32_t pixelTimeSlots;  ///< the slots pixelTimes has room for
  float    wireScale;       ///< kDisplayWire: what its lines' colour is scaled by, one over the tone map's exposure
  /// A view that checks the scene: the look's exposure its background is developed at where the camera's ray
  /// meets nothing (Neutral's curve, whose midtones are ACES's at its own scale)
  float flatExposure;
  /// What the light a sample adds is multiplied by as it is kept (the old renderer's ptOutputScale): a night's
  /// light, a millionth of the day's, brought up by whole powers of four toward 1 so the moving view's half
  /// floats keep it; the develop pass takes the exposure over it. 1 by day and for display values.
  float lightScale;
  /// The physical sky (render/sky.hpp's SkyFrame): its light, its sun's disk and its lighting field's sums;
  /// none under any other environment
  FV_ADDRESS(SkyFrame) sky;
  /// The weather (render/weather.hpp: the haze, the ground's water and the shadow catcher, the rain where it
  /// lands, the skin's water); none without any
  FV_ADDRESS(PathWeather) weather;
  /// A planet under the scene (world_io.h): its sea, its lakes' material, the water's motion and the
  /// bodies in its sky; GpuWorld::seaTop's w 0 for none
  GpuWorld world;
};

/// PathFrame::display's values: what the camera's rays draw (render::DisplayMode's pathView). The light
/// of the scene, as lit (kDisplayShaded, kDisplayClay, kDisplayWire), or a display value a pixel that
/// the develop pass shows as it is (the rest)
static const uint32_t kDisplayShaded   = 0;
static const uint32_t kDisplayClay     = 1;  ///< one neutral material on every surface
static const uint32_t kDisplayWire     = 2;  ///< the light, with the edges of the triangles the camera meets over it
static const uint32_t kDisplayNormals  = 3;  ///< the shading normal as a colour
static const uint32_t kDisplayMaterial = 4;  ///< a colour for each material
static const uint32_t kDisplayObject   = 5;  ///< a colour for each prop's node
static const uint32_t kDisplayDensity  = 6;  ///< the triangles' size
static const uint32_t kDisplayFacing   = 7;  ///< where the shading normal turns away from the eye
static const uint32_t kDisplayTime     = 8;  ///< how long each pixel took (path_trace_time.slang alone)

/// DevelopPush::view's values: how the develop pass shows the light (render::DisplayMode's developView)
static const uint32_t kDevelopPicture  = 0;  ///< developed through the look
static const uint32_t kDevelopExposure = 1;  ///< the picture in false colour: its stops about mid grey
static const uint32_t kDevelopFlat     = 2;  ///< display values, shown as they are
static const uint32_t kDevelopSamples  = 3;  ///< the samples each pixel of the still needs to settle

/// The path tracer's push constants: where this frame's PathFrame is, and which sample of the
/// pixel this is (0 starts the light over; in a DLSS frame, which frame, for its random numbers)
struct PathTracePush {
  FV_ADDRESS(PathFrame) frame;
  uint32_t sample;
  uint32_t guideSample;  ///< the still denoiser's guides' own (0 starts them over): they may begin after the light
  /// The first row this dispatch traces: a large picture's sample is traced a band of rows a dispatch
  /// (Renderer's kMostDispatchPixels), the dispatch's rows from here down; 0 for a whole picture
  uint32_t firstRow;
  uint32_t pad;
};

/// DevelopPush::toneMap's values (scene::Look::ToneMap's)
static const uint32_t kToneMapNeutral = 0;
static const uint32_t kToneMapAces    = 1;

/// The develop pass's push constants (develop.slang): how the light becomes the picture. Within the 256
/// bytes every Vulkan 1.4 GPU takes.
struct DevelopPush {
  float4   frameRect;     ///< the frame guide's x, y, width, height as fractions of the image; (0, 0, 1, 1) for none
  float4   inputRows[3];  ///< the light's matrix before the tone map, a row each (xyz): its exposure and white balance
  uint2    size;          ///< the picture's
  uint32_t toneMap;       ///< the curve after the exposure: kToneMapNeutral or kToneMapAces
  float    lightShare;    ///< how much of the light is the accumulation's, the rest Ray Reconstruction's
  float    contrast;      ///< the grade after the curve (scene::Look's): about mid grey, 1 as it is
  float    saturation;    ///< 1 as it is
  float    vibrance;      ///< 0 as it is
  float    vignette;      ///< 0 none
  float    exposure;      ///< the tone map's: the units of bloom's glow and local exposure's stops
  float    bloom;         ///< of each pixel's light, the share bloom's glow takes: 0 none
  float    bloomStar;     ///< of the glow, the star's share: 0 none
  float    liftShadows;   ///< local exposure's: 0 none
  float    holdHighlights;  ///< 0 none
  uint32_t view;            ///< how the light is shown: a kDevelop value
  /// The HDR display's peak in SDR whites (render::HdrLevels::peak): the picture is written for it too,
  /// linear and relative to SDR white (hdr_output.h); 0 none
  float    hdrPeak;
  uint32_t samples;  ///< kDevelopSamples: the still's samples so far
  /// Local exposure's regions (its grid blurred, local_exposure.h), read where liftShadows or
  /// holdHighlights isn't 0
  FV_ADDRESS(float2) regions;
  uint32_t guideSamples;   ///< kDevelopSamples: those its moments are the mean of; 0 none
  uint32_t maxSamples;     ///< kDevelopSamples: the samples the still stops at
  float    keepThreshold;  ///< kDevelopSamples: the noise a pixel settles at, Keep detail's (stillKeepThreshold)
  float    pad;
};

/// The HDR compose pass's push constants (hdr_compose.slang): the developed picture, the overlays drawn
/// over it, as the HDR display is sent it
struct HdrComposePush {
  uint2    size;        ///< the images'
  uint32_t signal;      ///< kHdrScRgb or kHdrPq
  float    paperWhite;  ///< SDR white in the signal's units: scRGB's (80 nits 1), or nits for PQ
};

/// HdrComposePush::signal's values: how the HDR display is sent the picture (render::HdrSignal's)
static const uint32_t kHdrScRgb = 0;  ///< linear BT.709, 1 at 80 nits, in half floats
static const uint32_t kHdrPq    = 1;  ///< HDR10: BT.2020, encoded by SMPTE ST 2084's curve

/// Bloom's push constants (bloom.slang): a level of its pyramid from the one before (bloomDown), its
/// glow from the coarser level's (bloomUp), or the star (bloomStar). `a` and `b` are its sources.
struct BloomPush {
  uint2  size;    ///< the image written
  float2 aTexel;  ///< a texel of `a`, in its uv
  float2 bTexel;  ///< a texel of `b`, in its uv
  /// bloomDown from the light: the tone map's exposure, which the pyramid is taken in; 1 otherwise
  float   scale;
  float   limit;       ///< bloomDown from the light: a tap's brightest channel at most this (kBloomLimit); 0 none
  float   lightShare;  ///< bloomDown from the light: how much of it is `a`'s (the accumulation's), the rest `b`'s
  float   tail;        ///< bloomUp: the coarser glow's share (kBloomTail)
  int32_t blades;      ///< bloomStar: the aperture's
  float   rotation;    ///< bloomStar: its first corner, radians from the picture's right toward its top
  float   starStep;    ///< bloomStar: a tap's spacing, in `a`'s texels
  float   pad;
};

/// Local exposure's push constants (local_exposure.slang): its grid of the light (localExposureSplat),
/// and the grid blurred into its regions (localExposureBlur)
struct LocalExposurePush {
  FV_ADDRESS(float2) grid;     ///< the splat's: (stops summed, 2x2 blocks) each cell's bins, a cell's in a row
  FV_ADDRESS(float2) regions;  ///< the grid blurred, as the develop pass reads it
  uint2 size;                  ///< the light's
  float exposure;              ///< the tone map's: the stops are counted from mid grey after it
  float lightShare;            ///< how much of the light is the accumulation's, the rest Ray Reconstruction's
  float bloom;                 ///< bloom's glow's share of the light, which the regions are of too: 0 none
  float bloomStar;             ///< and the star's of the glow
};

/// A surface's material where a pick met it, as the path tracer reads it there (surface_read.h)
struct GpuSurface {
  float4 baseColor;      ///< rgb: its base colour, linear; w: how opaque it is there (1 for an opaque material)
  float4 specularColor;  ///< rgb: KHR_materials_specular's colour; w: its factor
  float4 emission;       ///< rgb: what it gives off toward the eye, in the scene's light; w: its index of refraction
  float4 factors;        ///< x: metallic; y: roughness; z: the second specular lobe's weight; w: its roughness
};

/// What a pick found (selection.slang's pick): written by the GPU, read back by SelectionPass
struct GpuPick {
  float4     position;   ///< xyz: where the camera's ray met the scene; w: how far along it, < 0 where it met nothing
  uint32_t   instance;   ///< the TLAS instance it met
  uint32_t   geometry;   ///< and the geometry of its BLAS
  uint32_t   primitive;  ///< and the triangle of that
  uint32_t   prop;       ///< the part's GpuPart::prop
  float2     barycentrics;  ///< where on the triangle: its second and third corners' shares
  float2     uv;            ///< its texture coordinates there (TEXCOORD_0's)
  float4     normal;   ///< xyz: its smooth normal in the world, turned to the eye; w: 1 seen from its front, else 0
  GpuSurface surface;  ///< its material there
};

/// The selection pass's push constants (selection.slang): a camera ray a pixel through the eye's frame
/// (scene::RayFrame, as the path tracer's), against the scene's part table and materials
struct SelectionPush {
  float4 eye;
  float4 forward;
  float4 right;
  float4 up;
  FV_ADDRESS(GpuPart) parts;
  FV_ADDRESS(GpuMaterial) materials;
  FV_ADDRESS(GpuPick) pick;  ///< pick: where it writes what it found
  uint2    size;             ///< the view's, in pixels
  uint2    pixel;            ///< pick: the pixel whose centre its ray goes through
  uint32_t selected;         ///< outline: the prop it outlines (GpuPart::prop); never 0
  uint32_t pad;
};

/// The still's Keep detail pass's push constants (still_keep.slang)
struct StillKeepPush {
  uint2    size;       ///< the images'
  float    threshold;  ///< the noise a pixel keeps its own light below, in the scene's light (stillKeepThreshold)
  uint32_t samples;    ///< in the still's light
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
