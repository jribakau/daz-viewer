// What the physical sky's passes and the path tracer share with the C++ that feeds them (render/sky.*):
// one definition read by both, in nvshaders' shaderio namespace as the old renderer's sky headers have
// it (the shaders copied from there include this in place of its shaderio.h).
#ifndef FV_SKY_IO_H
#define FV_SKY_IO_H 1

#include "nvshaders/slang_types.h"

#ifdef __cplusplus
#define FV_SKY_ADDRESS(T) uint64_t
#else
#define FV_SKY_ADDRESS(T) T*
#endif

NAMESPACE_SHADERIO_BEGIN()

// How many of a planet's bodies light its air and its clouds (the old renderer's WORLD_AIR_MAX): the
// world lane's planet sets them; the sky over a level land has none
#define WORLD_AIR_MAX 2

// The lighting field's size, lat-long (the old renderer's kEnvBakeSize): what rough reflections, the
// blurred background and the light samples read; the sun is a light of its own and the camera sees the
// sky per ray, so it needn't be sharper
#define SKY_BAKE_WIDTH 1024
#define SKY_BAKE_HEIGHT 512
// The grid its light samples are drawn over (kEnvSamplingGrid): a baked sky's light is smooth, its sun
// apart, so a coarse grid costs next to nothing in noise. 4 x 4 texels a cell.
#define SKY_GRID_WIDTH 256
#define SKY_GRID_HEIGHT 128
#define SKY_GRID_CELL 4
// The grid's sum pyramid (sky_bake.slang's pyramid): its levels from the grid down to one cell, each
// half the last each way (the first step halves only the width: the grid is twice as wide as high)
#define SKY_PYRAMID_LEVELS 9
#define SKY_PYRAMID_FLOATS 43691
// The bake's workgroup, a side: 16 x 16 texels, 4 x 4 cells
#define SKY_BAKE_GROUP 16
// The pyramid pass's threads: one workgroup sums every level
#define SKY_PYRAMID_THREADS 1024
// The floor's reflectance the meter takes (the panel's default ground, 20% grey): the sky's light on a
// figure is the sky itself and the floor's bounce of it (sky_bake.slang)
#define SKY_METER_FLOOR_ALBEDO 0.2F
// The meter's sums after the grid's cells (SkyBakePush::meterAddress): the sun's share past the clouds and
// 1, then the air's shares
#define SKY_METER_EXTRA 2

// The solar disk the bake publishes (the old renderer's SkySunDisk): what the lighting field leaves out
// for the sun's own light, the background and the meter
struct SkySunDisk {
  float3 radiance;          // in the sky's units, under a clear sky: the clouds' share is taken where its light lands
  float  cosAngularRadius;  // the disk's
  float  angularRadius;     // radians
  // The cosine of the zenith angle the ground starts at, for the observer the sky was baked from: a ray
  // below it ends on the planet, so the sun behind it isn't drawn
  float horizonMu;
  float observerRadius;  // that observer's distance from the planet's centre, km
  // The clouds', 1 and 1 without them: the sun's transmittance through them from the scene's origin (the
  // meter's), and the share of the distant ground and air the sun still reaches under them
  float cloudShadow;
  float sunlitGround;
  int   cloudPreview;  // 1 while a drag's preview image holds the clouds of the moment
  // The top of the clouds' highest layer, km above the surface (0 without), and the share of the sky's
  // light they leave on the air
  float  cloudTop;
  float  cloudSkyShare;
  float3 moonRadiance;  // the moon's disk as the sun's would be along the moon's ray, through the same air
  float  _pad0;
};

// A star of the night sky (render/night_stars.*, night_sky.h.slang): toward it, celestial (J2000), and its
// light against the sun's above the air, in its colour
struct NightStar {
  float3 direction;
  float  _pad0;
  float3 light;
  float  _pad1;
};

// The stars of a cell of the night sky's grid: where they begin in the stars' table, and how many
struct NightStarCell {
  uint first;
  uint count;
};

// The lighting field's bake (sky_bake.slang): the sky as the scene's origin sees it, without its sun
struct SkyBakePush {
  float3 sunDirection;      // toward the sky's light, the environment's frame
  float  observerAltitude;  // km above the surface: the bake's fixed observer
  float3 secondDirection;   // the other body's sky, added to the light's by its scale, 0 none
  float  secondScale;
  float3 moonDirection;  // toward the moon, for its disk's colour through the air
  float  nightScale;     // the night's glow against the sky's light, 0 none
  FV_SKY_ADDRESS(SkySunDisk) sunDisk;   // where it publishes the disk
  FV_SKY_ADDRESS(float) pyramid;        // the grid's importance and its sums (SKY_PYRAMID_FLOATS)
  FV_SKY_ADDRESS(float2) meter;         // the meter's sums a cell, clear and clouded, then SKY_METER_EXTRA more
  FV_SKY_ADDRESS(float2) cloudAir;      // the clouds' bake's shares of the air's light, 0 without clouds
  int   clouds;        // 1 when the cloud image holds clouds to compose over the sky
  int   cloudPreview;  // which of the cloud images holds them: 1 the preview, 0 the full image
  float cloudTop;      // the top of their highest layer, km above the surface
  int   _pad0;
};

// What the path tracer reads of the physical sky each frame (PathFrame::sky), all but the disk and the
// field's sums the renderer's (scene::SkyLight)
struct SkyFrame {
  FV_SKY_ADDRESS(SkySunDisk) sunDisk;  // the bake's
  FV_SKY_ADDRESS(float) pyramid;       // the lighting field's importance (SkyBakePush::pyramid)
  FV_SKY_ADDRESS(NightStar) stars;     // the night's, grouped by cell
  FV_SKY_ADDRESS(NightStarCell) starCells;
  float4 toLight;     // xyz: toward the sky's light, the world's frame; w: 1 when it is the moon
  float4 toMoon;      // xyz: toward the moon; w: its face's light per unit of its shading (0: none drawn)
  float4 toSecond;    // xyz: the other body's sky; w: its scale, 0 none
  float4 celestialX;  // xyz: where right ascension 0 on the celestial equator points; w: the night's scale
  float4 celestialY;  // xyz: right ascension 90; w: the moon's dark side's light per unit of its albedo
  float4 celestialZ;  // xyz: the celestial north pole; w: the sun's light against the atmosphere's
  float2 cloudShadowShift;   // km the clouds have drifted since their shadow image was baked
  float  observerAltitude;   // km: the bake's observer, where the camera's sky is seen from
  float  pixelAngle;         // radians a pixel spans: a star's spot is as wide
};

NAMESPACE_SHADERIO_END()

#endif  // FV_SKY_IO_H
