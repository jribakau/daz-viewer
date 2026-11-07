# Ideas from Unreal Engine's renderer

Candidate techniques for the renderer (`native/vk_gltf_renderer`), found by reading Unreal Engine
5.8.4's renderer (the 5.8.4 release, at `F:\Games\Projects\UnrealEngine`) against ours on
2026-10-25. Eight readers each took one area (path tracer core, skin, eyes and other materials,
hair, real-time lighting, post-processing, temporal reconstruction, engine infrastructure). For
each idea, a second reader opened the cited code in both trees and kept it only if Unreal really
does it, we really don't, and it pays for a DAZ figure viewer.

**Nothing here is measured** unless it says so. Each idea says how to check it: a render test in
`tests/render/`, `scripts/pipeline-baseline.py --quick` with `scripts/baseline-gate.py`, or a
side-by-side for your eye. An entry taken up moves to [improvements.md](improvements.md), the
backlog; [pipeline-roadmap.md](pipeline-roadmap.md) is the order work is done in. Code is
referenced by symbol. Unreal paths are relative to `Engine/`, ours to `native/vk_gltf_renderer/`
(`nvshaders/` is `native/nvpro_core2/nvshaders/`) unless they start with `src-tauri/` or `src/lib/`.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

---

## Done from this review (2026-10-25)

The review found four bugs, and checking the fix found a fifth; pick 1 followed. All have render tests. Details
and numbers are in improvements.md's Done table.

- **A walk's diffuse exit divided out the wrong albedo**: that of the surface reached, not the medium
  walked in (the back of a lash card gave the 0.05 floor, a speck twenty times its colour).
- **The walk's scatter budget was per path**, not per walk.
- **Hair lobe probabilities did not sum to 1** (`hairOrders`), biasing coloured hair.
- **Depth of field focused on a sphere**, not a plane.
- **The aperture disc was tilted on any turned camera** (the view matrix read transposed in
  `samplePixel`; upstream's code).
- **Pick 1, the firefly clamp cuts indirect light only**, each contribution on its own by its largest
  channel (`ptFireflyClampMode` 1, the default): a highlight under a tight clamp keeps all of its
  brightness, where the whole-path clamp kept 0.2% of it. Unreal's path roughness classes the light;
  a skin walk under a surface seen directly stays direct.

---

## Ranked picks

Ordered by what they give a DAZ figure for their effort. 1 and 2 are the cheapest wins for the eyes:
an RTX close-up on 2026-10-25 (Refined, Volume skin) shows the corneas with almost no catchlight,
where Iray shows the key light in each. With 1 done, 2 is what is left between a point light and its
catchlight in a one-sample DLSS frame.

### 1. Clamp each indirect contribution on its own — done 2026-10-25

See *Done* above. Approximate caustics, the other half, is in as `ptApproximateCaustics` but off: on a
DAZ figure it turns the irises nearly black. Their light comes through the cornea, a separate
refracting mesh, which is itself a caustic; Unreal fakes its cornea on one shell. Making it safe would
mean never roughening a material that refracts without scattering (cornea, eye moisture, glasses), and
it showed no firefly gain to pay for that on the harness figure.

### 2. Evaluate every lobe for direct light — done 2026-10-25

Both phases are in as `ptFullLobeEval` (0 the old single lobe, 1 punctual lights only, 2 the default:
every light, with the lobe-mixture pdf on both MIS sides; renderer fa2f3fe, nvshaders 59d8b27). It also
fixed four upstream BSDF defects (retroreflection sampling 2x bright, GGX reflection below its
hemisphere, the refraction Jacobian, the clearcoat eval frame) and weighs last-vertex light samples 1.
Tested on the CPU (`tests/test_bsdf_lobes.cpp`) and checked by eye in the app; the analysis below is what it
was built from.


- **Unreal:** `Shaders/Private/MonteCarlo.ush` `AddLobeWithMIS`, with `LobeSelectionCdf`
  (`Material/PathTracingMaterialCommon.ush`): evaluating a material returns the sum of its lobes with
  the mixture pdf. `Material/PathTracingEye.ush` and `PathTracingSubstrate.ush` evaluate every lobe on
  every light sample.
- **Ours:** `bsdfEvaluateCore` (`nvshaders/bsdf_functions.h.slang`) picks one lobe with `findLobe`
  and evaluates it alone. A DAZ cornea (transmission 1, IOR 1.376) picks transmission 97.5% of the
  time, and that lobe gives nothing for a light on the viewer's side: a point light's catchlight
  appears in about 1 light sample in 40, at 40 times its value, which is what the clamp then cuts.
  Skin's specular behaves the same way.
- **Change:**
  - **Phase 0 (S):** in the path tracer's NEE, when the light sample's pdf is `DIRAC`, use the
    weighted sum over all lobes. This is unbiased alone: a delta light never uses the BSDF pdf.
  - **Phase 1 (M):** for environment and emitter MIS, switch `bsdfEvaluate` and `bsdfSample`
    (`pt.lastSamplePdf`) to the mixture pdf together, with the selection weights as the mixture
    weights so the mean is unchanged. Changing one side alone biases the pair. Keep `xi.z` for the
    dispersion wavelength.
  - Keep the old path behind a parameter (`ptFullLobeEval`) for A/B.
- **Effect:** a steady, correctly bright catchlight in every one-sample DLSS frame instead of a rare
  outlier; less variance on eyes, lips and glossy cloth in stills. The converged image does not change.
- **Check:** a render test with a glossy sphere under a point light (the one-sample frame's mean equals
  the converged one, and its variance drops); a face close-up.

### 3. Walk only on sharp paths — done 2026-10-25

In as `ptSimplifyScatter` (default on, renderer 1b31b15): at path roughness 0.15 or more, from outside
any medium, the skin shades as its thin preview. On the harness figure (full body, `--quick`, same exe)
it gained nothing measurable: still and moving trace times within noise, the still 0.67/255 from the
walk against 0.46 between two walk runs. Few rough paths reach skin in a full-body shot; a close-up
where skin faces skin is where it should show.


- **Unreal:** `PathTracingCore.ush`: `bSimplifySSS = PathRoughness >= 0.15` calls `RemoveMaterialSSS`
  (`Material/PathTracingMaterialSampling.ush`), which turns the walk into a plain diffuse lobe after
  any rough bounce. `ProcessSubsurfaceRandomWalk` also has its own bounce budget per walk, which we now
  match.
- **Ours:** the walk runs on every hit of the skin's transmission lobe, however rough the path
  before it.
- **Change:** pass `simplify = ePtScatterAsThin || pathRoughness >= 0.15` (from pick 1, read before
  it is updated) to `evaluateMaterial` and to the `previewThin` test at the transmission toggle.
  - Don't gate on `maxRoughness`: the skin's own alpha is about 0.1–0.25, so skin-to-skin bounces would
    still walk.
  - Skip a density gate: DAZ skin's mean free paths, about 0.7–1.3 mm, would never trip one.
- **Effect:** fewer, cheaper secondary walks in a still; skin-to-skin bounce light from the diffuse
  lobe instead.
- **Check:** the still's path trace with `--quick`; the still's image within the noise.

### 4. Denoiser guides — done 2026-10-25

In (renderer 1c9f319): RR's guides as below, and clear glass seen through by default
(`dlssTransparency` Improved) and on the accumulation's frames. For OptiX and OIDN that reuses the
existing glass replacement (`dlssTraceClearGlass`) rather than Unreal's path-weighted guides: it covers
corneas, eye moisture and glasses, not mirrors or tinted layers, and only in the DLSS shader variant
(the one the app runs whenever DLSS is available).


- **Unreal:** `Shaders/Private/PathTracing/PathTracingCommon.ush` `DenoiserAOVWeight` and
  `DenoiserRoughnessWeight` (0.10 → 0.15), and `AccumulateAlbedoNormal`
  (`Material/PathTracingMaterialSampling.ush`), build the albedo and normal guides as integrals along
  the path, weighted by throughput until the path roughness passes 0.15, so smooth glass and corneas
  pass on the surface seen through them. `ComputeDiffuseAlbedo` and `ComputeF0` split the albedo by
  metalness. NVIDIA's DLSS-RR integration guide asks for the same: sky albedo 0.5, linear roughness,
  `EnvBRDFApprox2(F0, r², NdotV)` for specular albedo.
- **Ours:** `gltf_pathtrace.slang` writes the DLSS guides with the base colour as albedo (metallic
  ignored), a specular albedo from a dielectric F0 only (no metal tint, no `specular` weight, no
  clearcoat, though DAZ skin's top lobe *is* the clearcoat), GGX alpha as roughness, and sky albedo 0.
  For OptiX, the clear-glass guide is gated off by `!ePtDenoiserGuides`, so the cornea and the eye's
  moisture give a white, smooth guide over the iris.
- **Change (DLSS-RR):**
  - Roughness: `sqrt(alpha.x)`. Keep alpha as `EnvBRDFApprox2`'s argument.
  - Specular: `F0 = lerp(F0_dielectric · specular, base, metallic)`, plus a clearcoat term at 0.04.
  - Diffuse: `base · (1 − metallic)`. Don't subtract transmission for skin: lowering skin's
    transmission (up to 0.95) would give RR a near-black albedo.
  - Write 0.5 to `eDlssAlbedo` on a primary miss.
- **Change (OptiX):**
  - Gate on `!ePtUseDlss` at run time inside the DLSS variant, which also traces the accumulation's
    frames.
  - Accumulate throughput-weighted guides with Unreal's weights (roughness from alpha, read before
    it is overwritten). Scatter, volume and hair materials keep their base colour at every hit.
- **Effect:** steadier skin sheen and metal highlights under RR while orbiting, less boil at the sky's
  edge; the iris pattern and limbal ring survive the hand-off's early denoises, as do glasses and
  jewellery. No frame cost.
- **Check:** A/B with the guide overlay. The DLSS shader is embedded in the exe: rebuild, don't reload.

### 5. An exposure change keeps the still — done 2026-10-25

In (renderer 5cadff2) as below, with the `test_fv_lighting` case; the harness check was left out, since a
still that survives an exposure change is plain to see.


- **Unreal:** `Source/Runtime/Renderer/Private/PathTracing.cpp` `IsExposureDifferentEnough`
  (`Max > 16 · Min`) keeps an accumulation's base exposure across smaller changes.
- **Ours:** the host resends both clamps on every exposure change (`fv_lighting.cpp`,
  `rendererParams`); ACES divides exposure by 0.6, so changing the tone curve counts as one too. Both
  clamps reset the accumulation (`renderer_pathtracer.cpp`), so each slider tick costs a new hand-off,
  accumulation and denoises, about 2 s.
- **Change:**
  - An accumulation's frames use `fireflyClampStill` whenever it is above zero, so `ptFireflyClamp`
    can drop its reset and keep being sent; DLSS frames stay exact.
  - Resend `ptFireflyClampStill` only when exposure leaves a 4× band around the value it was set
    for. Inside that band, 64 display units become 16–256, white under every curve.
  - Add a `test_fv_lighting` case, and a harness check that `converged` stays true across an exposure
    change.
- **Effect:** exposure and tone-curve edits on a converged RTX still are instant.

### 6. Hair: Unreal's cheaper fibre evaluation, then the fibre model on DAZ cards — M

**(a) and (c) done 2026-10-25** (renderer b59325b): one offset per hit, the logistic's mass in closed
form, and fibre guides. Unreal's rational fits were not ported (the source was not at hand to check
their coefficients); the offsets were the cost. One offset per hit is the fibre's whole integral: the
four fixed offsets under-counted the reflection near the fibre's edge, so OmniHair highlights are
about 8% brighter. **(b) done 2026-10-26** (renderer 6b60e11): `hairCards` (an `eHair` surface
that is not OmniHair, cut out by an opacity map, and not a cap, scalp or brows) lowers with
`FV_materials_hair` in the RTX skin modes. `absorptionFromColor` takes each hit's σ_a from its base
colour (`hairColorToAbsorption`, clamped to [0.02, 0.98]); `strandRotation` is the measured
anisotropy rotation, the strand across it, UV v without one. β_m gives the highlight the GGX lobe's
width along the strand (`cardLongitudinalRoughness`, renderer 2f309df: the roughness itself made it
about 2.4 times as wide and the hair read soft), β_n is fixed at pbrt's 0.3 (DAZ cards author none),
and the strand lies in the normal-mapped plane, so the map's bumps along it break the band up. The translucency stays baked into the colour, so it lightens
the absorption; the strand's sign is unknown on cards, so the cuticle tilt may shift R and TRT the
wrong way (2°). The real-time view keeps the GGX sheet. Not compared against Iray yet.

The lobe probability bug is fixed. What remained:

- **Unreal:** `Material/PathTracingHair.ush`:
  - a rational fit for `LogI0`, a stable `Mp`, closed-form `TrimmedLogistic` and
    `SampleTrimmedLogistic`;
  - one `h` per hit (0 on cards, through `SetHairPrimitiveUV(0.5)` in `PathTracingMaterialHitShader.usf`);
  - one weight function for the lobe CDF.

  Cards get the same fibre model, with absorption from the textured colour by Chiang's fit
  (`HairShadingCommon.ush` `HairColorToAbsorption`).
- **Ours:** `shaders/hair_bsdf.h.slang` evaluates a fibre 8 times per vertex (`hairMarginal`'s four
  offsets, in evaluate and in sample). DAZ cards, most hair, are GGX, usually isotropic (16 of 19 hair
  files write Glossy Anisotropy 0), with the translucency baked into the colour (`figure/materials`,
  `hairTranslucency`). The DLSS guides are written before `makeHairHit`, so RR gets a GGX description
  of a fibre.
- **Change:**
  - **(a)** One `h` per vertex, shared by NEE, the sample and `lastSamplePdf`: 0 on cards, or the
    alpha-hash cell under `ePtUseDlss` so it adds no shimmer. Port the fits, and precompute the
    variances and tilt in `gltf_material_cache.cpp`.
  - **(b)** Emit `FV_materials_hair` for every card material, with absorption from the base colour by
    `HairColorToAbsorption`.
    - Clamp the colour to [0.02, 0.98], or take it from a blurred mip: painted root shading inverts
      to a huge sigma.
    - The strand direction is the anisotropy rotation ±90°, falling back to UV v.
  - **(c)** Guides that describe the fibre: base colour as albedo, a small achromatic specular for the
    R lobe, roughness from beta_m.
- **Effect:** about 4–8 times less shading work per hair bounce (most for opaque ribbons; on cards the
  any-hit still dominates); then a white primary highlight, a tinted secondary band and back-lit TT on
  most DAZ hair.
- **Check:** a white-furnace hair test; against Iray renders of the same hair.

### 7. Shading-normal clip and bump-terminator softening — done 2026-10-25

In (renderer 6b6dbdb, nvshaders eeb3366) as below, with one change: the clipped normal is not a
`PbrMaterial` field. It depends only on the view, which every lobe call already has, so
`bsdfSpecularFrame` derives it inside the GGX and sheen code (the clearcoat goes through the GGX
code). `PbrMaterial` gains `Ns`, the smooth normal, for the terminator term. The thin-scatter diffuse
and the volume walk's exit lobe are both `brdf_diffuse_*`, so they have the term too.

- **Unreal:** `Shaders/Private/PathTracing/PathTracingCommon.ush` `AdjustShadingNormal` (iq's
  "don't flip") on the specular normal only (`PathTracingSubstrate.ush`); `ShadowTerminatorTerm`
  (`Material/PathTracingMaterialCommon.ush`; Conty et al. 2019, `G = 2 / (1 + sqrt(1 + α² tan² θ_i))`
  with `α² = saturate(0.125 · tan² ∠(N_bump, N_smooth))`) on diffuse and fuzz, against the smooth
  normal.
- **Ours:** `gltf_material_eval.h.slang` builds `pbrMat.N` from the normal map and the detail layer
  with no clip, and `pbrMat.Ng` is never used for it. `get_hit.h.slang` clips only the smooth normal,
  before normal mapping (its offset fixes the smooth-normal terminator, not the bump one).
  `brdf_ggx_smith_sample` absorbs when the direction falls below the shading normal.
- **Change:**
  - Add a clipped specular normal to `PbrMaterial` and use it in the GGX, clearcoat and sheen code.
  - Multiply the terminator term into `brdf_diffuse_eval` and its sampler, and into the thin-scatter
    diffuse.
  - In the raster, add the terminator term only.
- **Effect:** no dark rims or black pixels at normal-mapped silhouettes (cheeks, nose, shoulders),
  which DLSS smears today; softer key-light terminators on pore-mapped skin and woven cloth.

### 8. Aperture blades — done 2026-10-25

Straight blades are in (renderer 785020e): the lens's `blades` (0 round, 3 to 16) and
`bladeRotation` (degrees) reach `camera.set`, camera props, scene files and the push constants. The
View tab and a camera's inspector have Blades (Round, 5–9) and Blade rotation under Aperture. The
sampler (`shaders/aperture.h.slang`) uses the disc's two random numbers, so a round aperture renders as
before. Rounded blades were left out; they would need a roundness control as well.

- **Unreal:** the path tracer has none; the raster DOF's bokeh model does (`DiaphragmDOFUtils.cpp`
  `FBokehModel::Compile`, `Shaders/Private/DiaphragmDOF/DOFBokehLUT.usf`
  `ComputeCocRadiusToBokehEdgeFactor`).
- **Ours:** a round aperture (`samplePixel`). Plane focus is done (above).
- **Change:**
  - Sample straight blades exactly: pick a wedge, then a uniform point in its triangle.
  - For rounded blades, use rejection against Unreal's edge function, capped at 8 tries, never falling
    back to a point outside the shape.
  - Carry `bladeCount` and `bladeRotation` through the push constants (`shaders/shaderio.h`), `Lens`
    (`src/fv_view.hpp`) and `camera.set`.
- **Effect:** polygonal bokeh on HDRI highlights and catchlights.

### 9. Real-time view: shadows for every light, and occlusion of the environment — done 2026-10-26

In (renderer 0aebcd1, 960cfbf; nvshaders 1c85e6e). The raster binds the TLAS as a push descriptor
(set 3) and traces ray queries through the path tracer's opacity (`getOpacity`, now in
`shaders/surface_opacity.h.slang`):

- **Shadows:** `rasterShadowRays` (4) rays per light over its sphere or the sun's disc, for every
  light but the shadow-mapped one. Alpha-tested hits let (1 − opacity) through, so hair and lash
  shadows are soft without noise.
- **Occlusion:** `rasterAoRays` (4) cosine rays per pixel, 0.3 m on the figure and 1 m from the
  floor, applied per lobe through an `evalKhronosIBL` overload: multi-bounce on diffuse and sheen,
  specular occlusion on the glossy lobes.

Deviations: one fixed ray count, moving or still (no settle-frame boost, no bilateral filter or
GTAO), and the shadow light keeps its shadow map. The recorded raster commands re-record when the
TLAS handle or a ray count changes.

**Rays moved out of the fragment shader (2026-10-26).** As first built, each occlusion ray per
fragment cost about 60 ms at 4K (pipeline harness, dressed figure, real-time orbit): 4 rays took
the raster from 7.3 to 290 ms and the stream from 57 to 4 frames/s. The cost was the traversal
from the fragment shader, not the cards' opacity: forcing every hit opaque changed nothing. The same
rays from a lean compute shader cost 5 ms for the frame. Now:

- **Depth prepass** (`fragmentPrepassMain`): the opaque buckets' final depth, cutouts tested there,
  and a G-buffer (world position, octahedral geometric normal). The main pass draws those buckets
  with EQUAL and no depth write, so the early depth test rejects every hidden fragment. A figure's
  ribbon hair is dozens of layers deep, and with the main shader's `discard` the early test had been
  off: hidden layers shaded and traced. Blended and transmitting surfaces (a cornea is in both an
  opaque bucket and the blend one) are left to the blend pass.
- **Occlusion pass** (`raster_occlusion.slang`): per half-resolution texel, 4 occlusion rays
  (0.3 m on surfaces, 1 m from the floor where no surface covers it) and 4 shadow rays for each of
  the first 6 lights the shadow map does not cover; then a 5x5 filter over the texels within 1% of
  the same distance.
- **Main pass:** a bilinear, depth-weighted upsample, falling back to the nearest texel in depth
  (a hair's ribbons are thinner than a texel). Only blended surfaces still trace their own rays,
  where the pass has nothing for them.
- **Rays:** a hit's opacity is less what a transmitting surface lets through, as the shadow map
  takes it. Without that the eye inside its cornea and moisture shell saw only the shell, and went
  black. A ray's walk through alpha-tested cards stops after 8 of them, or once less than 1/64 gets
  through.
- **Hair takes no occlusion:** the rays see its ribbons as solid, where fibres pass most of the
  light on, so the volume went far too dark and blotchy. The surfaces under it still see the hair.

Measured after: raster 10.3 ms a frame (prepass 0.8, occlusion 5.0, opaque 3.4, blend 0.4), the
stream at its 57 frames/s cap, and no validation errors over a load, orbit and drags.

- **Unreal:**
  - GTAO: `Shaders/Private/PostProcessAmbientOcclusion.usf`.
  - AO applied per lobe: `AOMultiBounce` on diffuse (`DeferredShadingCommon.ush`),
    `GetSpecularOcclusion` on specular (`ReflectionEnvironmentShared.ush`).
  - Ray-traced visibility: `RayTracing/RayTracingOcclusionRGS.usf` and
    `RayTracingAmbientOcclusionRGS.usf`.
- **Ours:** `gltf_raster.slang` multiplies the whole IBL by the material's occlusion and nothing else;
  only one directional light casts a shadow (the shadow map), so point and spot lights shadow nothing.
  The TLAS is kept valid and refit in raster mode, and ray query is enabled.
- **Change:**
  - Bind the TLAS in the raster. In `lightShadow`, trace one or more ray-query shadow rays per light
    towards a point on its sphere (`GltfLight.radius`) or the sun's disc, through the path tracer's
    opacity any-hit so hair casts.
  - Add short cosine AO rays: about 0.3 m on the figure, about 1 m from `fragmentGroundMain` for the
    floor.
  - Apply AO per lobe in an `evalKhronosIBL` overload (`nvshaders/pbr_ibl_eval.h.slang`).
  - The raster draws once when the view settles, so that frame can afford 8–16 rays. While moving,
    use 1–2 rays with a bilateral filter, or a half-resolution GTAO pass.
- **Effect:** the largest change to the preview: contact darkening and grounding under an HDRI,
  shadows from added lights with penumbrae that match RTX, hair occluding the scalp.

### 10. Pick lights per shading point, with the environment as one light — done 2026-10-26

In (renderer a661cbe). `sampleLights` (`pathtrace_functions.h.slang`) picks each punctual light and
the environment in proportion to an estimate at the shading point (`shaders/light_pick.h.slang`):

- **Estimates:** the irradiance `singleLightContribution` gives a point or spot light there, a
  directional light's illuminance, and the environment's integral over 4 (the irradiance of a
  uniform sky of that power; `SceneFrameInfo::envPickEstimate`), all in the largest channel, the
  alias table's measure.
- **Horizon culling:** a light wholly below the plane of the normal gets nothing: a directional
  light by its centre (the test `singleLightContribution` already made), a sphere by its top. Not
  for vertices lit from both sides or volume samples.
- **MIS:** the vertex's pick for the environment, the sky's sun and the emitters rides in
  `PathTracerState::lightPick` to the next bounce, and both sides use Unreal's overflow-safe power
  heuristic.
- **Deviations:** 10% of the pick spread evenly over the candidates, for lights the estimate
  underrates (occluded, or seen in a glossy lobe); the emissive triangles keep a fixed share (a half
  beside one other kind, a third beside both); uniform above 64 lights (16 until 2026-10-29).

Measured headless (a sphere on a floor, physical sky with sun, a point fill; the same exe with the
old and the new shaders): 2048-sample means agree within 0.1%, with the shadow catcher too, and the
4- and 16-sample error is 3.3× lower, beyond the 1/√2 expected. Furnace (a grey sphere under a uniform
sky): 0.4913 against 0.4912 before.

---

## Also worth doing

**Path tracer**
- **MIS compensation for the environment** — done 2026-10-26 (nvshaders b1a074d, renderer 78b1d90):
  `buildCompensatedEnvAliasmap` (`env_aliasmap.cpp`) builds a second alias table of
  `max(radiance − mean, 0)` with each cell's exact pdf, bound at `eImpSamplesCompensated`; surface
  vertices whose BSDF ray is traced sample it and the escaped ray weighs against it. The last
  vertex, `volumeScatterNEE` and `handleShadowCatcher` keep the full one; a near-uniform map (within
  0.1%) keeps the full one too. Measured: 1.45× lower error on a studio map at 4 and 16 samples,
  1.5× on a sky map with its sun, more than the doc expected for the latter.
- **Owen-scrambled Sobol for the accumulation's frames** — done 2026-10-26 (renderer 844ebc2): the pixel's
  jitter, the lens and each surface vertex's light and BSDF samples are 4D Owen-scrambled Sobol points
  at the pixel's sample index, padded per decision by hashing (Burley 2020, `shaders/sobol.h.slang`)
  rather than Unreal's higher-dimensional table; the rest keeps `seed`, DLSS frames keep PCG
  (`ptSampler`). Measured on spheres under the physical sky with depth of field: 1.4×, 1.9× and 2.0×
  lower RMSE at 4, 16 and 64 samples (fireflies clamped). Skin and hair, mostly walk and fibre
  sampling, gain less.
- **Bounded VNDF sampling** (S): `MonteCarlo.ush` `ImportanceSampleVisibleGGX` / `VisibleGGXPDF` in
  place of `hvd_ggx_sample_vndf`, with the matching pdf in `brdf_ggx_smith_eval`. Variance only, mostly
  rough metal. *Done 2026-11-07* from falcor-ideas.md (Eto and Tokuyoshi's bound on Dupuy and Benyoub's cap).
- **Albedo-based lobe weights and Fresnel at VoH inside the GGX lobe** — done 2026-10-26 (nvshaders
  a626c02, renderer 706ceda): each microfacet is weighed by its own Fresnel (the exact dielectric's
  for the specular lobe and the clearcoat, Schlick's from the base colour for metals, which had
  none), glass transmits what its microfacets do not reflect, and the lobe weights are the lobe's
  albedo at the view by Ray Tracing Gems chapter 32's fit (`ggxSchlickAlbedo`), standing in for
  `GGXEnergyLookup`'s table. Each lobe's value is divided by the albedo its weight carries, so the
  fit's error only moves light between the lobe and the layers below. The old weights reflected
  about twice too much at a 60° view and 42% too little at grazing on a rough dielectric. A view on
  the denser side of a boundary and iridescence keep them. No multiple-scattering compensation.

**Skin**
- **Walk rays see only the body's shell** — done 2026-10-26 (renderer 4ca81b2): walk steps trace
  with `INSTANCE_MASK_WALK`, which instances lack when their material's extras say
  `"fvWalkThrough": true`. `walkThroughMaterials` (`figure_wardrobe.cpp`) marks lashes, hair, brows
  and the eyes' wet films by surface kind, and every worn item but anatomy and geografts (a graft
  hides body polygons, whatever its path calls it). The body, its grafts, Genesis 9's eye and mouth
  add-ons (they close the head) and non-figure props still bound the walk, so nails and teeth stay in.
- **Diffuse entry** — built 2026-10-26, off by default (the user preferred the refraction entry's look): with `ptDiffuseEntry` on, a scatter walk entered
  from outside gets the transmission's share as a Lambertian diffuse-transmission lobe, not a rough
  refraction (`gltf_pathtrace.slang`, after the hit's material); the glTF is unchanged, so the thin
  preview and the shadow rays are too. The lowering's 0.95 cap on Iray's translucency (volume and
  thin modes) is gone. Measured with `tests/render/skin_furnace.py` (a slab of measured skin with
  no specular layer in a white furnace): the front face came back at 0.94, 0.88, 0.85 of its base
  colour with the refraction entry and 0.99, 0.99, 0.98 with the diffuse one. Chiang's albedo
  inversion assumes a diffuse entry, so measured skin had been 6–15% darker than its map, most in
  blue. On Mirel's face the still is about 5–9% brighter (sRGB), a little paler; the frame cost is
  unchanged (55 ms moving, the still 39 s either way).
- **Dwivedi-guided walk** (M–L): `ComputeDwivediScale`, `SampleGuidedSpectralTransmittance`,
  `SampleDwivediPhaseFunction`. The two reviewers disagreed. Do it only after improvements.md's "The
  volume walk and the thin preview look alike on Mirel" shows the walk matters (a back-lit ear or
  nostril); guide only when |g| < 0.25, with a slab furnace test.
- **Internal reflection at the boundary** (M, after the above): `SSS_USE_TIR`. The exit divisor must
  become the inverse of the Hyperion fit at Iray's albedo, or front-lit skin darkens.
- **Real-time skin** (M–L): a pre-integrated Burley lookup by curvature (`SSProfilePreIntegratedMobile.usf`,
  `ShadingModels.ush`). Helps punctual-light diffuse only.

**Hair**
- **Fibre transmittance on shadow rays** (M, a look option only): the A_front^n of
  `HairStrandsDeepTransmittanceDualScattering.ush`. Unreal never traces it and keeps hair opaque in
  its path tracer. It counts the next fibre's TT twice, so it is biased; measure the extra any-hit cost.
- **Real-time card hair** (M, after pick 6): `HairBsdf.ush` `HairShading` with
  `KajiyaKayDiffuseAttenuation`, without the lookup tables or dual scattering at first.
- **Blended hair writes depth for clear texels** — done 2026-10-26 (renderer 63021f9): `renderBlendOnly`
  draws the blended nodes twice (`RasterBlendPass`), texels of opacity 0.9 or more writing depth, then
  the rest sorted without. By the material's opacity, not its transmission, so glass keeps writing depth.
- **A deep opacity map for the sun** (M): `HairStrandsDeepShadowCommon.ush` `ComputeHairCount`.

**Real-time lighting**
- **Diffuse transmission culled for the sun** — done 2026-10-26 (renderer 9c7d1d8): the raster light
  loop hands `singleLightContribution` a normal facing the light for a surface with diffuse or
  specular transmission, the path tracer's `cullNormal` rule. It reaches glTF assets (leaves,
  curtains, lampshades), not figures: contrary to what this entry said, the raster skin has no
  transmission at all (`SkinMode::eRaster` lowers skin to plain diffuse), so nothing glowed there
  for any light. `tests/render/diffuse_transmission_sun.py`.
- **Transmission through the shadow map's thickness** (M, not S): `ShadowFilteringCommon.ush`
  `CalculateShadowVisibilityTransmittanceFactor`, `TransmissionThickness.ush`. Use σ_a or σ_tr, not σ_t
  (about 0 through skin), and clamp the optical depth as Unreal does. For back-lit ears and fingers
  in the real-time view it first needs the raster skin to get a transmission lobe, and the shadow
  term to measure thickness instead of zeroing the far side (the traced shadow ray from an ear's
  front meets the ear itself).
- **Sphere-light size** — done 2026-10-26 (nvshaders 785e676, renderer 63021f9): the raster passes each
  light's angular size to `bsdfEvaluatePunctualKhronos`, which widens the GGX lobes (and the clearcoat)
  by Unreal's `New_a2` (`sphereLightAlpha`); the directional cull is `NoL > −sinA`. Without
  `SphereMaxNoH`'s representative point, D is evaluated at the widened alpha with no a²/a′² factor:
  the widened D is still normalised, so the highlight keeps its energy (that factor belongs with the
  representative point, where D keeps the original alpha). `SphereHorizonCosWrap` was not ported.
- **PCSS receiver-plane bias and an umbra early-out** — done 2026-10-26 (renderer 63021f9):
  `shadowReceiverSlope` takes d(depth)/d(u, v) from the shadow coordinates' screen derivatives at the
  top of `fragmentMain` (clamped at 85°); `sunShadow` tilts each blocker-search and PCF tap's
  comparison by it, and returns 0 when all 16 search taps are blocked. The ground's fragment shader
  keeps the flat comparison (a plane needs none).
- **Shadow-fit bounds from the current node matrices** (S): `Scene::getSceneBounds` is cached at load.
  Keep it for the path tracer and compute separate bounds for `fillShadowAndGround`.
- **Rect lights** (L): builds on improvements.md's "Area lights". LTC in the raster
  (`RectLight.ush` `RectApproxLTC`, Heitz's tables), `SampleApproxProjectionSphericalRect` in RTX from
  the start.

**Post**
- **Local exposure** (M): exposure fusion (`PostProcessLocalExposure.usf` `FusionSetupCS` /
  `FusionBlendCS`) suits stills and avoids silhouette halos; the bilateral grid
  (`PostProcessHistogram.usf`) is the other option. Needs UI; check against the firefly clamp's
  "white anyway" assumption. *Done 2026-11-07 as the bilateral grid (View tab › Image › Lift shadows
  and Hold highlights, protocol 41): fusion, prototyped first, darkened 4.6-7% of 1TEST's pixels when
  asked only to lift (renderer RENDERING_ARCHITECTURE.md, Local exposure).*
- **Unreal's parametric filmic curve** (S): `TonemapCommon.ush` `FilmToneMap` with the gamut parts of
  `PostProcessCombineLUTs.usf`. Checked offline: 16 maps to 1.01, so the clamp's assumption holds. The
  gain is toe and shoulder handles and the red roll-off. *Done 2026-11-07 as a curve of our own (View
  tab › Tone curve › Shaped, Toe and Shoulder, protocol 43), not Unreal's code: mid grey where Neutral
  puts it, white at 16, the hue kept on the way to white (renderer RENDERING_ARCHITECTURE.md, The
  Shaped tone curve).*
- **Energy-conserving bloom for stills** (M): a mip chain with the (1−k)/k split of
  `BloomFinalizeApplyConstants.usf`, faded in with the hand-off. *Done 2026-11-07 for every frame,
  with a star from the aperture blades (falcor-ideas.md, Bloom): nothing to fade, the moving view
  and the still bloom alike.*
- **Sharpening masked by HDR** (S): `PostProcessTonemap.usf` `USE_SHARPEN`, weighted by the hand-off.

**Performance and infrastructure**
- **Prewarm the RTX pipeline in the background** (S): `PathTracing.cpp` `PreparePathTracingRTPSO`.
  After a load or a wear, with the post-load `makeVariantKey`, into the shared pipeline cache. The
  raster pipelines too.
- **Rebuild deforming BLASes at the hand-off** (S, measure first): `RayTracingDynamicGeometryUpdateManager.cpp`.
  Rebuild every refit BLAS in place when the hand-off's delay starts (`dlssHandoffDelayPending`). The
  triangles are the same, so the accumulation needs no reset.
- **GPU normals and tangents** (M): `RecomputeTangentsPerTrianglePass.usf` / `PerVertexPass.usf`,
  before skinning. Closes improvements.md's "Tangents that follow a shape dial". The CPU weld still runs
  before the collider, export and dForce.
- **Up to 8 skin influences** (S–M): `refineInfluences` already caps at 8; 8 × (uint16, unorm16) is the
  same 32 bytes per vertex as today. Count the weight now dropped first, and weigh it against the
  dual-quaternion half of the skinning entry.

---

## Where we're level or ahead

- **Interactive path tracing:**
  - DLSS-RR while moving, then an OptiX-denoised accumulation with a cross-fade.
  - Unreal's viewport shows a raw accumulation and denoises only the final sample; its
    spatial-temporal denoiser is offline, for Movie Render Queue.
- **Motion vectors**, exact per hit, including skinned, morphed and host-uploaded meshes and sky
  rotation. Unreal's path tracer emits none.
- **Light sampling:**
  - emissive triangles get light sampling with an alias table and MIS; Unreal has none;
  - environment sampling is an O(1) alias table, against Unreal's mip descent;
  - the camera sky is separate from the lighting, with MIS for the sun's disc.
- **The volume walk**: traced only to the sampled distance, hero-channel spectral MIS, the diffuse exit
  with albedo inversion. This is Unreal's family of estimators.
- **Eyes**: `ePtShadowTransmission` lights a real iris through separate cornea and moisture meshes;
  Unreal fakes it on one shell.
- **Hair**: a four-offset near-field Chiang model with root and tip absorption and exact Fresnel, a
  DLSS-stable alpha hash, opacity micromaps (Unreal 5.8 has none).
- **Regularisation in place**: path-roughness clamping (`pt.maxRoughness`), SER, NaN drop, a Gaussian
  pixel filter like Unreal's default, first-hit shadow rays, the clear-glass guide.
- **Raster**:
  - PCSS whose softness comes from the same angular size RTX samples;
  - a texel-snapped shadow fit, IES;
  - Fdez-Agüera IBL, AgX and Khronos Neutral;
  - a triangular-dither R2 sequence (better than Unreal's).
- **Plumbing**: batched refits, skipped skin and morph tasks, TLAS refit, render-on-demand pacing,
  refusing a frame size the GPU can't hold.

## Looked at and dropped

- **Per-pixel adaptive sampling and early stop** (`PathTracingBuildAdaptiveError.usf`): experimental
  and off by default in Unreal; the still is OptiX-denoised and dark hair would stop early. Only a
  global stop test is worth anything.
- **A per-pixel hand-off driven by variance**: the variance is 0 at one sample, the denoised image only
  refreshes at doublings, and a patchy wipe would replace a fade nobody complained about.
- **Two-roughness "haze" specular**: the base lobe plus clearcoat already gives a core in a broad lobe.
- **Unreal's eye caustic lobe** (`ShadingModels.ush` `EyeBxDF`): L, for a look Iray doesn't show; G9
  has no iris mask.
- **LTC sheen**: no DAZ surface produces sheen.
- **Screen-space contact shadows**: superseded by pick 9's ray-query visibility.
- **Point and spot shadow maps**: L, where ray query does it at M with penumbrae matching RTX.
- **Capsule sky occlusion**: little survives the port, and it competes with the sun for the one
  shadow map.
- **Linear grading and a cos⁴ vignette**: no UI sends contrast, saturation or vignette.
- **CombineLUTs and ACES 2.0**: about 1,900 lines for little over Neutral; a full AgX is cheaper.
- **GPU DSON morphs** (`MorphTargets.usf`): the CPU fixes in the backlog come first, and the RTX dial
  isn't CPU-bound.
- **Not at our scale**: the light grid and MegaLights, virtual shadow maps, TSR and the Lumen and
  MegaLights denoisers, the strands pipeline, async BLAS builds, GPU Scene, RDG aliasing.

## Gaps

- **Not read:** heterogeneous volumes and sky atmosphere against our aerial perspective, Substrate's
  glints, screen-space Burley SSS, Nanite displacement against DAZ HD morphs, virtual texturing.
- **Not pulled:** Unreal 6. Everything is from 5.8.4.
- **Unmeasured:** every estimate here (noise ratios, milliseconds, "4–8 times").
- **The reference for looks** is Iray and DAZ Studio renders and the Real-time view; the web path tracer
  the older notes name is gone.
- **The walk exit ignores scatter textures:** it divides by the material's scatter strength and
  multiscatter colour factors only. That is right for the figures, whose exporter writes neither
  texture, but off by the texture's value for a glTF that has them.
- **Point lights through a refracting cornea:** a thick cornea, from DAZ's EyeMoisture thin-walled
  channel, is our own idea, not Unreal's. Light sampling through it needs its own design.
