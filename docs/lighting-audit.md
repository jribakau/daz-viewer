# Path tracer lighting audit (2026-10-26)

A read-only review of the RTX path tracer (`shaders/gltf_pathtrace.slang` and its helpers in the
renderer and nvshaders) for physically correct lighting. The target is physical accuracy, not Iray
parity. Each finding was checked twice, against the code and against the physics. Items done and
dropped in [unreal-ideas.md](unreal-ideas.md) were left out. Taken-up items move to
[improvements.md](improvements.md); the first batch (the floor and alpha in shadow rays, emitter
shadow distance, the sphere cone, the thin preview's leak, occlusion, unlit, Russian roulette) is
there.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day. Code is referenced by symbol. No
estimate here was timed or rendered.

---

## Look-changing: do together, then look once

These change the eyes, hair and catchlights the user judges by eye. Land each group in one change
and ask for one look.

### Eyes

- **The wet films are not one tear interface** — S, exporter plus one shader helper.
  - **Now:** `lobes.cpp specularLobes` writes glossy weight × reflectivity × 2 as `specularFactor`.
    On G9 EyeMoisture that is 0.40: F0 about 1% and 40% of Fresnel at grazing. G8.1 stacks
    EyeMoisture and Cornea (0.59 each) plus a clearcoat at a fixed IOR 1.5, and copies the
    iris-depth normal map onto both. `getShadowTransmission` ignores `specularFactor` and the
    clearcoat.
  - **Physics:** an eye in air has one smooth tear film, F0 2–2.5% and full Fresnel at grazing.
  - **What you see:**
    - G9 catchlights are about 2.5× too dim.
    - G8 shows a milky veil, and the normal map ripples its catchlight.
  - **Change:**
    - In `lower.cpp`, a refractive `Kind::eCornea` gets specular 1, the authored IOR if it is in
      [1.30, 1.40] (else 1.376), no clearcoat, no normal map, and roughness ≤ 0.02.
    - Exactly one reflecting shell per eye. On G8 the outer moisture reflects and the cornea is
      index-matched.
    - Irises and sclera get specular 0 when a shell covers them (`eyeSurfaces`).
    - Shadow transmission: 1 − (1 − cc·E_coat)(1 − spec·E_spec(ior)), through a helper shared with
      `computeLobeWeights`.
  - **Check:**
    - `test_materials`: one reflecting shell per eye.
    - `test_bsdf_lobes`: reflection albedo 0.025 ± 0.002 head-on and exact Fresnel at 80°.
- **Straight-through shadow rays and the BSDF ray both count light behind glass** — M.
  - **Now:** `getShadowTransmission` passes shadow rays through transmissive surfaces
    (`ePtShadowTransmission`, always on). The glass vertex then overwrites `pt.lightPick`, so an
    escaped ray's MIS weight is computed against a pick whose light sample never ran.
  - **What you see:** the MIS weights do not sum to 1. Light under glass glows, by 1 + w_NEE behind
    smooth vertices; after a rough vertex it is under-counted instead.
  - **Change:**
    - Treat a near-specular crossing (alpha below about 0.01–0.05 before regularisation) as null
      for MIS: keep `lastSamplePdf` and `lightPick` across it.
    - Carry the summed hit distance for the emitter weight.
    - A rough crossing keeps DIRAC at every depth and stops passing shadow rays.
    - Replace `lerp(0.65, 1, 1 − r²)` with the shared reflectance helper above.
  - **Check:** a CPU MIS-sum test for one crossing.
- **Path regularisation runs in stills too** — S.
  - **Now:** with approximate caustics off, `pathTraceOneBounce` raises every later lobe to
    `pt.maxRoughness`. After a skin exit, glass and the cornea are fully rough.
  - **Change:** add `ptRegularize`: 0 off, 1 on DLSS frames only (the default), 2 always. Never
    raise a lobe that refracts without scattering.
  - **Impact:** contested (low to medium). It feeds the glass item above.
- **Corneas never refract the iris** — L, measure first.
  - **Now:** `lower.cpp` gives refractive shells thickness 0, so `btdf_ggx_smith_sample` passes
    straight through, and `ior1` is hard-coded to 1.
  - **Physics:** a real iris looks about 1.13× larger, sits forward, and shows a limbal ring and a
    caustic crescent.
  - **Step 0:** measure the G8.1/G9 iris against the cornea apex. A mesh modelled at the apparent
    size would double the magnification.
  - **Then:** one refracting shell, with the eye's interior exempt from the front-face medium rule
    and shaded with ior1 = the medium's IOR. Add one-vertex manifold NEE (Hanika 2015) for
    punctual keys later.
  - **Depends on:** the three items above. Approximate caustics stays off.

### Hair

- **A fixed 35% Lambert lobe on every fibre** — S for step 1.
  - **Now:** `hair_bsdf.h.slang hairCombined` returns (1 − `HAIR_MS`)·fibre + a two-sided Lambert,
    with `HAIR_MS` = 0.35. R, TT and TRT are all scaled by 0.65.
  - **Physics:** Chiang's fit already gives the lock's multiply scattered colour, so the Lambert
    counts that light twice, in the wrong colour and direction.
  - **What you see:** a 35% weak highlight, ashy brown hair, and grey near-black cards.
  - **Step 1:** make the share a per-material value aiming at 0, and drop the 0.65 scale. In the
    same change, give hair-fibre events their own bounce budget (about 32, with roulette ending
    the path), or blond hair loses the energy the lobe now fakes.
  - **Step 2:** one colour convention for the fibre's σ, through one helper used by four sites:
    `recolorFibre`, `dyeHair`, the `omniHairShade` albedo and `hairColorToAbsorption`. The 0.45
    exponent in `recolorFibre` and the swatch read-back makes a recoloured fibre about X^2.22.
  - **Contested:** whether ribbons go to 0 at once (sparse ribbons may darken).
  - **Check:**
    - White furnace at σ = 0 within 1%.
    - A slab of parallel fibres giving Chiang's c within 10%.
    - Recolour and dye give equal σ.
- **The strand direction flips with the side a ray hits** — S.
  - **Now:** `getHitState` negates the bitangent on back faces, and `makeHairHit` uses it as the
    strand.
  - **What you see:** the cuticle tilt is mirrored per side, which smears the highlight by about
    ±4°.
  - **Check:** both sides of a ribbon give identical f.

### Lights

- **Sized lights cannot be hit by BSDF rays** — M.
  - **Now:** `sampleLights` gives every punctual light DIRAC except the sky's own sun; prop
    spheres (5 cm) and the HDRI-mode Sun included. Nothing intersects a `GltfLight`.
  - **What you see:** a smooth cornea, wet lips or chrome never reflects the key. NEE's cone
    samples almost never land in an alpha ≈ 2e-6 lobe.
  - **Change:**
    - Return pdf selection/Ω for sized lights.
    - Per bounce, behind a host `anySizedLight` flag, run an analytic ray-sphere test, plus a cone
      test for sized directional lights on escaped rays.
    - Weigh each hit with the power heuristic against the previous vertex's stored pick, culled as
      that vertex culled.
    - Nothing after a volume scatter; skip inside walks. Visibility to the camera is behind a flag.
    - The exact cone this needs is done.
  - **Check:**
    - gtest: NEE plus BSDF weights sum to 1 across the cone for alpha 0.001–0.3.
    - By eye: the key in both corneas.

### Skin

- **The diffuse exit has no light-side Fresnel** — S, behind a flag.
  - **Now:** the exit is a pure Lambert. The camera side pays (1 − F), so the BSSRDF is
    non-reciprocal.
  - **What you see:** grazing light is over-counted by about F(θ), +17% at 75°, so terminators
    roll off softly.
  - **Change:** multiply the exit's light by Ft(θ)/c, with c the cosine-weighted mean of Ft.
    Head-on directional light gets about 5% brighter; uniform light is unchanged.
- **Diffuse entry counts light behind the skin twice** — S. Dormant: `ePtDiffuseEntry` is off.
  - **Now:** with it on, `bothSides` sends a shadow ray straight through the skin, while its BSDF
    partner enters the walk.
  - **Change:** `bothSides = (dt > 0 && !entersWalk) || hairOn`.
  - Fix this before re-testing diffuse entry: this glow may have coloured the A/B that rejected it.
- **The thin preview has no translucency** — M. Tracked in improvements.md ("walk and thin preview
  look alike").
  - **What you see:** back-lit ears and fingers look dull while moving and bloom red at the
    hand-off.
  - **Step 0:** confirm the still's walk glows on a back-lit ear. Ask first: it takes a few minutes.
  - **Then:** measure the thickness with a probe along −Ng (`INSTANCE_MASK_WALK`). The
    continuation's hit distance is cosine-distributed, so it is not the thickness. Apply a
    Kubelka-Munk slab R(t/d), T(t/d), and let T exit as a Lambert at the far hit.

## Correctness, narrower

- **Bounce limit shared by glass, hair and diffuse bounces** — S.
  - **Problem:** 8 surface events end an eye after about 8 interfaces. A closed room of albedo 0.9
    keeps 6.1 of 10 Le.
  - **Change:**
    - `ptMaxDepthStill` (24–32) with the range raised to 64; DLSS frames keep 8.
    - Give hair its own budget.
    - The clear-glass PSR's `glassCount >= maxDepth` must use the frame's own depth.
  - Still cost rises in bright interiors; measuring needs the harness.
- **GGX multiple scattering and correlated Smith** — S–M.
  - **Now:** all lobes are single-scattering, so rough metals lose 5–15% at alpha 0.16–0.5.
    `ggx_smith_shadow_mask` uses G1·G1, while the raster is height-correlated.
  - **Change, in order:**
    1. Height-correlated G2 (the VNDF pdf keeps G1).
    2. Turquin's compensation as a separate multiplier 1 + F0(1/E − 1). Validate E against the RT
       lobe up to alpha 1 first, and give the DLSS specular guide the same factor.
  - **Check:** white metal albedo ≥ 0.97 for alpha 0.1–1.
- **The diffuse exit on thin or dilute media** — S–M. glTF scatter assets only.
  - **Now:** `diffuseExit` has no density or event test, and a non-figure exit albedo can reach 20×.
  - **Change:**
    - Require `scatterBounces > 0`.
    - Add a per-material *dense* bit. Figure skins always get it; Iray-volume skin has no
      `scatterDistance`, so do not gate on that. Other media use the refractive exit plus
      `volumeScatterNEE`.
    - Clamp the albedo for media that are not FV.
- **Shadow catcher estimator** — S stop-gap. Not the app default.
  - **Now:** below-horizon, pdf-0 and black samples count as visible, with no cosine weight.
  - **Change:** leave them out of the numerator and the denominator. Later, accumulate Σ(V·c) and
    Σc.
- **One `isInside` flag** — L. Low impact.
  - **Now:** an absorbing box re-enters "inside" at its back face. Start with: an absorbing back
    face met while outside applies no extinction.

## Sources of light

- **The HDRI's sun is not a light, and there are two suns** — M core, L in full.
  - **Now:** `environmentSun()` gives a direction only. The host Sun is a separate DIRAC light, so
    under a sunny HDRI the shadows come from it and the catchlights from the map.
  - **Change:**
    - Measure the disc's excess over a 3–5° annulus, and inpaint it before the alias table and the
      background are built.
    - Publish it as a sun record with cone NEE, BSDF hits and `computeSkySunHitMisWeight`.
    - The panel's Sun scales it.
    - A clip warning, and an opt-in restore of a clipped sun.
    - Only discs under 1.5°, so softboxes are not taken for suns.
- **Textured emitters are not light-sampled** — S–M.
  - **Now:** `getConstantEmissiveRadiance` returns 0 for them, so `uploadEmissiveTriangles` leaves
    them out and only BSDF rays find them (white pixels around small screens and signs).
  - **Change:** weight them by area × average texel luminance. NEE reads the texel; the hit pdf
    uses the stored constant.
- **No rect or disk area lights** — L. Tracked as "Area lights" / "Rect lights". Build the
  sized-light hit first.

## Noise

- **The environment alias table breaks Sobol stratification** — M.
  - **Now:** samples jump through aliases in table order (`environmentSampleCoords`).
  - **What you see:** softbox shadows converge as white noise in a still's first frames.
  - **Change:** marginal and conditional CDFs, inverted on Sobol frames. This also closes "the full
    table's pdf is the filtered alpha".
- **One light sample at the first vertex** — M.
  - **Now:** an occluded key starves the fill lights and the map's bright regions.
  - **Try first:** a larger defensive share at depth 0.
  - **Then:** split one punctual and one environment sample at depth 0 when two classes each hold
    ≥ 5%.
- **Emissive triangles: one global table, area sampling** — M. Low until emissive softboxes are a
  workflow.

## Low value or measure first

- **Sheen weight** — x/(x + 0.5) whatever the colour. Make it max(sheenColor)·E_sheen. KHR assets
  only.
- **Kelemen layering** — terminators on clearcoats come out slightly bright. Production renderers
  accept it.
- **Dispersion** — the entry face never disperses (`computeDispersedIOR(1.0, …)`), so gem fire is
  half its width.
- **Aerial perspective** — its multiple-scatter source is about 2× low. Km-scale scenes only.
- **EON diffuse** — first count the DAZ cloth materials with Diffuse Roughness > 0.
- **Physical sky at 3 wavelengths** — measure ΔE against 40 wavelengths first.
- **The sun disc at the horizon** — publish it with top-of-atmosphere transmittance, and apply the
  horizon test to its NEE sample.
- **Skin's isotropic g = 0** — deliberate. Expose g only if an offline MCML comparison shows more
  than a few percent.

## Dropped

- **The default skin has no preview softening** — wrong: the default is measured skin, which has it.
- **Scaling aerial perspective by `skySunScale`** — would step between the terrain and the sky.
- **Raising `VOLUME_HARD_CAP`** — the skin furnace bounds the walk's loss at 1–2%.
- **Limb darkening** — the disc clips to white.
- **"Irises 2× bright"** — not established.

## Not examined

- Tone mapping, exposure and camera response.
- OptiX/OIDN guides.
- Iridescence, anisotropy and volume textures.
- IES accuracy.
- The floor plane's own BRDF.
- Fibre transmittance on shadow rays.
- Spectral skin absorption.
- Texture LOD on secondary hits.
- The cost of any proposal.
