// What View › Display's modes draw (render::DisplayMode; the old app's Display menu and its renderer's
// debug views: common.h.slang's applyVisualization, debug_colors.h.slang, pixel_time.h.slang and
// nvshaders' falseColorExposure): Clay's material, Wire's lines, and the colours of the views that check
// the scene in place of the picture, which are display values (sRGB-encoded) the develop pass shows as
// they are. Read by the shaders and by C++ (render/tests, the app's legend).
#ifndef FV_DISPLAY_MODES_H
#define FV_DISPLAY_MODES_H

#ifdef __cplusplus
#include "engine/render/shaders/mid_grey.h"
#include "engine/render/shaders/cpp_hlsl.h"
namespace fv::render::shaderio {
#else
#include "mid_grey.h"
#endif

/// A value's size, whatever its sign (HLSL's abs, which C++'s headers bring in apart)
inline float absOf(float x) {
  return x < 0.0F ? -x : x;
}

// --- Clay: one neutral material on every surface the rays meet, lit as the picture is (the old
// renderer's eClay: its base colour, a dielectric of glTF's reflection, half rough)

/// Clay's base colour, linear: a warm light grey (the old renderer's)
static const float3 kClayBaseColor = float3(0.8F, 0.75F, 0.7F);
static const float  kClayRoughness = 0.5F;  ///< perceptual: the old renderer's GGX alpha of 0.25

// --- Wire: the edges of the triangles the camera's rays meet, over the picture in red (the old
// renderer's WIREFRAME: nvshaders' WIREFRAME_THIN, its line and its soft edge in pixels, mixed into the
// light toward kWireColor before the exposure, which PathFrame::wireScale takes back out)

/// Wire's lines' colour as the picture shows them, whatever the exposure (the old renderer's red)
static const float3 kWireColor     = float3(0.9F, 0.0F, 0.0F);
static const float  kWireThickness = 0.3F;  ///< pixels across the edge, its two sides together
static const float  kWireSmoothing = 2.0F;  ///< the soft edge, in thicknesses
/// Twice a triangle's area is taken as at least this, square scene units: a sliver never divides by nothing
static const float kWireLeastArea = 1e-20F;

/// How much of a pixel a triangle's edges cover where a ray meets it at barycentrics `barys` (its three
/// corners' shares), each moving by `deltas` across the pixel (wireDeltas): nvshaders' processWireframe
inline float wireCover(float3 barys, float3 deltas) {
  const float  half  = 0.5F * kWireThickness;
  const float  soft  = kWireThickness * kWireSmoothing;
  const float3 along = smoothstep(deltas * half, deltas * (half + soft), barys);
  return 1.0F - min(along.x, min(along.y, along.z));
}

/// How much each barycentric moves across a pixel `footprint` scene units wide where a ray meets a
/// triangle whose sides opposite its corners are `sides` long and twice whose area is `twiceArea`: its
/// height over each corner is twiceArea / side (the old renderer's computeMeshWireframe)
inline float3 wireDeltas(float3 sides, float twiceArea, float footprint) {
  return footprint * sides / max(twiceArea, kWireLeastArea);
}

// --- the views of ids and values: a colour a pixel, flat

/// What isn't a material or a prop's part (the ground): grey, as nothing has
static const float3 kNothingColor = float3(0.35F, 0.35F, 0.35F);

/// idColor's: ids are taken modulo this before their hue is stepped, so the step's product keeps a
/// float's precision (2^16 ids; past them the colours repeat)
static const uint kIdHueWrap = 65536U;
/// The golden ratio's fraction (0.618...): the hue's step from one id to the next, round the circle
static const float kIdHueStep = 0.6180339887F;
/// The three brightnesses ids take in turn: bright, middle and dark
static const float kIdLevelBright = 0.95F;
static const float kIdLevelMiddle = 0.72F;
static const float kIdLevelDark   = 0.5F;
/// The white mixed into each id's pure hue, so none is pure and none black
static const float kIdWhite = 0.2F;

/// A colour of its own for an id (a material, a prop's part): its hue steps round the circle by the
/// golden ratio, so ids one apart are 0.38 of the circle apart and the first few dozen spread evenly;
/// its brightness takes one of three levels in turn, which parts ids that land near in hue. A little
/// white in each: no colour is pure, none black. The old renderer's idColor.
inline float3 idColor(uint id) {
  const float  t     = float(id % kIdHueWrap) * kIdHueStep;
  const float  hue   = (t - floor(t)) * 6.0F;  // round the six sides of the RGB hexagon
  const uint   third = id % 3U;
  const float  level = third == 0U ? kIdLevelBright : (third == 1U ? kIdLevelMiddle : kIdLevelDark);
  const float3 pure  = float3(clamp(absOf(hue - 3.0F) - 1.0F, 0.0F, 1.0F), clamp(2.0F - absOf(hue - 2.0F), 0.0F, 1.0F),
                              clamp(2.0F - absOf(hue - 4.0F), 0.0F, 1.0F));
  return (pure * (1.0F - kIdWhite) + float3(kIdWhite, kIdWhite, kIdWhite)) * level;
}

/// Display › Object's id of a prop's node (GpuPart::prop, GpuPart::node): the same for the same node
/// whatever else the scene holds, one apart from the next node's, and far from another prop's
inline uint objectId(uint prop, uint node) {
  uint h = prop * 747796405U + 2891336453U;  // PCG's step, so neighbouring props scatter
  h      = ((h >> ((h >> 28U) + 4U)) ^ h) * 277803737U;
  h      = (h >> 22U) ^ h;
  return h + node;
}

/// Viridis (matplotlib's, by Smith and van der Walt): dark violet through blue and green to yellow,
/// brighter all the way, read the same by most colour-blind eyes. Its five-stop palette (#440154,
/// #3b528b, #21918c, #5ec962, #fde725), between the stops linearly; `t` 0 to 1, clamped.
inline float3 viridis(float t) {
  const float  x = clamp(t, 0.0F, 1.0F) * 4.0F;
  const float  i = min(floor(x), 3.0F);
  const float  f = x - i;
  const float3 a = i < 1.0F ? float3(0.267F, 0.004F, 0.329F) :
                   i < 2.0F ? float3(0.231F, 0.322F, 0.545F) :
                   i < 3.0F ? float3(0.129F, 0.569F, 0.549F) :
                              float3(0.369F, 0.788F, 0.384F);
  const float3 b = i < 1.0F ? float3(0.231F, 0.322F, 0.545F) :
                   i < 2.0F ? float3(0.129F, 0.569F, 0.549F) :
                   i < 3.0F ? float3(0.369F, 0.788F, 0.384F) :
                              float3(0.992F, 0.906F, 0.145F);
  return a + (b - a) * f;
}

/// Display › Density's scale: a triangle's size (the side of the square of twice its area, metres: a
/// quad's side, where a mesh of quads is cut in two) on a log scale from half a millimetre (0) to half a
/// metre (1), ten stops; a subdivision level halves it, a tenth of the ramp
static const float kTriangleSizeLog2Min = -11.0F;  ///< 0.49 mm, the ramp's violet end
static const float kTriangleSizeLog2Max = -1.0F;   ///< 50 cm, its yellow end

inline float triangleSizeRamp(float size) {
  if(!(size > 0.0F))
    return 0.0F;
  return clamp((log2(size) - kTriangleSizeLog2Min) / (kTriangleSizeLog2Max - kTriangleSizeLog2Min), 0.0F, 1.0F);
}

/// Display › Facing: magenta where the shading normal (its maps' with it) turns away from the eye though
/// the face doesn't, as `shadingFacing` (its cosine to the eye) says; elsewhere grey, the brighter the
/// more squarely the face meets the eye (`faceFacing`, its cosine)
static const float3 kFacingAwayColor = float3(0.95F, 0.2F, 0.75F);
static const float  kFacingGreyFrom  = 0.25F;  ///< a face seen edge on
static const float  kFacingGreyRange = 0.6F;   ///< and what a face seen square on adds

inline float3 facingColor(float shadingFacing, float faceFacing) {
  if(shadingFacing <= 0.0F)
    return kFacingAwayColor;
  const float grey = kFacingGreyFrom + kFacingGreyRange * absOf(faceFacing);
  return float3(grey, grey, grey);
}

// --- Display › Time: how long each pixel's thread ran by the GPU's clock (VK_KHR_shader_clock, the
// device's), against the frame's average pixel, and the frame's time summed by what each pixel's camera
// ray met first (the old renderer's pixel_time.h.slang)

/// The sums: kPixelTimeWords uints a slot (the clock's ticks shifted down by kPixelTimeUnitShift, low and
/// high, then the samples, and one unused). A slot is what the camera's first ray met:
static const uint kPixelTimeWords  = 4U;
static const uint kPixelTimeSky    = 0U;  ///< nothing: the background
static const uint kPixelTimeGround = 1U;  ///< the ground
static const uint kPixelTimeOther  = 2U;  ///< a prop past the slots there are room for
static const uint kPixelTimeProp   = 3U;  ///< the first prop's: kPixelTimeProp plus its id (GpuPart::prop)
/// The sums count 16 of the clock's ticks as one, so a warp's 32 pixels fit a uint even in a frame of a
/// second (NVIDIA's device clock is in nanoseconds); the image keeps every tick
static const uint kPixelTimeUnitShift = 4U;
/// The most units one pixel's sample adds to the sums: a stalled thread's time (a TDR's, a clock that
/// jumped) is held within half a uint, so it can't carry into the high word on its own
static const uint kPixelTimeMostUnits = 0x7FFFFFFFU;
/// The view's scale: a pixel's sample against the frame's average, from an eighth (0) to eight times it
/// (1) on a log scale, the average in the middle
static const float kPixelTimeStops = 3.0F;
/// The least ratio taken the log of: a pixel that took no time is an eighth all the same
static const float kPixelTimeLeastRatio = 1e-6F;

/// The slot a pixel's time goes to: what its camera ray met first (`prop`, or the ground, or nothing),
/// among `room` slots
inline uint pixelTimeSlot(bool hit, bool ground, uint prop, uint room) {
  if(!hit)
    return kPixelTimeSky;
  if(ground)
    return kPixelTimeGround;
  return kPixelTimeProp + prop < room ? kPixelTimeProp + prop : kPixelTimeOther;
}

inline float pixelTimeRamp(float ratio) {
  return clamp((log2(max(ratio, kPixelTimeLeastRatio)) + kPixelTimeStops) / (2.0F * kPixelTimeStops), 0.0F, 1.0F);
}

inline float3 pixelTimeColor(float ratio) {
  return viridis(pixelTimeRamp(ratio));
}

// --- Display › Exposure: the picture in false colour (nvshaders' falseColorExposure): whole stops around
// middle grey in nine bands of inferno, each a stop wide and centred on its stop, -4 and below dark
// violet, 0 the middle band's red, +4 and above pale yellow; where the picture clips (a channel at its
// top) green, where it crushes (every channel under half an 8-bit step) blue, whatever the stop

/// The bands, a stop each about mid grey (shaders/mid_grey.h), the middle one its own
static const int    kFalseColorBands = 9;
static const float  kFalseColorLeast = 1e-12F;                              ///< the least luminance taken the log of
static const float  kClipLevel       = 254.5F / 255.0F;                     ///< a channel at the top of 8 bits
static const float  kCrushLevel      = 0.5F / 255.0F;                       ///< and every channel at the bottom
static const float3 kClippedColor    = float3(0.0F, 1.0F, 77.0F / 255.0F);  ///< where the picture clips: green
static const float3 kCrushedColor    = float3(26.0F / 255.0F, 115.0F / 255.0F, 1.0F);  ///< where it crushes: blue

/// The band of an exposed `luminance` (what the tone map takes): 0 at four stops under mid grey or less,
/// 4 within half a stop of it, 8 at four stops over or more
inline int exposureBand(float luminance) {
  const float stops = log2(max(luminance, kFalseColorLeast) / kMidGrey);
  return int(clamp(floor(stops + 0.5F), -4.0F, 4.0F)) + 4;
}

/// A band's colour, sRGB-encoded: inferno's nine stops
inline float3 exposureBandColor(int band) {
  return band <= 0 ? float3(22.0F, 11.0F, 57.0F) / 255.0F :
         band == 1 ? float3(66.0F, 10.0F, 104.0F) / 255.0F :
         band == 2 ? float3(106.0F, 23.0F, 110.0F) / 255.0F :
         band == 3 ? float3(147.0F, 38.0F, 103.0F) / 255.0F :
         band == 4 ? float3(188.0F, 55.0F, 84.0F) / 255.0F :
         band == 5 ? float3(221.0F, 81.0F, 58.0F) / 255.0F :
         band == 6 ? float3(243.0F, 120.0F, 25.0F) / 255.0F :
         band == 7 ? float3(252.0F, 165.0F, 10.0F) / 255.0F :
                     float3(246.0F, 215.0F, 70.0F) / 255.0F;
}

/// The false colour of a pixel whose exposed light has `luminance` and which the picture shows as
/// `shown` (sRGB-encoded, graded)
inline float3 exposureFalseColor(float luminance, float3 shown) {
  const float top = max(shown.x, max(shown.y, shown.z));
  if(top >= kClipLevel)
    return kClippedColor;
  if(top < kCrushLevel)
    return kCrushedColor;
  return exposureBandColor(exposureBand(luminance));
}

// --- Display › Samples: the samples each pixel of the still needs before its noise settles under Keep
// detail's threshold (still_keep.h's measure, the old renderer's adaptive stop's: a pixel's noise falls
// as one over the root of its samples), from the fewest Keep detail trusts (violet) to the still's cap
// (yellow), on a log scale

/// The samples a pixel needs whose noise squared (stillKeepNoise) is `noiseSquared` at `samples`, for a
/// threshold of `threshold`, within `least` and `most`; `most` where its noise is too uncertain to tell
inline float samplesNeeded(float noiseSquared, float samples, float threshold, float least, float most) {
  if(noiseSquared < 0.0F || !(threshold > 0.0F))
    return most;
  return clamp(samples * noiseSquared / (threshold * threshold), least, most);
}

/// Where `samples` lies between `least` (0) and `most` (1), on a log scale
inline float samplesRamp(float samples, float least, float most) {
  if(!(most > least))
    return 1.0F;
  return clamp(log2(max(samples, least) / least) / log2(most / least), 0.0F, 1.0F);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
