/*
 * Copyright (c) 2026, NVIDIA CORPORATION.  All rights reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-FileCopyrightText: Copyright (c) 2026, NVIDIA CORPORATION.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AERIAL_PERSPECTIVE_H
#define AERIAL_PERSPECTIVE_H 1

// Aerial perspective: the air between the camera and a surface.
//
// The environment answers what a ray sees when it *escapes* the scene. This answers what it sees
// when it stops at something -- the same atmosphere, integrated over a segment instead of a whole
// ray. It is why distant hills go pale and blue while near ones do not, and it is the one thing a
// baked lat-long can never supply, because it depends on how far away the surface is.
//
// The caller declares the LUT bindings at its own set index and passes them in, as the Bruneton
// port does everywhere else.
//
// Physical sky only. The other environments do not model air: a gradient is a painting, a loaded
// HDR already has whatever haze the photographer stood in, and inventing an atmosphere for either
// would be this renderer overruling the author.

#include "sky_io.h.slang"  // WORLD_AIR_MAX
#include "nvshaders/functions.h.slang"  // luminance, quatRotateInverse
#include "sky_bruneton_functions.h.slang"
#include "sky_bruneton_io.h.slang"
#include "sky_bruneton_radiance.h.slang"  // skyEyeRadius

// In-scattered light and transmittance along the segment, by marching it.
//
// **Why a march and not a table lookup.** GetSkyRadianceToPoint answers the same question in two
// texture fetches, by subtracting everything scattered beyond the surface from everything scattered
// beyond the eye. That is elegant and it is what upstream ships, and it fails here in a way that is
// impossible to unsee: the table is stored in two halves, rays that meet the planet and rays that
// escape, and which half to read is decided by where the *extended* ray goes. A view ray tipping
// past the horizon switches halves while the five kilometres of air being shaded does not change,
// and the halves do not agree. Measured on a 10 km mountain, the escaping half spikes in the few
// rows just above the horizon -- where its mu parameterisation is most compressed -- and draws a
// hard line across the rock. Forcing the other half removes the line and is wrong by 20/255 higher
// up, where the ray really does escape.
//
// Marching has no halves, no branch and no subtraction of two large nearly-equal numbers. It is what
// Unreal and Hillaire do for aerial perspective, for the same reason.
//
// Multiple scattering is the one approximation: Bruneton's tables integrate it along whole rays and
// cannot hand back the local source term a march needs, so it comes from the irradiance table as an
// isotropic term (aerialSkyLight): the sky above and the ground's light below. In clear air the
// sun's single scattering is most of the light; in a mist the sun is spent within the first
// kilometre and this is nearly all of it, and a haze's air is raised to the tables' own light along the
// ray where it falls short of it (hazeGlow, below).
//
// **The sun's share, and one point on it.** Every point of the march is treated as sunlit, with only
// the planet's shadow in it: the atmosphere knows nothing of the scene. So the sun's single
// scattering is also returned on its own, together with one point on the segment picked in
// proportion to it -- `sunEstimate` is the one-sample estimate of `sunInScatter` taken at that point
// (step chosen with probability luminance / total, `u.y` placing it within the step). A caller that
// traces scene visibility from that point to the sun (the path tracer) replaces `sunInScatter` by
// `visibility * sunEstimate`, which is unbiased and converges as samples accumulate. The
// multiple-scattering term is light from the whole sky, not from the sun, and is left as it is.
// The light at radius `r` coming to the air from every direction but the sun's own, per unit of its
// scattering, for an isotropic phase: (1 / 4 pi) times its integral over the sphere. The sky above
// is taken as even, of the radiance E / pi that gives the irradiance table's E on a level surface,
// and so is the ground below, of what it reflects of the sky's light and the sun's (the
// atmosphere's ground albedo, a backdrop's land's colour under one): each half the sphere,
// (E + albedo (E + E_sun)) / 2 pi. E / 4 pi had been taken, half the sky and none of the ground: a
// clear day's air is the sun's and didn't show it (the meadow's tree line within 0.001 of 255), and
// in 5 km of visibility the tree line 260 m off came out at 0.05 of the screen, now 0.08 (2026-11-12).
// Even, it has no glow toward the sun, which a hazy sky's light near it is: hazeGlow supplies that.
float3 aerialSkyLight(SkyAtmosphereParameters atmosphere, Sampler2D<float3> irradianceTexture, float r, float muSun, float3 sunTransmittance)
{
  const float3 sky         = GetIrradiance(atmosphere, irradianceTexture, r, muSun);
  const float3 sunOnGround = atmosphere.solarIrradiance * sunTransmittance * max(muSun, 0.0F);
  return (sky + atmosphere.groundAlbedo * (sky + sunOnGround)) * (1.0F / (2.0F * M_PI));
}

// **The haze's glow.** In a haze the sky's light is mostly light scattered many times, and it keeps a
// glow toward the sun that aerialSkyLight, even, has none of: a misted wood stayed dark under a sky
// ten times as bright beside it. The sky's own tables have it, along whole rays: what they scatter
// toward the eye along a direction, per unit of the air's opacity along it, is the light the air
// sends that way on average, and a segment of that air, of opacity 1 - T, sends that share of it.
// Where the air before a surface sends less than that, it is raised to it (hazeGlow): in a thick
// haze, a distant wood fades into the sky above it, as a misted one does.
//
// It holds for air the same along the ray, which a mist near the ground is and a clear day's air,
// its light mostly the sun's single scattering that the march has exactly, is not: it is weighed in
// by the visibility (hazeGlowWeight), none at kHazeGlowFromKm and over, all of it at kHazeGlowFullKm
// and under; a clear day is marched as before, and costs nothing more.
//
// Only the half of the tables for rays that escape is read: a ray under the horizon takes the light of
// one kHazeGlowHorizonMu over it, at its own angle to the sun. The other half, for rays that meet the
// planet, is of rays a few metres long from an eye by the ground, read between rows of its height
// that are of longer ones: their light over the short ray's opacity drew a band four times the sky's
// under the horizon (2 km of visibility), where GetSkyRadianceToPoint drew its line
// (sky_bruneton_functions.h.slang). A misted land fades into its horizon's light. Light coming toward
// an eye that looks down comes up from under it, the ground's, far dimmer than the horizon's glow
// and what aerialSkyLight already takes: the horizon's light is tapered out by kHazeGlowDownMu under
// the horizon (about 30 degrees), and the ground at the feet keeps the march's own. Taken whole, the
// few metres of air before the grass by the camera, counted over by a backdrop, put a horizon's glow
// on it: the ground 4.5 times as bright as on a clear day under a 60-degree sun (2 km).
//
// The tables are read from where the sky the camera sees is seen from (`skyRadius`; skyEyeRadius),
// which over a backdrop is not where the march's eye stands: that counts the land's air several
// times over, its height with it. Read from the march's, a far hill seen from 150 m up stood 40%
// darker than the sky over it (5 km of visibility), where the air before it is as thick as the
// sky's.
//
// (The numbers above were measured on the tables before their steps were integrated exactly, when a
// mist's sky came out several times too bright: sky_bruneton_functions.h.slang,
// IntegrateExponentialStep. What they ruled out still stands.)
static const float kHazeGlowFromKm     = 30.0F;
static const float kHazeGlowFullKm     = 8.0F;
static const float kHazeGlowHorizonMu  = 0.03F;
static const float kHazeGlowDownMu     = 0.5F;
static const float kKoschmiederContrast = 3.912F;  // -ln 0.02: what a visibility's 2% of contrast is in optical depth

// The share of hazeGlow to take for an atmosphere: by its visibility by the ground, as
// sky_visibility::aerosolScale sets it (Rayleigh and aerosol extinction in the green).
float hazeGlowWeight(SkyAtmosphereParameters atmosphere)
{
  const float extinction = atmosphere.rayleighScattering.y * GetProfileDensity(atmosphere.rayleighDensity, 0.0F)
                           + atmosphere.mieExtinction.y * GetProfileDensity(atmosphere.mieDensity, 0.0F);
  const float visibility = kKoschmiederContrast / max(extinction, 1e-6F);
  return saturate((kHazeGlowFromKm - visibility) / (kHazeGlowFromKm - kHazeGlowFullKm));
}

// What a haze's air of `opacity` (1 - its transmittance) sends toward `observer` along `dir`, by
// the tables (see above): the light it would raise the march's to.
float3 hazeGlow(SkyAtmosphereParameters atmosphere,
                Sampler2D<float3>       transmittanceTexture,
                Sampler3D<float4>       scatteringTexture,
                Sampler3D<float4>       singleMieScatteringTexture,
                float3                  observer,
                float3                  dir,
                float3                  sunDirection,
                float3                  opacity)
{
  const float r    = max(length(observer), atmosphere.bottomRadius + 1e-4F);
  const float mu   = dot(observer, dir) / r;
  const float mu_s = dot(observer, sunDirection) / r;
  const float nu   = dot(dir, sunDirection);

  const float sinHorizon = atmosphere.bottomRadius / r;
  const float horizon    = -sqrt(max(1.0F - sinHorizon * sinHorizon, 0.0F));
  const float above      = max(mu, horizon + kHazeGlowHorizonMu);
  const float taper      = saturate(1.0F + (mu - horizon) / kHazeGlowDownMu);
  if(taper <= 0.0F)
    return float3(0.0F);

  // what the tables scatter toward the eye along it, over the opacity along it to the top of the air
  float3       mie;
  const float3 rayleigh = GetCombinedScattering(atmosphere, scatteringTexture, singleMieScatteringTexture, r, above, mu_s, nu, false, mie);
  const float3 light    = rayleigh * RayleighPhaseFunction(nu) + mie * MiePhaseFunction(atmosphere.miePhaseFunctionG, nu);
  const float3 through  = GetTransmittanceToTopAtmosphereBoundary(atmosphere, transmittanceTexture, r, above);
  return light / max(float3(1.0F) - through, float3(1e-4F)) * opacity * taper;
}

struct AerialMarch
{
  float3 inScatter;      // everything the air adds, sun included
  float3 transmittance;  // what is left of the surface behind it
  float3 sunInScatter;   // the sun's single-scattering part of inScatter
  float3 sunEstimate;    // one-sample estimate of sunInScatter at `sunPoint`; zero when the sun adds nothing
  float  sunPoint;       // where that sample stands, 0 at the eye to 1 at the surface
  float3 glow;           // what hazeGlow raised inScatter by, a part of it besides the sun's
};

// Lights of the air beside the sun, each as a sun of its light would light it: toward each, and its
// light against the sun's (a planet's bodies that light its air, SceneFrameInfo::worldAirToward). Their
// light in the air is not shadowed by the scene (the sun's is, by its one-sample estimate).
struct AerialLights
{
  float3 toward[WORLD_AIR_MAX];
  float3 light[WORLD_AIR_MAX];
  int    count;
};

AerialLights noAerialLights()
{
  AerialLights lights = {};
  lights.count        = 0;
  return lights;
}

AerialMarch marchAerialPerspective(SkyAtmosphereParameters atmosphere,
                                   Sampler2D<float3>       transmittanceTexture,
                                   Sampler3D<float4>       scatteringTexture,
                                   Sampler3D<float4>       singleMieScatteringTexture,
                                   Sampler2D<float3>       irradianceTexture,
                                   float3                  observer,
                                   float                   skyRadius,
                                   float3                  displacement,
                                   float3                  sunDirection,
                                   float2                  u,
                                   float                   maxStepKm = 0.25F,
                                   int                     maxSteps  = 16,
                                   bool                    glowed    = true,
                                   AerialLights            more      = noAerialLights())
{
  // One step per quarter kilometre, between one and sixteen (`maxStepKm`, `maxSteps` for the
  // atmosphere's own planet): up to 4 km a step is at most 250 m, beyond that the sixteen steps
  // lengthen with the segment, as every step did before. The air varies over kilometres (the
  // aerosol's scale height is about 1.2 km), and the per-step integration below is analytic rather
  // than a Riemann sum, so a step only has to be short against that scale. A room is metres deep and
  // gets one step. A small planet's air is shallower and its steps as much shorter
  // (evalAerialPerspective). `glowed`: with hazeGlow, below.
  const float  d      = length(displacement);
  const float3 dir    = displacement / d;
  const float  nu     = dot(dir, sunDirection);
  const int    kSteps = clamp(int(ceil(d / maxStepKm)), 1, maxSteps);

  // Angular terms are constant along a straight segment, so they leave the loop.
  const float rayleighPhase = RayleighPhaseFunction(nu);
  const float miePhase      = MiePhaseFunction(atmosphere.miePhaseFunctionG, nu);
  float       moreRayleighPhase[WORLD_AIR_MAX];
  float       moreMiePhase[WORLD_AIR_MAX];
  for(int a = 0; a < WORLD_AIR_MAX; ++a)
  {
    const float nuA      = dot(dir, more.toward[a]);
    moreRayleighPhase[a] = RayleighPhaseFunction(nuA);
    moreMiePhase[a]      = MiePhaseFunction(atmosphere.miePhaseFunctionG, nuA);
  }
  const float stepLength    = d / float(kSteps);

  float3 inScatter  = float3(0.0F);
  float3 throughput = float3(1.0F);

  // The sun's share, and the streaming pick over it: step i replaces the current choice with
  // probability luminance_i / (running total), one uniform rescaled after each decision.
  float3 sunInScatter = float3(0.0F);
  float  sunTotal     = 0.0F;
  float3 sunPicked    = float3(0.0F);
  float  pickedLum    = 0.0F;
  int    pickedStep   = 0;
  float  pick         = u.x;

  for(int i = 0; i < kSteps; ++i)
  {
    const float3 p        = observer + dir * (float(i) + 0.5F) * stepLength;
    const float  r        = max(length(p), atmosphere.bottomRadius);
    const float  altitude = r - atmosphere.bottomRadius;

    const float rayleighDensity   = GetProfileDensity(atmosphere.rayleighDensity, altitude);
    const float mieDensity        = GetProfileDensity(atmosphere.mieDensity, altitude);
    const float absorptionDensity = GetProfileDensity(atmosphere.absorptionDensity, altitude);

    const float3 rayleighScatter = atmosphere.rayleighScattering * rayleighDensity;
    const float3 mieScatter      = atmosphere.mieScattering * mieDensity;
    // Extinction, not scattering: the aerosol absorbs as well as redirects, and the ozone only
    // absorbs. A segment that used scattering here would never go dark, only bluer.
    const float3 extinction =
        max(rayleighScatter + atmosphere.mieExtinction * mieDensity + atmosphere.absorptionExtinction * absorptionDensity,
            float3(1e-9F));

    // How much sun reaches this point, with the planet's own shadow already in it.
    const float  muSun            = dot(p, sunDirection) / r;
    const float3 sunTransmittance = GetTransmittanceToSun(atmosphere, transmittanceTexture, r, muSun);

    const float3 sunSource =
        atmosphere.solarIrradiance * sunTransmittance * (rayleighScatter * rayleighPhase + mieScatter * miePhase);
    float3 skySource = (rayleighScatter + mieScatter) * aerialSkyLight(atmosphere, irradianceTexture, r, muSun, sunTransmittance);
    // the other lights of the air: their light scattered once toward the eye, and their sky's
    for(int a = 0; a < more.count; ++a)
    {
      const float  muA = dot(p, more.toward[a]) / r;
      const float3 tA  = GetTransmittanceToSun(atmosphere, transmittanceTexture, r, muA);
      skySource += more.light[a]
                   * (atmosphere.solarIrradiance * tA * (rayleighScatter * moreRayleighPhase[a] + mieScatter * moreMiePhase[a])
                      + (rayleighScatter + mieScatter) * aerialSkyLight(atmosphere, irradianceTexture, r, muA, tA));
    }

    // Integrated over the step in closed form, assuming the source is constant across it: the
    // energy-conserving form, which does not lose light as the step count drops.
    const float3 stepTransmittance = exp(-extinction * stepLength);
    const float3 stepFraction      = throughput * (float3(1.0F) - stepTransmittance) / extinction;
    const float3 sunStep           = sunSource * stepFraction;
    inScatter += sunStep + skySource * stepFraction;
    sunInScatter += sunStep;
    throughput *= stepTransmittance;

    const float weight = luminance(sunStep);
    if(weight > 0.0F)
    {
      sunTotal += weight;
      const float keep = weight / sunTotal;
      if(pick < keep)
      {
        sunPicked  = sunStep;
        pickedLum  = weight;
        pickedStep = i;
        pick       = pick / keep;
      }
      else
      {
        pick = (pick - keep) / (1.0F - keep);
      }
    }
  }

  // In a haze, no less than the tables' light along the ray (hazeGlow)
  float3      glow   = float3(0.0F);
  const float weight = hazeGlowWeight(atmosphere);
  if(glowed && weight > 0.0F)
  {
    const float3 table = hazeGlow(atmosphere, transmittanceTexture, scatteringTexture, singleMieScatteringTexture,
                                  normalize(observer) * skyRadius, dir, sunDirection, float3(1.0F) - throughput);
    glow               = weight * max(table - inScatter, float3(0.0F));
    inScatter += glow;
  }

  AerialMarch march;
  march.inScatter     = inScatter;
  march.glow          = glow;
  march.transmittance = throughput;
  march.sunInScatter  = sunInScatter;
  march.sunEstimate   = (pickedLum > 0.0F) ? sunPicked * (sunTotal / pickedLum) : float3(0.0F);
  march.sunPoint      = (float(pickedStep) + u.y) / float(kSteps);
  return march;
}

// (The old renderer's aerial perspective of a surface the camera sees, evalAerialPerspective, is the
// land's: the world lane's, not ported here. What stays is the march the clouds' bake lights the air with.)
AerialMarch noAerialMarch()
{
  AerialMarch none   = {};
  none.inScatter     = float3(0.0F);
  none.transmittance = float3(1.0F);
  none.sunInScatter  = float3(0.0F);
  none.sunEstimate   = float3(0.0F);
  none.sunPoint      = 0.0F;
  none.glow          = float3(0.0F);
  return none;
}

#endif  // AERIAL_PERSPECTIVE_H
