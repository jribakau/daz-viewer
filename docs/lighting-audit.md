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

- **The cornea's caustic crescent** — L. *Done 2026-11-14 for lamps and the sun* (improvements.md's
  Done row *The cornea's caustic*; the environment's light still goes straight). The refraction itself is done (improvements.md): a ray
  entering the tear film bends into the chamber, and the mesh was measured for it (G9's shell has
  an 8.3 mm radius, its apex 2.6 mm off a near-flat iris of 6.2 mm radius; the rim stays put within
  0.04 mm and the pupil's edge magnifies 1.09×, so no doubled magnification).
  - **Left:** light leaves the eye straight (`rayIntoEyeChamber`), so nothing focuses on the far side
    of the iris. A refracted light path needs one-vertex manifold NEE (Hanika 2015) for punctual keys.
  - **Depends on:** approximate caustics stays off.

### Hair

- **One colour convention for the fibre's absorption** — S. *Done 2026-11-09, the user's choice:* a
  hair colour is the colour a dense lock shows, Chiang's fit unscaled, through one helper
  (`figure/materials/hair_color.hpp`: `hairColorFit`, `hairLockColor`, `hairAbsorption`) for the
  DSON dyes and swatches and `recolorFibre`; the shader's own (`hairColorToAbsorption`,
  `hairLockColor`) is held to it by `HairBsdf.TheLibrarysHairColourIsTheShaders`. The 0.45 scale
  is gone: a swatch is darker (melanin 0.5: 0.26, 0.16, 0.06 → 0.050, 0.017, 0.002 linear), and a
  tint gives the absorption a DAZ dye of that colour does, 4.9× less than before. Recolouring a
  single-colour hair to its own swatch stays the identity.
- **The strand direction flips with the side a ray hits** — S. *Done 2026-11-08* (renderer ca6cdfa):
  the strand is the mesh's own bitangent on both faces (`HitState::frameSign`), root to tip by
  `hairRootV` for strand hair; a card's root is still unknown, so its tilt may run the wrong way,
  but the same way on both faces.
  - **Now:** `getHitState` negates the bitangent on back faces, and `makeHairHit` uses it as the
    strand.
  - **What you see:** the cuticle tilt is mirrored per side, which smears the highlight by about
    ±4°.
  - **Check:** both sides of a ribbon give identical f.

### Skin

- **Diffuse entry counts light behind the skin twice** — S. Dormant: `ePtDiffuseEntry` is off.
  - **Now:** with it on, `bothSides` sends a shadow ray straight through the skin, while its BSDF
    partner enters the walk.
  - **Change:** `bothSides = (dt > 0 && !entersWalk) || hairOn`.
  - Fix this before re-testing diffuse entry: this glow may have coloured the A/B that rejected it.
- **The thin preview has no translucency** — M. *Done 2026-11-09* (the renderer's developer.md,
  *the thin preview's slab*; improvements.md's Done row).
  - **What you see:** back-lit ears and fingers look dull while moving and bloom red at the
    hand-off.
  - **Step 0:** the still's walk does glow on a back-lit ear (faceTest, hair off, the Sun low
    behind it): deep orange through the rim, the scapha and the concha.
  - **Done as planned, but one change:** the probe goes in within 45° of the smooth normal and its
    hit's depth along that normal is the thickness. Straight along −Ng, the glow was faceted,
    hard-edged and missed the concha. The probe finds the same material's far side; Kubelka-Munk
    gives R(t/d) and T(t/d); T exits as a Lambert at the far hit. The glow's red went from 0.51 of
    the walk's to 0.79.

## Correctness, narrower

- **Bounce limit shared by glass, hair and diffuse bounces** — S. *Done 2026-11-09* (renderer
  1cf73d4; improvements.md's Done row).
  - **Problem:** 8 surface events end an eye after about 8 interfaces. A closed room of albedo 0.9
    keeps 6.1 of 10 Le.
  - **Done:**
    - `ptMaxDepth` was already the still's own, and `ptMaxDepthDlss` caps DLSS frames. Both now
      take up to 64. The app's defaults are 32 and 8, so a closed room of albedo 0.9 keeps 9.7 of
      10 Le.
    - Hair has its own budget since the fibre change (`ptHairBounces`, `ptHairBouncesDlss`).
    - The clear-glass PSR's `glassCount >= maxDepth` already reads the frame's own limit.
  - **Measured:** no cost and almost no light. Inside Executive Office and Conference's conference
    room (studio light, the Sun low through the windows), a 4-sample still frame took 243-245 ms at
    every limit from 8 to 64. At 8 the room kept all but 0.23% of its light. Real rooms are much
    darker than albedo 0.9 on average, so the gain is for white boxes.
- **Multiple scattering in the dielectric lobes** — S, low. Only the metal lobe gets Turquin's
  compensation (improvements.md); a dielectric's F0 of 0.04 would gain at most 3% of its 4%, and
  its layering would have to take it from the base. The transmission lobe keeps the uncorrelated
  Smith (its height-correlated form is a Beta function).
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
- **One `isInside` flag** — L. Low impact. *Done 2026-11-10* (renderer 07f100a; improvements.md's Done row
  "A medium inside another meets that medium, not air"): the back of an absorbing solid met from outside is
  its way out.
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
- **No rect or disk area lights** — L. Tracked as "Area lights" / "Rect lights". The sized-light
  hit they would extend is done (`sizedLightHits`).

## Noise

- **The full environment table's pdf is the filtered alpha** — S, low. The last vertex, a volume
  scatter and the shadow catcher sample the full table (alias method) and divide by the bilinear
  alpha, not the cell's pdf. The compensated table, which every other vertex uses, is exact and
  stratified on Sobol frames (improvements.md).
- **One light sample at the first vertex** — M. *Measured and rejected 2026-11-09*
  (improvements.md's "Checked and rejected").
  - **Now:** an occluded key starves the fill lights and the map's bright regions.
  - **Try first:** a larger defensive share at depth 0. *Built and taken out:* on 10TEST (Sun and
    physical sky) the noise rose at 0.3 and 0.5, the darkest half by 2% and 5%; the office was
    unchanged. A still's pick is already stratified over the pixel's samples by its Sobol number.
  - **Then:** split one punctual and one environment sample at depth 0 when two classes each hold
    ≥ 5%. *Not built:* it acts on the first vertex's direct light alone, by a rough estimate a fifth
    of 10TEST's noise, for a second shadow ray (an estimated 6-8% of a still's frame).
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
